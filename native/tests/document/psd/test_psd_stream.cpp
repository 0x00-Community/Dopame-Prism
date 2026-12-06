#include "harness.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/hex.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/text/text_layout.hpp"

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#if defined(EDITOR_HAVE_ZLIB)
#include <zlib.h>
#endif

using namespace editor;

namespace {

using Bytes = std::vector<std::uint8_t>;

ThreadPool &spool() {
  static ThreadPool p(4);
  return p;
}

TextEngine &stypeset() {
  static TextEngine t;
  return t;
}

struct Out {
  Bytes out;
  bool wide = false;
  void u8(std::uint8_t v) { out.push_back(v); }
  void u16(std::uint32_t v) {
    u8(static_cast<std::uint8_t>(v >> 8));
    u8(static_cast<std::uint8_t>(v));
  }
  void u32(std::uint32_t v) {
    u16(v >> 16);
    u16(v & 0xffffu);
  }
  void u64(std::uint64_t v) {
    u32(static_cast<std::uint32_t>(v >> 32));
    u32(static_cast<std::uint32_t>(v));
  }
  void len(std::uint64_t v) { wide ? u64(v) : u32(static_cast<std::uint32_t>(v)); }
  void key(const char *k) { out.insert(out.end(), k, k + 4); }
  void bytes(const Bytes &b) { out.insert(out.end(), b.begin(), b.end()); }
};

Bytes packbits(const std::uint8_t *src, std::size_t n) {
  Bytes out;
  std::size_t i = 0;
  while (i < n) {
    std::size_t run = 1;
    while (i + run < n && run < 128 && src[i + run] == src[i]) {
      ++run;
    }
    if (run >= 2) {
      out.push_back(static_cast<std::uint8_t>(257 - run));
      out.push_back(src[i]);
      i += run;
      continue;
    }
    const std::size_t start = i;
    while (i < n && i - start < 128 && !(i + 1 < n && src[i + 1] == src[i])) {
      ++i;
    }
    if (i == start) {
      ++i;
    }
    out.push_back(static_cast<std::uint8_t>(i - start - 1));
    out.insert(out.end(), src + start, src + i);
  }
  return out;
}

Bytes deflate_bytes(const Bytes &in) {
#if defined(EDITOR_HAVE_ZLIB)
  uLongf size = compressBound(static_cast<uLong>(in.size()));
  Bytes out(size);
  compress2(out.data(), &size, in.data(), static_cast<uLong>(in.size()), 6);
  out.resize(size);
  return out;
#else
  return in;
#endif
}

enum Compression { Raw = 0, Rle = 1, Zip = 2, ZipPredict = 3 };

Bytes sample_plane(int w, int h, int bpc, int seed) {
  Bytes p(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * static_cast<std::size_t>(bpc));
  std::uint32_t s = 2166136261u ^ static_cast<std::uint32_t>(seed);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      s = s * 1664525u + 1013904223u;
      const bool flat = ((x / 37) + (y / 23) + seed) % 3 == 0;
      const std::uint8_t v = flat ? static_cast<std::uint8_t>(seed * 41 + y / 9) : static_cast<std::uint8_t>(s >> 24);
      const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) *
                            static_cast<std::size_t>(bpc);
      p[i] = v;
      if (bpc == 2) {
        p[i + 1] = flat ? static_cast<std::uint8_t>(x) : static_cast<std::uint8_t>(s >> 16);
      }
    }
  }
  return p;
}

