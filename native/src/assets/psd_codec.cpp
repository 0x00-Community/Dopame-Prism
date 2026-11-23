#include "editor/psd_codec.hpp"

#include "editor/memory.hpp"
#include "editor/status.hpp"
#include "editor/thread_pool.hpp"
#include "editor/zlib_stream.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace editor {

namespace {

constexpr int kMaxPsdSide = 300000;
constexpr int kBandRows = 64;

struct PsdError : std::runtime_error {
  using std::runtime_error::runtime_error;
};

class Reader {
public:
  Reader(const std::uint8_t *data, std::size_t size) : data_(data), size_(size) {}

  std::size_t pos() const { return pos_; }
  std::size_t size() const { return size_; }
  const std::uint8_t *at(std::size_t p) const { return data_ + p; }

  void seek(std::uint64_t p) {
    if (p > size_) {
      throw PsdError("PSD file is truncated");
    }
    pos_ = static_cast<std::size_t>(p);
  }
  void skip(std::uint64_t n) { seek(static_cast<std::uint64_t>(pos_) + n); }
  void need(std::size_t n) const {
    if (size_ - pos_ < n) {
      throw PsdError("PSD file is truncated");
    }
  }

  std::uint8_t u8() {
    need(1);
    return data_[pos_++];
  }
  std::uint16_t u16() {
    need(2);
    std::uint16_t v = static_cast<std::uint16_t>((data_[pos_] << 8) | data_[pos_ + 1]);
    pos_ += 2;
    return v;
  }
  std::int16_t i16() { return static_cast<std::int16_t>(u16()); }
  std::uint32_t u32() {
    need(4);
    std::uint32_t v = (static_cast<std::uint32_t>(data_[pos_]) << 24) |
                      (static_cast<std::uint32_t>(data_[pos_ + 1]) << 16) |
                      (static_cast<std::uint32_t>(data_[pos_ + 2]) << 8) | data_[pos_ + 3];
    pos_ += 4;
    return v;
  }
  std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
  std::uint64_t u64() {
    std::uint64_t hi = u32();
    return (hi << 32) | u32();
  }
  std::uint64_t length(bool wide) { return wide ? u64() : u32(); }
  std::string key() {
    need(4);
    std::string k(reinterpret_cast<const char *>(data_ + pos_), 4);
    pos_ += 4;
    return k;
  }

private:
  const std::uint8_t *data_;
  std::size_t size_;
  std::size_t pos_ = 0;
};

std::string utf16_to_utf8(const std::vector<std::uint16_t> &units) {
  std::string out;
  for (std::size_t i = 0; i < units.size(); ++i) {
    std::uint32_t c = units[i];
    if (c >= 0xd800 && c < 0xdc00 && i + 1 < units.size() && units[i + 1] >= 0xdc00 && units[i + 1] < 0xe000) {
      c = 0x10000 + ((c - 0xd800) << 10) + (units[i + 1] - 0xdc00);
      ++i;
    }
    if (c == 0) {
      continue;
    }
    if (c < 0x80) {
      out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
      out.push_back(static_cast<char>(0xc0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else if (c < 0x10000) {
      out.push_back(static_cast<char>(0xe0 | (c >> 12)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    } else {
      out.push_back(static_cast<char>(0xf0 | (c >> 18)));
      out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3f)));
    }
  }
  return out;
}

std::vector<std::uint16_t> utf8_to_utf16(const std::string &s) {
  std::vector<std::uint16_t> out;
  for (std::size_t i = 0; i < s.size();) {
    const auto b = static_cast<std::uint8_t>(s[i]);
    std::uint32_t c = 0xfffd;
    std::size_t n = 1;
    if (b < 0x80) {
      c = b;
    } else if ((b >> 5) == 6 && i + 1 < s.size()) {
      c = ((b & 0x1fu) << 6) | (static_cast<std::uint8_t>(s[i + 1]) & 0x3fu);
      n = 2;
    } else if ((b >> 4) == 14 && i + 2 < s.size()) {
      c = ((b & 0x0fu) << 12) | ((static_cast<std::uint8_t>(s[i + 1]) & 0x3fu) << 6) |
          (static_cast<std::uint8_t>(s[i + 2]) & 0x3fu);
      n = 3;
    } else if ((b >> 3) == 30 && i + 3 < s.size()) {
      c = ((b & 0x07u) << 18) | ((static_cast<std::uint8_t>(s[i + 1]) & 0x3fu) << 12) |
          ((static_cast<std::uint8_t>(s[i + 2]) & 0x3fu) << 6) | (static_cast<std::uint8_t>(s[i + 3]) & 0x3fu);
      n = 4;
    }
    i += n;
    if (c >= 0x10000) {
      c -= 0x10000;
      out.push_back(static_cast<std::uint16_t>(0xd800 + (c >> 10)));
      out.push_back(static_cast<std::uint16_t>(0xdc00 + (c & 0x3ff)));
    } else {
      out.push_back(static_cast<std::uint16_t>(c));
    }
  }
  return out;
}

constexpr std::uint16_t kMacRoman[128] = {
    0x00c4, 0x00c5, 0x00c7, 0x00c9, 0x00d1, 0x00d6, 0x00dc, 0x00e1, 0x00e0, 0x00e2, 0x00e4, 0x00e3, 0x00e5,
    0x00e7, 0x00e9, 0x00e8, 0x00ea, 0x00eb, 0x00ed, 0x00ec, 0x00ee, 0x00ef, 0x00f1, 0x00f3, 0x00f2, 0x00f4,
    0x00f6, 0x00f5, 0x00fa, 0x00f9, 0x00fb, 0x00fc, 0x2020, 0x00b0, 0x00a2, 0x00a3, 0x00a7, 0x2022, 0x00b6,
    0x00df, 0x00ae, 0x00a9, 0x2122, 0x00b4, 0x00a8, 0x2260, 0x00c6, 0x00d8, 0x221e, 0x00b1, 0x2264, 0x2265,
    0x00a5, 0x00b5, 0x2202, 0x2211, 0x220f, 0x03c0, 0x222b, 0x00aa, 0x00ba, 0x03a9, 0x00e6, 0x00f8, 0x00bf,
    0x00a1, 0x00ac, 0x221a, 0x0192, 0x2248, 0x2206, 0x00ab, 0x00bb, 0x2026, 0x00a0, 0x00c0, 0x00c3, 0x00d5,
    0x0152, 0x0153, 0x2013, 0x2014, 0x201c, 0x201d, 0x2018, 0x2019, 0x00f7, 0x25ca, 0x00ff, 0x0178, 0x2044,
    0x20ac, 0x2039, 0x203a, 0xfb01, 0xfb02, 0x2021, 0x00b7, 0x201a, 0x201e, 0x2030, 0x00c2, 0x00ca, 0x00c1,
    0x00cb, 0x00c8, 0x00cd, 0x00ce, 0x00cf, 0x00cc, 0x00d3, 0x00d4, 0xf8ff, 0x00d2, 0x00da, 0x00db, 0x00d9,
    0x0131, 0x02c6, 0x02dc, 0x00af, 0x02d8, 0x02d9, 0x02da, 0x00b8, 0x02dd, 0x02db, 0x02c7,
};

std::string mac_roman_to_utf8(const std::string &bytes) {
  std::vector<std::uint16_t> units;
  for (char ch : bytes) {
    const auto b = static_cast<std::uint8_t>(ch);
    units.push_back(b < 0x80 ? b : kMacRoman[b - 0x80]);
  }
  return utf16_to_utf8(units);
}

std::string utf8_to_mac_roman(const std::string &text) {
  std::string out;
  for (std::uint16_t u : utf8_to_utf16(text)) {
    if (u < 0x80) {
      out.push_back(static_cast<char>(u));
      continue;
    }
    const auto *hit = std::find(std::begin(kMacRoman), std::end(kMacRoman), u);
    out.push_back(hit == std::end(kMacRoman) ? '?' : static_cast<char>(0x80 + (hit - std::begin(kMacRoman))));
  }
  return out;
}

bool wide_block(const std::string &key) {
  static const char *const kWide[] = {"LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn",
                                      "Alph", "FMsk", "lnk2", "FEid", "FXid", "PxSD"};
  return std::any_of(std::begin(kWide), std::end(kWide), [&](const char *k) { return key == k; });
}

void unpack_bits(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want) {
  std::size_t i = 0;
  std::size_t o = 0;
  while (i < len && o < want) {
    const auto n = static_cast<std::int8_t>(src[i++]);
    if (n >= 0) {
      const std::size_t count = std::min<std::size_t>(static_cast<std::size_t>(n) + 1, std::min(len - i, want - o));
      std::memcpy(dst + o, src + i, count);
      i += static_cast<std::size_t>(n) + 1;
      o += count;
    } else if (n != -128) {
      if (i >= len) {
        break;
      }
      const std::size_t count = std::min<std::size_t>(static_cast<std::size_t>(1 - n), want - o);
      std::memset(dst + o, src[i++], count);
      o += count;
    }
  }
  if (o < want) {
    throw PsdError("PSD RLE row is shorter than the layer width");
  }
}

std::vector<std::uint8_t> inflate_all(const std::uint8_t *src, std::size_t len, std::size_t want) {
#if defined(EDITOR_HAVE_ZLIB)
  std::vector<std::uint8_t> out(want);
  InflateStream stream;
  if (!stream.ok()) {
    throw PsdError("zlib inflateInit failed");
  }
  z_stream &zs = stream.get();
  zs.next_in = const_cast<Bytef *>(src);
  zs.avail_in = static_cast<uInt>(len);
  zs.next_out = out.data();
  zs.avail_out = static_cast<uInt>(want);
  const int rc = inflate(&zs, Z_FINISH);
  if ((rc != Z_STREAM_END && rc != Z_OK && rc != Z_BUF_ERROR) || zs.total_out != want) {
    throw PsdError("PSD ZIP channel data is corrupt");
  }
  return out;
#else
  (void)src;
  (void)len;
  (void)want;
  throw PsdError("PSD ZIP channels need zlib");
#endif
}

std::vector<std::uint8_t> decode_channel(const std::uint8_t *src, std::uint64_t len, int w, int h, int depth,
                                         bool wide) {
  const std::size_t bpc = depth == 16 ? 2 : 1;
  const std::size_t row = static_cast<std::size_t>(w) * bpc;
  const std::size_t total = row * static_cast<std::size_t>(h);
  std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  if (total == 0) {
    return out;
  }
  if (len < 2) {
    throw PsdError("PSD channel has no compression field");
  }
  const int compression = (src[0] << 8) | src[1];
  const std::uint8_t *p = src + 2;
  const std::size_t avail = static_cast<std::size_t>(len - 2);
  std::vector<std::uint8_t> raw;
  if (compression == 0) {
    if (avail < total) {
      throw PsdError("PSD raw channel is truncated");
    }
    raw.assign(p, p + total);
  } else if (compression == 1) {
    const std::size_t width = wide ? 4 : 2;
    const std::size_t counts = static_cast<std::size_t>(h) * width;
    if (avail < counts) {
      throw PsdError("PSD RLE channel is truncated");
    }
    raw.resize(total);
    std::size_t off = counts;
    for (int y = 0; y < h; ++y) {
      const std::uint8_t *c = p + static_cast<std::size_t>(y) * width;
      const std::size_t n = wide ? (static_cast<std::size_t>(c[0]) << 24) | (static_cast<std::size_t>(c[1]) << 16) |
                                       (static_cast<std::size_t>(c[2]) << 8) | c[3]
                                 : (static_cast<std::size_t>(c[0]) << 8) | c[1];
      if (off + n > avail) {
        throw PsdError("PSD RLE channel is truncated");
      }
      unpack_bits(p + off, n, raw.data() + static_cast<std::size_t>(y) * row, row);
      off += n;
    }
  } else if (compression == 2 || compression == 3) {
    raw = inflate_all(p, avail, total);
    if (compression == 3) {
      for (int y = 0; y < h; ++y) {
        std::uint8_t *r = raw.data() + static_cast<std::size_t>(y) * row;
        if (bpc == 1) {
          for (std::size_t x = 1; x < row; ++x) {
            r[x] = static_cast<std::uint8_t>(r[x] + r[x - 1]);
          }
        } else {
          for (int x = 1; x < w; ++x) {
            const unsigned prev = (r[(x - 1) * 2] << 8) | r[(x - 1) * 2 + 1];
            const unsigned cur = (r[x * 2] << 8) | r[x * 2 + 1];
            const unsigned v = (prev + cur) & 0xffffu;
            r[x * 2] = static_cast<std::uint8_t>(v >> 8);
            r[x * 2 + 1] = static_cast<std::uint8_t>(v & 0xff);
          }
        }
      }
    }
  } else {
    throw PsdError("PSD channel uses unknown compression " + std::to_string(compression));
  }
  if (bpc == 1) {
    return raw;
  }
  for (std::size_t i = 0; i < out.size(); ++i) {
    const unsigned v = (raw[i * 2] << 8) | raw[i * 2 + 1];
    out[i] = static_cast<std::uint8_t>((v * 255u + 32767u) / 65535u);
  }
  return out;
}

struct ChannelRef {
  int id = 0;
  std::uint64_t length = 0;
  std::size_t offset = 0;
};

struct Record {
  PsdLayer layer;
  std::vector<ChannelRef> channels;
};

IRect rect_from(std::int32_t top, std::int32_t left, std::int32_t bottom, std::int32_t right) {
  if (bottom < top || right < left || static_cast<std::int64_t>(right) - left > kMaxPsdSide ||
      static_cast<std::int64_t>(bottom) - top > kMaxPsdSide) {
    throw PsdError("PSD layer has an invalid rectangle");
  }
  return {left, top, right - left, bottom - top};
}

void parse_extra(Reader &r, std::size_t end, PsdLayer &layer, bool wide_file) {
  const std::uint32_t mask_len = r.u32();
  const std::size_t mask_end = r.pos() + mask_len;
  if (mask_len >= 18) {
    const std::int32_t top = r.i32();
    const std::int32_t left = r.i32();
    const std::int32_t bottom = r.i32();
    const std::int32_t right = r.i32();
    layer.mask.rect = rect_from(top, left, bottom, right);
    layer.mask.default_color = r.u8();
    layer.mask.disabled = (r.u8() & 0x02) != 0;
  }
  r.seek(mask_end);
  r.skip(r.u32());
  const std::uint8_t name_len = r.u8();
  r.need(name_len);
  layer.name = mac_roman_to_utf8(std::string(reinterpret_cast<const char *>(r.at(r.pos())), name_len));
  r.skip(name_len);
  const std::size_t pad = (4 - ((1u + name_len) % 4)) % 4;
  r.skip(pad);
  while (r.pos() + 12 <= end) {
    const std::string sig = r.key();
    if (sig != "8BIM" && sig != "8B64") {
      break;
    }
    const std::string key = r.key();
    const std::uint64_t len = r.length(wide_file && wide_block(key));
    const std::size_t start = r.pos();
    if (start + len > end) {
      throw PsdError("PSD layer block " + key + " runs past the layer record");
    }
    layer.blocks.push_back(key);
    if (key == "luni" && len >= 4) {
      const std::uint32_t count = r.u32();
      if (4 + static_cast<std::uint64_t>(count) * 2 <= len) {
        std::vector<std::uint16_t> units(count);
        for (auto &u : units) {
          u = r.u16();
        }
        layer.name = utf16_to_utf8(units);
      }
    } else if ((key == "lsct" || key == "lsdk") && len >= 4) {
      const std::uint32_t type = r.u32();
      layer.section = type == 1   ? PsdSection::GroupOpen
                      : type == 2 ? PsdSection::GroupClosed
                      : type == 3 ? PsdSection::GroupEnd
                                  : PsdSection::None;
      if (len >= 12 && r.key() == "8BIM") {
        layer.blend_key = r.key();
      }
    } else if (key == "iOpa" && len >= 1) {
      layer.fill = r.u8();
    } else if (key == "lspf" && len >= 4) {
      layer.protect = r.u32();
    }
    r.seek(start + len);
    if ((len & 1) != 0 && r.pos() < end && r.pos() + 4 <= r.size() && std::memcmp(r.at(r.pos()), "8B", 2) != 0) {
      r.skip(1);
    }
  }
  r.seek(end);
}

void parse_layers(Reader &r, std::size_t end, PsdDocument &doc, ThreadPool &pool) {
  const int count = std::abs(static_cast<int>(r.i16()));
  const bool wide = doc.version == 2;
  std::vector<Record> records(static_cast<std::size_t>(count));
  for (Record &rec : records) {
    const std::int32_t top = r.i32();
    const std::int32_t left = r.i32();
    const std::int32_t bottom = r.i32();
    const std::int32_t right = r.i32();
    rec.layer.rect = rect_from(top, left, bottom, right);
    const int channels = r.u16();
    if (channels > 56) {
      throw PsdError("PSD layer has too many channels");
    }
    for (int c = 0; c < channels; ++c) {
      ChannelRef ref;
      ref.id = r.i16();
      ref.length = r.length(wide);
      rec.channels.push_back(ref);
    }
    if (r.key() != "8BIM") {
      throw PsdError("PSD layer record has a bad blend signature");
    }
    rec.layer.blend_key = r.key();
    rec.layer.opacity = r.u8();
    rec.layer.clipping = r.u8() != 0;
    rec.layer.visible = (r.u8() & 0x02) == 0;
    r.u8();
    const std::uint32_t extra = r.u32();
    const std::size_t extra_end = r.pos() + extra;
    if (extra_end > end) {
      throw PsdError("PSD layer record runs past the layer section");
    }
    parse_extra(r, extra_end, rec.layer, wide);
  }
  for (Record &rec : records) {
    for (ChannelRef &ref : rec.channels) {
      ref.offset = r.pos();
      r.skip(ref.length);
    }
  }
  struct Job {
    std::size_t record;
    std::size_t channel;
  };
  std::vector<Job> jobs;
  for (std::size_t i = 0; i < records.size(); ++i) {
    for (std::size_t c = 0; c < records[i].channels.size(); ++c) {
      jobs.push_back({i, c});
    }
  }
  std::vector<std::vector<std::uint8_t>> planes(jobs.size());
  pool.parallel_for(jobs.size(), [&](std::size_t j) {
    const Record &rec = records[jobs[j].record];
    const ChannelRef &ref = rec.channels[jobs[j].channel];
    if (ref.id < -2) {
      return;
    }
    const IRect area = ref.id == -2 ? rec.layer.mask.rect : rec.layer.rect;
    planes[j] = decode_channel(r.at(ref.offset), ref.length, area.w, area.h, doc.depth, wide);
  });
  const IRect canvas{0, 0, doc.width, doc.height};
  std::size_t j = 0;
  for (Record &rec : records) {
    PsdLayer &layer = rec.layer;
    layer.pixels = intersect(layer.rect, canvas);
    const std::size_t pixels = static_cast<std::size_t>(layer.pixels.w) * static_cast<std::size_t>(layer.pixels.h);
    layer.rgba.assign(pixels * 4, 0);
    bool has_alpha = false;
    for (std::size_t c = 0; c < rec.channels.size(); ++c, ++j) {
      const int id = rec.channels[c].id;
      std::vector<std::uint8_t> &plane = planes[j];
      if (id == -2) {
        layer.has_mask = true;
        layer.mask.bytes = std::move(plane);
        continue;
      }
      const int lane = id == -1 ? 3 : doc.color_mode == 1 ? (id == 0 ? 0 : -1) : (id <= 2 ? id : -1);
      if (lane < 0 || plane.empty()) {
        continue;
      }
      has_alpha = has_alpha || lane == 3;
      for (int y = 0; y < layer.pixels.h; ++y) {
        const std::uint8_t *src = plane.data() +
                                  static_cast<std::size_t>(layer.pixels.y - layer.rect.y + y) * layer.rect.w +
                                  static_cast<std::size_t>(layer.pixels.x - layer.rect.x);
        std::uint8_t *dst = layer.rgba.data() + static_cast<std::size_t>(y) * layer.pixels.w * 4;
        for (int x = 0; x < layer.pixels.w; ++x) {
          dst[x * 4 + lane] = src[x];
          if (doc.color_mode == 1 && lane == 0) {
            dst[x * 4 + 1] = src[x];
            dst[x * 4 + 2] = src[x];
          }
        }
      }
    }
    if (!has_alpha) {
      for (std::size_t i = 0; i < pixels; ++i) {
        layer.rgba[i * 4 + 3] = 255;
      }
    }
    doc.layers.push_back(std::move(layer));
  }
  r.seek(end);
}

// Image resources: alpha channel names (1006 Pascal, 1045 Unicode) and paths (2000..2997).
void parse_resources(Reader &r, PsdDocument &doc) {
  const std::uint32_t len = r.u32();
  const std::size_t end = r.pos() + len;
  if (end > r.size()) {
    throw PsdError("PSD image resources are truncated");
  }
  std::vector<std::string> pascal;
  std::vector<std::string> unicode;
  while (r.pos() + 12 <= end) {
    if (r.key() != "8BIM") {
      break;
    }
    const std::uint16_t id = r.u16();
    const std::uint8_t nlen = r.u8();
    r.need(nlen);
    std::string name(reinterpret_cast<const char *>(r.at(r.pos())), nlen);
    r.skip(nlen);
    if ((nlen + 1) % 2 != 0) {
      r.skip(1);
    }
    const std::uint32_t size = r.u32();
    const std::size_t start = r.pos();
    if (start + size > end) {
      break;
    }
    if (id == 1006) {
      while (r.pos() < start + size) {
        const std::uint8_t n = r.u8();
        if (r.pos() + n > start + size) {
          break;
        }
        pascal.push_back(mac_roman_to_utf8(std::string(reinterpret_cast<const char *>(r.at(r.pos())), n)));
        r.skip(n);
      }
    } else if (id == 1045) {
      while (r.pos() + 4 <= start + size) {
        const std::uint32_t n = r.u32();
        if (r.pos() + static_cast<std::size_t>(n) * 2 > start + size) {
          break;
        }
        std::string s;
        for (std::uint32_t i = 0; i < n; ++i) {
          const std::uint16_t c = r.u16();
          if (c == 0) {
            continue;
          }
          if (c < 0x80) {
            s.push_back(static_cast<char>(c));
          } else if (c < 0x800) {
            s.push_back(static_cast<char>(0xC0 | (c >> 6)));
            s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
          } else {
            s.push_back(static_cast<char>(0xE0 | (c >> 12)));
            s.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
          }
        }
        unicode.push_back(std::move(s));
      }
    } else if (id >= 2000 && id <= 2997) {
      doc.paths.push_back({id, mac_roman_to_utf8(name), std::vector<std::uint8_t>(r.at(start), r.at(start) + size)});
    }
    r.seek(start + size + (size % 2));
  }
  doc.alpha_names = !unicode.empty() ? unicode : pascal;
  r.seek(end);
}

void parse_merged(Reader &r, int channels, PsdDocument &doc, ThreadPool &pool, bool composite = true) {
  const bool wide = doc.version == 2;
  const int compression = r.u16();
  const int w = doc.width;
  const int h = doc.height;
  const std::size_t bpc = doc.depth == 16 ? 2 : 1;
  const std::size_t plane = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * bpc;
  const int lanes = doc.color_mode == 1 ? 1 : 3;
  const int used = std::min(channels, lanes + (doc.has_layer_section ? 1 : 0));
  // Photoshop names every channel after the colour ones (resources 1006 / 1045), the
  // merged transparency first as "Transparency"; the rest are alpha channels.
  int named = std::min(static_cast<int>(doc.alpha_names.size()), std::max(0, channels - lanes));
  int first = channels - named;
  if (named > 0 && doc.alpha_names.front() == "Transparency") {
    doc.alpha_names.erase(doc.alpha_names.begin());
    --named;
    ++first;
  }
  const int alphas = named;
  std::vector<int> want;
  for (int c = 0; c < (composite ? used : 0); ++c) {
    want.push_back(c);
  }
  for (int c = first; c < first + alphas; ++c) {
    if (std::find(want.begin(), want.end(), c) == want.end()) {
      want.push_back(c);
    }
  }
  std::vector<std::vector<std::uint8_t>> planes(static_cast<std::size_t>(channels));
  if (compression == 0 || compression == 1) {
    std::vector<std::size_t> starts(static_cast<std::size_t>(channels) + 1, r.pos());
    std::vector<std::size_t> lengths(static_cast<std::size_t>(channels));
    if (compression == 0) {
      for (int c = 0; c < channels; ++c) {
        starts[static_cast<std::size_t>(c)] = r.pos() + static_cast<std::size_t>(c) * plane;
        lengths[static_cast<std::size_t>(c)] = plane;
      }
    } else {
      const std::size_t width = wide ? 4 : 2;
      std::size_t off = r.pos() + static_cast<std::size_t>(channels) * static_cast<std::size_t>(h) * width;
      for (int c = 0; c < channels; ++c) {
        std::size_t sum = 0;
        for (int y = 0; y < h; ++y) {
          r.need(width);
          sum += wide ? r.u32() : r.u16();
        }
        starts[static_cast<std::size_t>(c)] = off;
        lengths[static_cast<std::size_t>(c)] = sum;
        off += sum;
      }
    }
    pool.parallel_for(want.size(), [&](std::size_t k) {
      const std::size_t c = static_cast<std::size_t>(want[k]);
      const std::size_t start = starts[c];
      if (start + lengths[c] > r.size()) {
        throw PsdError("PSD image data is truncated");
      }
      std::vector<std::uint8_t> packed(2 + (compression == 1 ? static_cast<std::size_t>(h) * (wide ? 4 : 2) : 0));
      packed[1] = static_cast<std::uint8_t>(compression);
      if (compression == 1) {
        std::size_t rows_at =
            starts[0] - static_cast<std::size_t>(channels) * static_cast<std::size_t>(h) * (wide ? 4 : 2);
        std::memcpy(packed.data() + 2, r.at(rows_at + c * static_cast<std::size_t>(h) * (wide ? 4 : 2)),
                    static_cast<std::size_t>(h) * (wide ? 4 : 2));
      }
      packed.insert(packed.end(), r.at(start), r.at(start) + lengths[c]);
      planes[c] = decode_channel(packed.data(), packed.size(), w, h, doc.depth, wide);
    });
  } else {
    throw PsdError("PSD composite image uses ZIP compression, which is not supported");
  }
  doc.alpha_planes.clear();
  for (int c = first; c < first + alphas; ++c) {
    doc.alpha_planes.push_back(std::move(planes[static_cast<std::size_t>(c)]));
  }
  doc.alpha_names.resize(static_cast<std::size_t>(alphas));
  if (!composite) {
    return;
  }
  doc.merged.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 255);
  for (std::size_t i = 0; i < static_cast<std::size_t>(w) * static_cast<std::size_t>(h); ++i) {
    for (int c = 0; c < 3; ++c) {
      doc.merged[i * 4 + static_cast<std::size_t>(c)] = planes[lanes == 1 ? 0 : static_cast<std::size_t>(c)][i];
    }
    if (used > lanes) {
      const unsigned a = planes[static_cast<std::size_t>(lanes)][i];
      doc.merged[i * 4 + 3] = static_cast<std::uint8_t>(a);
      for (int c = 0; c < 3; ++c) {
        std::uint8_t &v = doc.merged[i * 4 + static_cast<std::size_t>(c)];
        const int unmatted = a == 0
                                 ? 0
                                 : ((static_cast<int>(v) - static_cast<int>(255 - a)) * 255 + static_cast<int>(a / 2)) /
                                       static_cast<int>(a);
        v = static_cast<std::uint8_t>(std::clamp(unmatted, 0, 255));
      }
    }
  }
}

}

bool psd_signature(const std::uint8_t *data, std::size_t size) {
  return size >= 4 && std::memcmp(data, "8BPS", 4) == 0;
}

bool psd_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height) {
  if (size < 26 || !psd_signature(data, size)) {
    return false;
  }
  Reader r(data, size);
  r.skip(14);
  height = static_cast<int>(r.u32());
  width = static_cast<int>(r.u32());
  return width > 0 && height > 0 && width <= kMaxPsdSide && height <= kMaxPsdSide;
}