Bytes encode_plane(const Bytes &plane, int w, int h, int bpc, int compression, bool wide, bool with_header = true) {
  Out o;
  o.wide = wide;
  if (with_header) {
    o.u16(static_cast<std::uint32_t>(compression));
  }
  const std::size_t row = static_cast<std::size_t>(w) * static_cast<std::size_t>(bpc);
  if (compression == Raw) {
    o.bytes(plane);
  } else if (compression == Rle) {
    std::vector<Bytes> rows;
    for (int y = 0; y < h; ++y) {
      rows.push_back(packbits(plane.data() + static_cast<std::size_t>(y) * row, row));
      const auto n = static_cast<std::uint32_t>(rows.back().size());
      wide ? o.u32(n) : o.u16(n);
    }
    for (const Bytes &r : rows) {
      o.bytes(r);
    }
  } else {
    Bytes data = plane;
    if (compression == ZipPredict) {
      for (int y = 0; y < h; ++y) {
        std::uint8_t *r = data.data() + static_cast<std::size_t>(y) * row;
        const std::uint8_t *src = plane.data() + static_cast<std::size_t>(y) * row;
        if (bpc == 1) {
          for (std::size_t x = row - 1; x >= 1; --x) {
            r[x] = static_cast<std::uint8_t>(src[x] - src[x - 1]);
          }
        } else {
          for (int x = w - 1; x >= 1; --x) {
            const unsigned cur = (src[x * 2] << 8) | src[x * 2 + 1];
            const unsigned prev = (src[x * 2 - 2] << 8) | src[x * 2 - 1];
            const unsigned d = (cur - prev) & 0xffffu;
            r[x * 2] = static_cast<std::uint8_t>(d >> 8);
            r[x * 2 + 1] = static_cast<std::uint8_t>(d);
          }
        }
      }
    }
    o.bytes(deflate_bytes(data));
  }
  return o.out;
}

struct SynLayer {
  IRect rect;
  int compression = Rle;
  bool alpha = true;
  bool mask = false;
  IRect mask_rect;
  std::uint8_t mask_default = 0;
  int extra_channel = 0;
};

SynLayer syn(IRect rect, int compression, bool alpha = true, bool mask = false, IRect mask_rect = {},
             std::uint8_t mask_default = 0, int extra_channel = 0) {
  SynLayer l;
  l.rect = rect;
  l.compression = compression;
  l.alpha = alpha;
  l.mask = mask;
  l.mask_rect = mask_rect;
  l.mask_default = mask_default;
  l.extra_channel = extra_channel;
  return l;
}

struct SynFile {
  int width = 0;
  int height = 0;
  int depth = 8;
  int mode = 3;
  bool wide = false;
  bool layer_section = true;
  std::vector<SynLayer> layers;
  int composite = Rle;
  int composite_channels = 3;
  int transparent_index = -1;
  std::vector<std::string> alpha_names;
};