bool read_psd(const std::uint8_t *data, std::size_t size, PsdDocument &out, std::string &error, ThreadPool &pool) {
  try {
    Reader r(data, size);
    if (r.key() != "8BPS") {
      throw PsdError("not a PSD file");
    }
    out.version = r.u16();
    if (out.version != 1 && out.version != 2) {
      throw PsdError("PSD version " + std::to_string(out.version) + " is not supported");
    }
    const bool wide = out.version == 2;
    r.skip(6);
    const int channels = r.u16();
    out.height = static_cast<int>(r.u32());
    out.width = static_cast<int>(r.u32());
    out.depth = r.u16();
    out.color_mode = r.u16();
    if (out.width <= 0 || out.height <= 0 || out.width > kMaxPsdSide || out.height > kMaxPsdSide) {
      throw PsdError("PSD has invalid dimensions");
    }
    if (out.depth != 8 && out.depth != 16) {
      throw PsdError("PSD bit depth " + std::to_string(out.depth) + " is not supported (8 and 16 are)");
    }
    if (out.color_mode != 3 && out.color_mode != 1) {
      static const char *const kModes[] = {"Bitmap", "Grayscale", "Indexed",      "RGB",     "CMYK",
                                           "",       "",          "Multichannel", "Duotone", "Lab"};
      const std::string name = out.color_mode >= 0 && out.color_mode < 10 ? kModes[out.color_mode] : "";
      throw PsdError("PSD color mode " + (name.empty() ? std::to_string(out.color_mode) : name) +
                     " is not supported (RGB and Grayscale are)");
    }
    r.skip(r.u32());
    parse_resources(r, out);
    const std::uint64_t lm_len = r.length(wide);
    const std::size_t lm_end = r.pos() + static_cast<std::size_t>(lm_len);
    if (lm_end > size) {
      throw PsdError("PSD file is truncated");
    }
    if (lm_len > 0) {
      const std::uint64_t li_len = r.length(wide);
      const std::size_t li_end = r.pos() + static_cast<std::size_t>(li_len);
      if (li_end > lm_end) {
        throw PsdError("PSD layer section is truncated");
      }
      if (li_len > 0) {
        out.has_layer_section = true;
        parse_layers(r, li_end, out, pool);
      }
      r.seek(li_end);
      if (r.pos() + 4 <= lm_end) {
        r.skip(r.u32());
      }
      while (r.pos() + 12 <= lm_end) {
        const std::string sig = r.key();
        if (sig != "8BIM" && sig != "8B64") {
          break;
        }
        const std::string key = r.key();
        const std::uint64_t len = r.length(wide && wide_block(key));
        const std::size_t start = r.pos();
        if (start + len > lm_end) {
          break;
        }
        if ((key == "Lr16" || key == "Layr") && out.layers.empty() && len > 0) {
          out.has_layer_section = true;
          parse_layers(r, start + static_cast<std::size_t>(len), out, pool);
        }
        r.seek(start + len);
        while (r.pos() < lm_end && r.pos() % 4 != 0 && *r.at(r.pos()) == 0) {
          r.skip(1);
        }
      }
      r.seek(lm_end);
    }
    if (out.layers.empty() || !out.alpha_names.empty()) {
      parse_merged(r, channels, out, pool, out.layers.empty());
    }
    return true;
  } catch (const PsdError &e) {
    error = e.what();
  } catch (const std::bad_alloc &) {
    throw;
  } catch (const std::exception &e) {
    error = std::string("PSD read failed: ") + e.what();
  }
  return false;
}

namespace {

void pack_bits(const std::uint8_t *src, std::size_t n, ByteBuffer &out) {
  std::size_t i = 0;
  while (i < n) {
    std::size_t run = 1;
    while (i + run < n && run < 128 && src[i + run] == src[i]) {
      ++run;
    }
    if (run >= 3) {
      out.push_back(static_cast<std::uint8_t>(257 - run));
      out.push_back(src[i]);
      i += run;
      continue;
    }
    std::size_t start = i;
    std::size_t len = 0;
    while (i < n && len < 128) {
      if (i + 2 < n && src[i] == src[i + 1] && src[i] == src[i + 2]) {
        break;
      }
      ++i;
      ++len;
    }
    out.push_back(static_cast<std::uint8_t>(len - 1));
    out.insert(out.end(), src + start, src + start + len);
  }
}

class Writer {
public:
  explicit Writer(const PsdSink &sink) : sink_(sink) {}

  void bytes(const void *data, std::size_t n) {
    if (n > 0) {
      sink_(static_cast<const std::uint8_t *>(data), n);
    }
  }
  void u8(std::uint8_t v) { bytes(&v, 1); }
  void u16(std::uint16_t v) {
    const std::uint8_t b[2] = {static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)};
    bytes(b, 2);
  }
  void u32(std::uint32_t v) {
    const std::uint8_t b[4] = {static_cast<std::uint8_t>(v >> 24), static_cast<std::uint8_t>(v >> 16),
                               static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)};
    bytes(b, 4);
  }
  void key(const char *k) { bytes(k, 4); }