Bytes build(const SynFile &f) {
  const int bpc = f.depth == 16 ? 2 : 1;
  Out info;
  info.wide = f.wide;
  info.u16(static_cast<std::uint32_t>(f.layers.size()));
  std::vector<Bytes> data;
  int seed = 1;
  for (const SynLayer &l : f.layers) {
    info.u32(static_cast<std::uint32_t>(l.rect.y));
    info.u32(static_cast<std::uint32_t>(l.rect.x));
    info.u32(static_cast<std::uint32_t>(l.rect.bottom()));
    info.u32(static_cast<std::uint32_t>(l.rect.right()));
    std::vector<int> ids;
    if (l.alpha) {
      ids.push_back(-1);
    }
    for (int c = 0; c < (f.mode == 1 ? 1 : 3); ++c) {
      ids.push_back(c);
    }
    if (l.extra_channel != 0) {
      ids.push_back(l.extra_channel);
    }
    if (l.mask) {
      ids.push_back(-2);
    }
    info.u16(static_cast<std::uint32_t>(ids.size()));
    for (int id : ids) {
      const IRect area = id == -2 ? l.mask_rect : l.rect;
      const Bytes ch =
          encode_plane(sample_plane(area.w, area.h, bpc, seed++), area.w, area.h, bpc, l.compression, f.wide);
      info.u16(static_cast<std::uint32_t>(static_cast<std::uint16_t>(id)));
      info.len(ch.size());
      data.push_back(ch);
    }
    info.key("8BIM");
    info.key("norm");
    info.u8(255);
    info.u8(0);
    info.u8(0x08);
    info.u8(0);
    Out extra;
    if (l.mask) {
      extra.u32(20);
      extra.u32(static_cast<std::uint32_t>(l.mask_rect.y));
      extra.u32(static_cast<std::uint32_t>(l.mask_rect.x));
      extra.u32(static_cast<std::uint32_t>(l.mask_rect.bottom()));
      extra.u32(static_cast<std::uint32_t>(l.mask_rect.right()));
      extra.u8(l.mask_default);
      extra.u8(0);
      extra.u16(0);
    } else {
      extra.u32(0);
    }
    extra.u32(0);
    extra.u8(3);
    extra.key("Lyr");
    info.u32(static_cast<std::uint32_t>(extra.out.size()));
    info.bytes(extra.out);
  }
  for (const Bytes &d : data) {
    info.bytes(d);
  }
  if (info.out.size() % 2 != 0) {
    info.u8(0);
  }
  Out o;
  o.wide = f.wide;
  o.key("8BPS");
  o.u16(f.wide ? 2 : 1);
  for (int i = 0; i < 6; ++i) {
    o.u8(0);
  }
  o.u16(static_cast<std::uint32_t>(f.composite_channels));
  o.u32(static_cast<std::uint32_t>(f.height));
  o.u32(static_cast<std::uint32_t>(f.width));
  o.u16(static_cast<std::uint32_t>(f.mode == 0 ? 1 : f.depth));
  o.u16(static_cast<std::uint32_t>(f.mode));
  if (f.mode == 2) {
    o.u32(768);
    for (int c = 0; c < 3; ++c) {
      for (int i = 0; i < 256; ++i) {
        o.u8(static_cast<std::uint8_t>(i * (c + 3) + c * 50));
      }
    }
  } else {
    o.u32(0);
  }
  Out res;
  if (f.transparent_index >= 0) {
    res.key("8BIM");
    res.u16(1047);
    res.u16(0);
    res.u32(2);
    res.u16(static_cast<std::uint32_t>(f.transparent_index));
    res.key("8BIM");
    res.u16(1046);
    res.u16(0);
    res.u32(2);
    res.u16(200);
  }
  if (!f.alpha_names.empty()) {
    Out names;
    for (const std::string &n : f.alpha_names) {
      names.u8(static_cast<std::uint32_t>(n.size()));
      names.bytes(Bytes(n.begin(), n.end()));
    }
    res.key("8BIM");
    res.u16(1006);
    res.u16(0);
    res.u32(static_cast<std::uint32_t>(names.out.size()));
    res.bytes(names.out);
    if (names.out.size() % 2 != 0) {
      res.u8(0);
    }
  }
  o.u32(static_cast<std::uint32_t>(res.out.size()));
  o.bytes(res.out);
  if (f.layer_section) {
    o.len(info.out.size() + (f.wide ? 8 : 4) + 4);
    o.len(info.out.size());
    o.bytes(info.out);
    o.u32(0);
  } else {
    o.len(0);
  }
  const int cw = f.mode == 0 ? (f.width + 7) / 8 : f.width;
  const int cbpc = f.mode == 0 ? 1 : bpc;
  o.u16(static_cast<std::uint32_t>(f.composite));
  std::vector<Bytes> planes;
  for (int c = 0; c < f.composite_channels; ++c) {
    planes.push_back(sample_plane(cw, f.height, cbpc, 100 + c));
  }
  if (f.composite == Rle) {
    std::vector<Bytes> packed;
    for (const Bytes &p : planes) {
      const std::size_t row = static_cast<std::size_t>(cw) * static_cast<std::size_t>(cbpc);
      for (int y = 0; y < f.height; ++y) {
        packed.push_back(packbits(p.data() + static_cast<std::size_t>(y) * row, row));
        f.wide ? o.u32(static_cast<std::uint32_t>(packed.back().size()))
               : o.u16(static_cast<std::uint32_t>(packed.back().size()));
      }
    }
    for (const Bytes &r : packed) {
      o.bytes(r);
    }
  } else {
    for (const Bytes &p : planes) {
      o.bytes(p);
    }
  }
  return o.out;
}