private:
  const PsdSink &sink_;
};

struct Plane {
  int id = 0;
  IRect rect;
  int lane = 0;
  bool mask = false;
  std::vector<std::uint16_t> rows;
  std::uint64_t length = 2;
};

using PlaneRows = std::function<void(int y, int rows, std::uint8_t *dst, std::size_t stride)>;

void scan_rows(const IRect &rect, int lanes, const PlaneRows &read, ThreadPool &pool,
               const std::function<void(int y, int rows, const std::uint8_t *band, std::size_t stride)> &use) {
  if (rect.empty()) {
    return;
  }
  const std::size_t stride = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(lanes);
  ByteBuffer band(stride * static_cast<std::size_t>(std::min(kBandRows, rect.h)));
  for (int y = 0; y < rect.h; y += kBandRows) {
    const int rows = std::min(kBandRows, rect.h - y);
    read(y, rows, band.data(), stride);
    use(y, rows, band.data(), stride);
  }
  (void)pool;
}

void measure(const std::vector<Plane *> &planes, int lanes, const PlaneRows &read, ThreadPool &pool) {
  const IRect rect = planes.front()->rect;
  for (Plane *plane : planes) {
    plane->rows.assign(static_cast<std::size_t>(rect.h), 0);
  }
  scan_rows(rect, lanes, read, pool, [&](int y, int rows, const std::uint8_t *band, std::size_t stride) {
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      std::vector<std::uint8_t> line(static_cast<std::size_t>(rect.w));
      ByteBuffer packed;
      const std::uint8_t *src = band + r * stride;
      for (Plane *plane : planes) {
        for (int x = 0; x < rect.w; ++x) {
          line[static_cast<std::size_t>(x)] = src[static_cast<std::size_t>(x) * lanes + plane->lane];
        }
        packed.clear();
        pack_bits(line.data(), line.size(), packed);
        plane->rows[static_cast<std::size_t>(y) + r] = static_cast<std::uint16_t>(packed.size());
      }
    });
  });
  for (Plane *plane : planes) {
    std::uint64_t total = rect.empty() ? 2 : 2 + static_cast<std::uint64_t>(rect.h) * 2;
    for (std::uint16_t n : plane->rows) {
      total += n;
    }
    plane->length = total;
  }
}

void emit(const Plane &plane, int lanes, const PlaneRows &read, Writer &out, ThreadPool &pool) {
  if (plane.rect.empty()) {
    out.u16(0);
    return;
  }
  out.u16(1);
  for (std::uint16_t n : plane.rows) {
    out.u16(n);
  }
  scan_rows(plane.rect, lanes, read, pool, [&](int y, int rows, const std::uint8_t *band, std::size_t stride) {
    std::vector<ByteBuffer> packed(static_cast<std::size_t>(rows));
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      std::vector<std::uint8_t> line(static_cast<std::size_t>(plane.rect.w));
      const std::uint8_t *src = band + r * stride;
      for (int x = 0; x < plane.rect.w; ++x) {
        line[static_cast<std::size_t>(x)] = src[static_cast<std::size_t>(x) * lanes + plane.lane];
      }
      pack_bits(line.data(), line.size(), packed[r]);
    });
    for (int r = 0; r < rows; ++r) {
      if (packed[static_cast<std::size_t>(r)].size() != plane.rows[static_cast<std::size_t>(y + r)]) {
        fail(StatusCode::InternalError, "PSD layer pixels changed while exporting");
      }
      out.bytes(packed[static_cast<std::size_t>(r)].data(), packed[static_cast<std::size_t>(r)].size());
    }
  });
}