std::string raster_digest(const Raster &r) {
  std::string all = std::to_string(r.width()) + "x" + std::to_string(r.height());
  for (int ty = 0; ty < r.tiles_y(); ++ty) {
    for (int tx = 0; tx < r.tiles_x(); ++tx) {
      const Tile *t = r.tile(tx, ty);
      if (!t) {
        all += "-";
        continue;
      }
      all += to_hex(sha256(t->px, kTileBytes)).substr(0, 16) + std::to_string(t->bounds.x) + "," +
             std::to_string(t->bounds.y) + "," + std::to_string(t->bounds.w) + "," + std::to_string(t->bounds.h);
    }
  }
  return to_hex(sha256(all.data(), all.size()));
}

std::string overflow_digest(const OverflowPtr &o) {
  if (!o) {
    return "none";
  }
  return std::to_string(o->frame.x) + "," + std::to_string(o->frame.y) + "," + std::to_string(o->frame.w) + "," +
         std::to_string(o->frame.h) + ":" + raster_digest(o->pixels);
}

std::string mask_digest(const LayerMask &m, int w, int h) {
  Bytes bytes(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  read_layer_mask(m, IRect{0, 0, w, h}, bytes.data(), static_cast<std::size_t>(w), spool());
  return std::to_string(m.value) + (m.enabled ? "e" : "d") + to_hex(sha256(bytes.data(), bytes.size()));
}

struct Outcome {
  bool ok = false;
  std::string error;
  std::string report;
  std::vector<std::string> layers;
};

Outcome open_with(const Bytes &file, PsdPixels pixels, bool fetch = false) {
  Outcome out;
  PsdDocument psd;
  if (!read_psd(file.data(), file.size(), psd, out.error, spool(), pixels)) {
    return out;
  }
  if (fetch) {
    psd.fetch = [&file](std::size_t offset, std::size_t size, std::uint8_t *dst) {
      if (offset > file.size() || size > file.size() - offset) {
        return false;
      }
      std::memcpy(dst, file.data() + offset, size);
      return true;
    };
  }
  DocState state;
  state.width = psd.width;
  state.height = psd.height;
  std::uint64_t ids = 0;
  std::uint64_t clock = 0;
  try {
    out.report = import_psd(psd, state, ids, clock, spool(), stypeset()).dump();
  } catch (const PsdDecodeError &e) {
    out.error = e.what();
    return out;
  }
  out.ok = true;
  for (const Layer &l : state.layers) {
    std::string d = l.id + " " + l.name + " raster " + raster_digest(l.raster) + " low " + raster_digest(l.low) +
                    " outside " + overflow_digest(l.outside) + " low_outside " + overflow_digest(l.low_outside);
    if (l.mask) {
      d += " mask " + mask_digest(*l.mask, state.width, state.height);
    }
    out.layers.push_back(d);
  }
  for (const AlphaChannel &c : state.channels) {
    out.layers.push_back("channel " + c.name + " " + mask_digest(c.mask, state.width, state.height));
  }
  return out;
}

int compare_both(const Bytes &file, const std::string &what) {
  const Outcome a = open_with(file, PsdPixels::Buffers);
  const Outcome b = open_with(file, PsdPixels::Streamed);
  const Outcome c = open_with(file, PsdPixels::Streamed, true);
  const bool same = a.ok == b.ok && a.error == b.error && a.report == b.report && a.layers == b.layers &&
                    c.ok == b.ok && c.error == b.error && c.report == b.report && c.layers == b.layers;
  if (!same) {
    std::string why = what + ": buffered " + (a.ok ? "ok" : a.error) + ", streamed " + (b.ok ? "ok" : b.error) +
                      ", fetched " + (c.ok ? "ok" : c.error);
    const std::size_t rows = std::max({a.layers.size(), b.layers.size(), c.layers.size()});
    for (std::size_t i = 0; i < rows; ++i) {
      const std::string la = i < a.layers.size() ? a.layers[i] : "(none)";
      const std::string lb = i < b.layers.size() ? b.layers[i] : "(none)";
      const std::string lc = i < c.layers.size() ? c.layers[i] : "(none)";
      if (la != lb || lb != lc) {
        why += "\n  buffered " + la + "\n  streamed " + lb + "\n  fetched  " + lc;
      }
    }
    testing::report(__FILE__, __LINE__, why);
  }
  return a.ok ? 1 : 0;
}

std::vector<SynFile> synthetic_files() {
  std::vector<SynFile> files;
  for (int depth : {8, 16}) {
    for (int compression : {Raw, Rle, Zip, ZipPredict}) {
      for (bool wide : {false, true}) {
        SynFile f;
        f.width = 517;
        f.height = 301;
        f.depth = depth;
        f.wide = wide;
        f.layers.push_back(syn(IRect{0, 0, 517, 301}, compression));
        f.layers.push_back(syn(IRect{-70, 200, 300, 260}, compression, false));
        f.layers.push_back(syn(IRect{400, -50, 260, 90}, compression, true, true, IRect{380, -20, 150, 140}, 255));
        f.layers.push_back(syn(IRect{10, 20, 0, 0}, compression));
        f.layers.push_back(syn(IRect{-40000, 5, 30, 20}, compression));
        f.layers.push_back(syn(IRect{33, 257, 1, 1}, compression, true, false, IRect{}, 0, 3));
        f.layers.push_back(syn(IRect{255, 255, 2, 300}, compression));
        files.push_back(f);
      }
    }
    SynFile gray;
    gray.width = 300;
    gray.height = 513;
    gray.depth = depth;
    gray.mode = 1;
    gray.composite_channels = 1;
    gray.layers.push_back(syn(IRect{-5, -5, 310, 520}, Rle));
    gray.layers.push_back(syn(IRect{100, 256, 50, 1}, ZipPredict, false, true, IRect{90, 250, 70, 20}, 0));
    files.push_back(gray);
    for (int channels : {3, 4}) {
      for (int composite : {Raw, Rle}) {
        SynFile flat;
        flat.width = 700;
        flat.height = 260;
        flat.depth = depth;
        flat.composite = composite;
        flat.composite_channels = channels;
        flat.layer_section = channels == 4;
        files.push_back(flat);
      }
    }
    SynFile gray_flat;
    gray_flat.width = 257;
    gray_flat.height = 513;
    gray_flat.depth = depth;
    gray_flat.mode = 1;
    gray_flat.composite_channels = 2;
    gray_flat.layer_section = true;
    files.push_back(gray_flat);
  }
  SynFile bitmap;
  bitmap.width = 301;
  bitmap.height = 270;
  bitmap.mode = 0;
  bitmap.composite_channels = 1;
  bitmap.layer_section = false;
  files.push_back(bitmap);
  SynFile indexed;
  indexed.width = 290;
  indexed.height = 600;
  indexed.mode = 2;
  indexed.composite_channels = 1;
  indexed.composite = Raw;
  indexed.layer_section = false;
  indexed.transparent_index = 7;
  files.push_back(indexed);
  return files;
}

Bytes read_file(const std::filesystem::path &p) {
  std::ifstream in(p, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}

TEST(psd_streamed_import_matches_buffered_import_on_synthetic_files) {
  int opened = 0;
  int n = 0;
  for (const SynFile &f : synthetic_files()) {
    opened += compare_both(build(f), "synthetic file " + std::to_string(n++));
  }
  CHECK_EQ(n, 30);
  CHECK_EQ(opened, n);
}

TEST(psd_streamed_import_reports_damaged_rows_like_the_buffered_import) {
  int failed = 0;
  for (int compression : {Rle, Zip}) {
    SynFile f;
    f.width = 300;
    f.height = 280;
    f.layers.push_back(syn(IRect{-10, -10, 290, 290}, compression));
    Bytes file = build(f);
    const Outcome good = open_with(file, PsdPixels::Streamed);
    CHECK(good.ok);
    PsdDocument psd;
    std::string error;
    REQUIRE(read_psd(file.data(), file.size(), psd, error, spool(), PsdPixels::Streamed));
    const PsdChannelData &ch = psd.layers[0].channels[1];
    const std::size_t end = ch.offset + static_cast<std::size_t>(ch.length);
    if (compression == Rle) {
      const std::size_t count = ch.offset + 2 + static_cast<std::size_t>(psd.layers[0].rect.h - 1) * 2;
      const std::size_t last = (static_cast<std::size_t>(file[count]) << 8) | file[count + 1];
      std::fill(file.begin() + static_cast<std::ptrdiff_t>(end - last), file.begin() + static_cast<std::ptrdiff_t>(end),
                0x80);
    } else {
      for (std::size_t i = end - 40; i < end - 10; ++i) {
        file[i] = static_cast<std::uint8_t>(file[i] ^ 0x5a);
      }
    }
    compare_both(file, compression == Rle ? "damaged RLE row" : "damaged ZIP stream");
    const Outcome bad = open_with(file, PsdPixels::Streamed);
    failed += bad.ok ? 0 : 1;
    CHECK(bad.error.find(compression == Rle ? "RLE row" : "ZIP") != std::string::npos);
  }
  CHECK_EQ(failed, 2);
}

TEST(psd_streamed_import_decodes_masks_one_layer_at_a_time) {
  SynFile f;
  f.width = 300;
  f.height = 280;
  f.layers.push_back(syn(IRect{0, 0, 300, 280}, Rle, true, true, IRect{-20, -30, 290, 300}, 255));
  f.layers.push_back(syn(IRect{10, 10, 200, 200}, Rle, true, true, IRect{5, 5, 260, 250}, 0));
  Bytes file = build(f);
  PsdDocument psd;
  std::string error;
  REQUIRE(read_psd(file.data(), file.size(), psd, error, spool(), PsdPixels::Streamed));
  REQUIRE(psd.layers.size() == 2);
  for (const PsdLayer &l : psd.layers) {
    CHECK(l.has_mask);
    CHECK(l.mask.deferred);
    CHECK(l.mask.bytes.empty());
  }
  CHECK_EQ(compare_both(file, "masked layers"), 1);
  const PsdMask &m = psd.layers[1].mask;
  const std::size_t end = m.offset + static_cast<std::size_t>(m.length);
  const std::size_t count = m.offset + 2 + static_cast<std::size_t>(m.rect.h - 1) * 2;
  const std::size_t last = (static_cast<std::size_t>(file[count]) << 8) | file[count + 1];
  std::fill(file.begin() + static_cast<std::ptrdiff_t>(end - last), file.begin() + static_cast<std::ptrdiff_t>(end),
            0x80);
  CHECK_EQ(compare_both(file, "damaged mask row"), 0);
  const Outcome bad = open_with(file, PsdPixels::Streamed);
  CHECK(!bad.ok);
  CHECK(bad.error.find("RLE row") != std::string::npos);
}

TEST(psd_streamed_import_decodes_alpha_channels_one_at_a_time) {
  int cases = 0;
  for (bool layers : {false, true}) {
    for (int compression : {Raw, Rle}) {
      SynFile f;
      f.width = 517;
      f.height = 301;
      f.layer_section = layers;
      if (layers) {
        f.layers.push_back(syn(IRect{0, 0, 517, 301}, Rle));
      }
      f.composite = compression;
      f.composite_channels = 3 + (layers ? 1 : 0) + 2;
      f.alpha_names = {"Alpha 1", "Spot"};
      const Bytes file = build(f);
      PsdDocument psd;
      std::string error;
      REQUIRE(read_psd(file.data(), file.size(), psd, error, spool(), PsdPixels::Streamed));
      CHECK_EQ(psd.alpha_sources.size(), static_cast<std::size_t>(2));
      CHECK(psd.alpha_planes.empty());
      const std::string what = std::string("alpha channels, ") + (layers ? "layers, " : "flat, ") +
                               (compression == Rle ? "RLE" : "raw");
      CHECK_EQ(compare_both(file, what), 1);
      const Outcome o = open_with(file, PsdPixels::Streamed);
      CHECK_EQ(std::count_if(o.layers.begin(), o.layers.end(),
                             [](const std::string &l) { return l.rfind("channel ", 0) == 0; }),
               2);
      if (compression == Rle) {
        Bytes bad = file;
        const PsdAlphaSource &a = psd.alpha_sources[1];
        const std::size_t count = a.counts + static_cast<std::size_t>(f.height - 1) * 2;
        const std::size_t last = (static_cast<std::size_t>(bad[count]) << 8) | bad[count + 1];
        const std::size_t end = a.start + a.length;
        std::fill(bad.begin() + static_cast<std::ptrdiff_t>(end - last), bad.begin() + static_cast<std::ptrdiff_t>(end),
                  0x80);
        CHECK_EQ(compare_both(bad, what + ", damaged"), 0);
        CHECK(open_with(bad, PsdPixels::Streamed).error.find("RLE row") != std::string::npos);
      }
      ++cases;
    }
  }
  CHECK_EQ(cases, 4);
}

TEST(psd_streamed_import_fails_cleanly_when_the_file_cannot_be_read) {
  int failed = 0;
  for (int compression : {Raw, Rle}) {
    SynFile f;
    f.width = 300;
    f.height = 280;
    f.layers.push_back(syn(IRect{-10, -10, 290, 290}, compression));
    const Bytes file = build(f);
    PsdDocument psd;
    std::string error;
    REQUIRE(read_psd(file.data(), file.size(), psd, error, spool(), PsdPixels::Streamed));
    int calls = 0;
    psd.fetch = [&calls](std::size_t, std::size_t, std::uint8_t *) {
      ++calls;
      return false;
    };
    DocState state;
    state.width = psd.width;
    state.height = psd.height;
    std::uint64_t ids = 0;
    std::uint64_t clock = 0;
    try {
      import_psd(psd, state, ids, clock, spool(), stypeset());
    } catch (const PsdDecodeError &e) {
      CHECK_EQ(std::string(e.what()), std::string("PSD file could not be read"));
      ++failed;
    }
    CHECK(calls >= 1);
  }
  CHECK_EQ(failed, 2);
}

TEST(psd_streamed_import_matches_buffered_import_on_the_fixtures_and_corpus) {
  const std::string here = __FILE__;
  std::vector<std::filesystem::path> files;
  const std::filesystem::path fixtures = here.substr(0, here.rfind("/document/")) + "/fixtures/";
  for (const auto &e : std::filesystem::directory_iterator(fixtures)) {
    if (e.path().extension() == ".psd") {
      files.push_back(e.path());
    }
  }
  const int fixture_count = static_cast<int>(files.size());
  const char *env = std::getenv("PSD_CORPUS");
  const char *home = std::getenv("HOME");
  const std::filesystem::path corpus =
      env ? std::filesystem::path(env) : std::filesystem::path(home ? home : "") / ".cache/dopame/psd-tools-96eb134";
  std::error_code ec;
  const bool have_corpus = std::filesystem::is_directory(corpus, ec);
  if (have_corpus) {
    for (const auto &e : std::filesystem::recursive_directory_iterator(corpus, ec)) {
      if (e.path().extension() == ".psd" || e.path().extension() == ".psb") {
        files.push_back(e.path());
      }
    }
  }
  std::sort(files.begin() + fixture_count, files.end());
  int opened = 0;
  for (const std::filesystem::path &p : files) {
    opened += compare_both(read_file(p), p.filename().string());
  }
  std::printf("    psd stream: %d fixtures, %d corpus files, %d opened, all identical unless reported\n", fixture_count,
              static_cast<int>(files.size()) - fixture_count, opened);
  CHECK_EQ(fixture_count, 7);
  CHECK(opened >= fixture_count);
  if (!have_corpus) {
    SKIP("the PSD corpus is missing at " + corpus.string() + " (set PSD_CORPUS; tools/psd-corpus.sha256 lists it)");
  }
}