const char *pad_key(const std::string &key) { return key.size() == 4 ? key.c_str() : "norm"; }

}

void write_psd(int width, int height, const std::vector<PsdOutLayer> &layers, const PsdRows &merged,
               const PsdSink &sink, ThreadPool &pool, const std::vector<PsdOutChannel> &channels,
               const std::vector<PsdResource> &resources) {
  struct Prepared {
    const PsdOutLayer *layer;
    std::vector<Plane> planes;
    ByteBuffer extra;
  };
  std::vector<Prepared> prepared;
  std::uint64_t info = 2;
  for (const PsdOutLayer &layer : layers) {
    Prepared p{&layer, {}, {}};
    const int ids[4] = {-1, 0, 1, 2};
    const int lanes[4] = {3, 0, 1, 2};
    for (int i = 0; i < 4; ++i) {
      Plane plane;
      plane.id = ids[i];
      plane.rect = layer.rect;
      plane.lane = lanes[i];
      p.planes.push_back(std::move(plane));
    }
    if (layer.has_mask) {
      Plane plane;
      plane.id = -2;
      plane.rect = layer.mask_rect;
      plane.mask = true;
      p.planes.push_back(std::move(plane));
    }
    measure({&p.planes[0], &p.planes[1], &p.planes[2], &p.planes[3]}, 4, layer.rgba, pool);
    if (layer.has_mask) {
      measure({&p.planes[4]}, 1, layer.mask, pool);
    }
    ByteBuffer &x = p.extra;
    auto put32 = [&](std::uint32_t v) {
      for (int s = 24; s >= 0; s -= 8) {
        x.push_back(static_cast<std::uint8_t>(v >> s));
      }
    };
    if (layer.has_mask) {
      put32(20);
      put32(static_cast<std::uint32_t>(layer.mask_rect.y));
      put32(static_cast<std::uint32_t>(layer.mask_rect.x));
      put32(static_cast<std::uint32_t>(layer.mask_rect.bottom()));
      put32(static_cast<std::uint32_t>(layer.mask_rect.right()));
      x.push_back(layer.mask_default);
      x.push_back(layer.mask_disabled ? 0x02 : 0x00);
      x.push_back(0);
      x.push_back(0);
    } else {
      put32(0);
    }
    put32(0);
    std::string pascal = utf8_to_mac_roman(layer.name).substr(0, 255);
    x.push_back(static_cast<std::uint8_t>(pascal.size()));
    x.insert(x.end(), pascal.begin(), pascal.end());
    while ((1 + pascal.size()) % 4 != 0) {
      x.push_back(0);
      pascal.push_back('\0');
    }
    const std::vector<std::uint16_t> units = utf8_to_utf16(layer.name);
    x.insert(x.end(), {'8', 'B', 'I', 'M', 'l', 'u', 'n', 'i'});
    std::uint32_t luni = 4 + static_cast<std::uint32_t>(units.size()) * 2;
    const std::uint32_t padded = (luni + 3) & ~3u;
    put32(padded);
    put32(static_cast<std::uint32_t>(units.size()));
    for (std::uint16_t u : units) {
      x.push_back(static_cast<std::uint8_t>(u >> 8));
      x.push_back(static_cast<std::uint8_t>(u));
    }
    for (std::uint32_t i = luni; i < padded; ++i) {
      x.push_back(0);
    }
    if (layer.fill != 255) {
      x.insert(x.end(), {'8', 'B', 'I', 'M', 'i', 'O', 'p', 'a'});
      put32(4);
      x.insert(x.end(), {layer.fill, 0, 0, 0});
    }
    if (layer.protect != 0) {
      x.insert(x.end(), {'8', 'B', 'I', 'M', 'l', 's', 'p', 'f'});
      put32(4);
      put32(layer.protect);
    }
    if (layer.section != PsdSection::None) {
      x.insert(x.end(), {'8', 'B', 'I', 'M', 'l', 's', 'c', 't'});
      put32(12);
      put32(layer.section == PsdSection::GroupEnd ? 3u : layer.section == PsdSection::GroupClosed ? 2u : 1u);
      x.insert(x.end(), {'8', 'B', 'I', 'M'});
      const std::string key = layer.blend_key.size() == 4 ? layer.blend_key : "pass";
      x.insert(x.end(), key.begin(), key.end());
    }
    info += 16 + 2 + static_cast<std::uint64_t>(p.planes.size()) * 6 + 12 + 4 + x.size();
    for (const Plane &plane : p.planes) {
      info += plane.length;
    }
    prepared.push_back(std::move(p));
  }
  if (info % 2 != 0) {
    ++info;
  }
  const IRect canvas{0, 0, width, height};
  const PsdRows matted = [&merged, width](int y, int rows, std::uint8_t *dst, std::size_t stride) {
    merged(y, rows, dst, stride);
    for (int r = 0; r < rows; ++r) {
      std::uint8_t *p = dst + static_cast<std::size_t>(r) * stride;
      for (int x = 0; x < width; ++x, p += 4) {
        const unsigned a = p[3];
        for (int c = 0; c < 3; ++c) {
          p[c] = static_cast<std::uint8_t>((p[c] * a + 255u * (255u - a) + 127u) / 255u);
        }
      }
    }
  };
  std::vector<Plane> merged_planes(4);
  for (int c = 0; c < 4; ++c) {
    merged_planes[static_cast<std::size_t>(c)].rect = canvas;
    merged_planes[static_cast<std::size_t>(c)].lane = c;
  }
  measure({&merged_planes[0], &merged_planes[1], &merged_planes[2], &merged_planes[3]}, 4, matted, pool);
  // Alpha channels follow the composite's four channels, named by resources 1006 / 1045.
  std::vector<Plane> alpha_planes(channels.size());
  for (std::size_t i = 0; i < channels.size(); ++i) {
    alpha_planes[i].rect = canvas;
    measure({&alpha_planes[i]}, 1, channels[i].rows, pool);
  }
  std::vector<PsdResource> blocks = resources;
  if (!channels.empty()) {
    PsdResource pascal{1006, "", {}};
    PsdResource unicode{1045, "", {}};
    std::vector<std::string> names{"Transparency"};
    for (const PsdOutChannel &ch : channels) {
      names.push_back(ch.name);
    }
    for (const std::string &n : names) {
      const std::string roman = utf8_to_mac_roman(n).substr(0, 255);
      pascal.data.push_back(static_cast<std::uint8_t>(roman.size()));
      pascal.data.insert(pascal.data.end(), roman.begin(), roman.end());
      std::vector<std::uint16_t> units;
      for (std::size_t i = 0; i < n.size();) {
        const unsigned char c = static_cast<unsigned char>(n[i]);
        std::uint32_t cp = c;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        cp = extra == 0 ? c : c & (0x3F >> extra);
        for (int k = 1; k <= extra && i + static_cast<std::size_t>(k) < n.size(); ++k) {
          cp = (cp << 6) | (static_cast<unsigned char>(n[i + static_cast<std::size_t>(k)]) & 0x3F);
        }
        i += static_cast<std::size_t>(extra) + 1;
        units.push_back(static_cast<std::uint16_t>(cp > 0xFFFF ? 0xFFFD : cp));
      }
      units.push_back(0); // Photoshop ends each name with NUL
      const std::uint32_t count = static_cast<std::uint32_t>(units.size());
      for (int b = 3; b >= 0; --b) {
        unicode.data.push_back(static_cast<std::uint8_t>(count >> (8 * b)));
      }
      for (std::uint16_t u : units) {
        unicode.data.push_back(static_cast<std::uint8_t>(u >> 8));
        unicode.data.push_back(static_cast<std::uint8_t>(u & 0xFF));
      }
    }
    // Alpha identifiers (1053): 0 marks the merged transparency, as Photoshop writes it.
    PsdResource ids{1053, "", {}};
    for (std::uint32_t i = 0; i < names.size(); ++i) {
      for (int b = 3; b >= 0; --b) {
        ids.data.push_back(static_cast<std::uint8_t>(i >> (8 * b)));
      }
    }
    blocks.push_back(std::move(pascal));
    blocks.push_back(std::move(unicode));
    blocks.push_back(std::move(ids));
  }
  std::uint64_t resource_len = 0;
  for (const PsdResource &b : blocks) {
    const std::size_t name = utf8_to_mac_roman(b.name).substr(0, 255).size();
    resource_len += 4 + 2 + name + 1 + ((name + 1) % 2) + 4 + b.data.size() + (b.data.size() % 2);
  }
  if (info + 4 + 4 > 0xffffffffull) {
    fail(StatusCode::Unsupported, "PSD layer data exceeds 4 GiB; PSB export is not supported");
  }
  Writer out(sink);
  out.key("8BPS");
  out.u16(1);
  const std::uint8_t reserved[6] = {0, 0, 0, 0, 0, 0};
  out.bytes(reserved, 6);
  out.u16(static_cast<std::uint16_t>(4 + channels.size()));
  out.u32(static_cast<std::uint32_t>(height));
  out.u32(static_cast<std::uint32_t>(width));
  out.u16(8);
  out.u16(3);
  out.u32(0);
  out.u32(static_cast<std::uint32_t>(resource_len));
  for (const PsdResource &b : blocks) {
    const std::string name = utf8_to_mac_roman(b.name).substr(0, 255);
    out.key("8BIM");
    out.u16(b.id);
    out.u8(static_cast<std::uint8_t>(name.size()));
    out.bytes(name.data(), name.size());
    if ((name.size() + 1) % 2 != 0) {
      out.u8(0);
    }
    out.u32(static_cast<std::uint32_t>(b.data.size()));
    out.bytes(b.data.data(), b.data.size());
    if (b.data.size() % 2 != 0) {
      out.u8(0);
    }
  }
  out.u32(static_cast<std::uint32_t>(4 + info + 4));
  out.u32(static_cast<std::uint32_t>(info));
  out.u16(static_cast<std::uint16_t>(-static_cast<int>(layers.size())));
  for (const Prepared &p : prepared) {
    const PsdOutLayer &layer = *p.layer;
    out.u32(static_cast<std::uint32_t>(layer.rect.y));
    out.u32(static_cast<std::uint32_t>(layer.rect.x));
    out.u32(static_cast<std::uint32_t>(layer.rect.bottom()));
    out.u32(static_cast<std::uint32_t>(layer.rect.right()));
    out.u16(static_cast<std::uint16_t>(p.planes.size()));
    for (const Plane &plane : p.planes) {
      out.u16(static_cast<std::uint16_t>(plane.id));
      out.u32(static_cast<std::uint32_t>(plane.length));
    }
    out.key("8BIM");
    out.key(pad_key(layer.blend_key));
    out.u8(layer.opacity);
    out.u8(layer.clipping ? 1 : 0);
    out.u8(static_cast<std::uint8_t>(0x08 | (layer.visible ? 0 : 0x02)));
    out.u8(0);
    out.u32(static_cast<std::uint32_t>(p.extra.size()));
    out.bytes(p.extra.data(), p.extra.size());
  }
  std::uint64_t written = 2;
  for (const Prepared &p : prepared) {
    written += 16 + 2 + static_cast<std::uint64_t>(p.planes.size()) * 6 + 12 + 4 + p.extra.size();
    for (const Plane &plane : p.planes) {
      emit(plane, plane.mask ? 1 : 4, plane.mask ? p.layer->mask : p.layer->rgba, out, pool);
      written += plane.length;
    }
  }
  if (written % 2 != 0) {
    out.u8(0);
  }
  out.u32(0);
  out.u16(1);
  for (const Plane &plane : merged_planes) {
    for (std::uint16_t n : plane.rows) {
      out.u16(n);
    }
  }
  for (const Plane &plane : alpha_planes) {
    for (std::uint16_t n : plane.rows) {
      out.u16(n);
    }
  }
  for (const Plane &plane : merged_planes) {
    scan_rows(plane.rect, 4, matted, pool, [&](int y, int rows, const std::uint8_t *band, std::size_t stride) {
      std::vector<ByteBuffer> packed(static_cast<std::size_t>(rows));
      pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        std::vector<std::uint8_t> line(static_cast<std::size_t>(width));
        const std::uint8_t *src = band + r * stride;
        for (int x = 0; x < width; ++x) {
          line[static_cast<std::size_t>(x)] = src[static_cast<std::size_t>(x) * 4 + plane.lane];
        }
        pack_bits(line.data(), line.size(), packed[r]);
      });
      for (int r = 0; r < rows; ++r) {
        out.bytes(packed[static_cast<std::size_t>(r)].data(), packed[static_cast<std::size_t>(r)].size());
      }
      (void)y;
    });
  }
  for (std::size_t i = 0; i < channels.size(); ++i) {
    scan_rows(canvas, 1, channels[i].rows, pool, [&](int, int rows, const std::uint8_t *band, std::size_t stride) {
      std::vector<ByteBuffer> packed(static_cast<std::size_t>(rows));
      pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        pack_bits(band + r * stride, static_cast<std::size_t>(width), packed[r]);
      });
      for (int r = 0; r < rows; ++r) {
        out.bytes(packed[static_cast<std::size_t>(r)].data(), packed[static_cast<std::size_t>(r)].size());
      }
    });
  }
}

}
