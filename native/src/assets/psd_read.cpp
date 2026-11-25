#include "editor/psd_codec.hpp"

#include "editor/endian.hpp"
#include "editor/memory.hpp"
#include "editor/overflow.hpp"
#include "editor/status.hpp"
#include "editor/thread_pool.hpp"
#include "editor/zlib_stream.hpp"

#include "psd_internal.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace editor {

using namespace psd_internal;

namespace {

constexpr int kMaxPsdSide = 300000;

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
    std::uint16_t v = load_be16(data_ + pos_);
    pos_ += 2;
    return v;
  }
  std::int16_t i16() { return static_cast<std::int16_t>(u16()); }
  std::uint32_t u32() {
    need(4);
    std::uint32_t v = load_be32(data_ + pos_);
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

bool wide_block(const std::string &key) {
  static const char *const kWide[] = {"LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn",
                                      "Alph", "FMsk", "lnk2", "FEid", "FXid", "PxSD"};
  return std::any_of(std::begin(kWide), std::end(kWide), [&](const char *k) { return key == k; });
}

std::vector<std::uint8_t> decode_channel(const std::uint8_t *src, std::uint64_t len, int w, int h, int depth,
                                         bool wide, std::vector<std::uint8_t> *low = nullptr) {
  const std::size_t bpc = depth == 16 ? 2 : 1;
  const std::size_t row = static_cast<std::size_t>(w) * bpc;
  const std::size_t total = row * static_cast<std::size_t>(h);
  if (total == 0) {
    return {};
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
    const auto row_count = [&](int y) {
      const std::uint8_t *c = p + static_cast<std::size_t>(y) * width;
      return wide ? static_cast<std::size_t>(load_be32(c)) : static_cast<std::size_t>(load_be16(c));
    };
    const std::size_t shortest = 2 * ((row + 127) / 128);
    std::size_t packed = counts;
    for (int y = 0; y < h; ++y) {
      const std::size_t n = row_count(y);
      if (n < shortest || n > avail - packed) {
        throw PsdError("PSD RLE channel is truncated");
      }
      packed += n;
    }
    raw.resize(total);
    std::size_t off = counts;
    for (int y = 0; y < h; ++y) {
      const std::size_t n = row_count(y);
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
  std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  if (low) {
    low->resize(out.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
      out[i] = raw[i * 2];
      (*low)[i] = raw[i * 2 + 1];
    }
    return out;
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
    } else if (psd_kept_block(key)) {
      layer.kept.push_back({key, std::vector<std::uint8_t>(r.at(start), r.at(start) + len)});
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
  std::vector<std::vector<std::uint8_t>> lows(jobs.size());
  pool.parallel_for(jobs.size(), [&](std::size_t j) {
    const Record &rec = records[jobs[j].record];
    const ChannelRef &ref = rec.channels[jobs[j].channel];
    if (ref.id < -2) {
      return;
    }
    const IRect area = ref.id == -2 ? rec.layer.mask.rect : rec.layer.rect;
    planes[j] = decode_channel(r.at(ref.offset), ref.length, area.w, area.h, doc.depth, wide,
                               doc.depth == 16 && ref.id >= -1 ? &lows[j] : nullptr);
  });
  const IRect reach{-kMaxOffCanvas, -kMaxOffCanvas, doc.width + 2 * kMaxOffCanvas, doc.height + 2 * kMaxOffCanvas};
  std::size_t j = 0;
  for (Record &rec : records) {
    PsdLayer &layer = rec.layer;
    layer.pixels = intersect(layer.rect, reach);
    const std::size_t pixels = static_cast<std::size_t>(layer.pixels.w) * static_cast<std::size_t>(layer.pixels.h);
    layer.rgba.assign(pixels * 4, 0);
    if (doc.depth == 16) {
      layer.rgba_low.assign(pixels * 4, 0);
    }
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
        if (!layer.rgba_low.empty() && !lows[j].empty()) {
          const std::uint8_t *lsrc = lows[j].data() +
                                     static_cast<std::size_t>(layer.pixels.y - layer.rect.y + y) * layer.rect.w +
                                     static_cast<std::size_t>(layer.pixels.x - layer.rect.x);
          std::uint8_t *ldst = layer.rgba_low.data() + static_cast<std::size_t>(y) * layer.pixels.w * 4;
          for (int x = 0; x < layer.pixels.w; ++x) {
            ldst[x * 4 + lane] = lsrc[x];
            if (doc.color_mode == 1 && lane == 0) {
              ldst[x * 4 + 1] = lsrc[x];
              ldst[x * 4 + 2] = lsrc[x];
            }
          }
        }
      }
    }
    if (!has_alpha) {
      for (std::size_t i = 0; i < pixels; ++i) {
        layer.rgba[i * 4 + 3] = 255;
        if (!layer.rgba_low.empty()) {
          layer.rgba_low[i * 4 + 3] = 255;
        }
      }
    }
    doc.layers.push_back(std::move(layer));
  }
  r.seek(end);
}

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
    } else if (id == 1046 && size >= 2) {
      doc.palette_count = r.u16();
    } else if (id == 1047 && size >= 2) {
      doc.transparent_index = r.u16();
    } else if (id == 1039) {
      doc.icc.assign(r.at(start), r.at(start) + size);
    } else if (id == 1032) {
      doc.guides.assign(r.at(start), r.at(start) + size);
    } else if (id == 1060) {
      doc.xmp.assign(r.at(start), r.at(start) + size);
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
  std::vector<std::vector<std::uint8_t>> merged_lows(static_cast<std::size_t>(channels));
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
      planes[c] = decode_channel(packed.data(), packed.size(), w, h, doc.depth, wide,
                                 doc.depth == 16 && static_cast<int>(c) < lanes ? &merged_lows[c] : nullptr);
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
  if (doc.depth == 16 && used <= lanes && !merged_lows[0].empty()) {
    doc.merged_low.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 255);
    for (std::size_t i = 0; i < static_cast<std::size_t>(w) * static_cast<std::size_t>(h); ++i) {
      for (int c = 0; c < 3; ++c) {
        doc.merged_low[i * 4 + static_cast<std::size_t>(c)] = merged_lows[lanes == 1 ? 0 : static_cast<std::size_t>(c)][i];
      }
    }
  }
}

void parse_flat(Reader &r, int channels, PsdDocument &doc, ThreadPool &pool) {
  const int mode = doc.color_mode;
  const int w = doc.width;
  const int h = doc.height;
  const int row_bytes = (w + 7) / 8;
  doc.layers.clear();
  doc.has_layer_section = false;
  doc.alpha_names.clear();
  if (mode == 0) {
    doc.width = row_bytes;
    doc.depth = 8;
  }
  doc.color_mode = 1;
  parse_merged(r, channels, doc, pool, true);
  doc.color_mode = mode;
  doc.width = w;
  doc.depth = mode == 0 ? 1 : 8;
  doc.alpha_planes.clear();
  doc.alpha_names.clear();
  std::vector<std::uint8_t> src = std::move(doc.merged);
  doc.merged.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 255);
  if (mode == 0) {
    pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
      const std::uint8_t *in = src.data() + y * static_cast<std::size_t>(row_bytes) * 4;
      std::uint8_t *o = doc.merged.data() + y * static_cast<std::size_t>(w) * 4;
      for (int x = 0; x < w; ++x) {
        const bool black = (in[static_cast<std::size_t>(x / 8) * 4] >> (7 - x % 8)) & 1;
        const std::uint8_t v = black ? 0 : 255;
        o[static_cast<std::size_t>(x) * 4] = v;
        o[static_cast<std::size_t>(x) * 4 + 1] = v;
        o[static_cast<std::size_t>(x) * 4 + 2] = v;
      }
    });
    return;
  }
  const int count = doc.palette_count > 0 && doc.palette_count <= 256 ? doc.palette_count : 256;
  doc.palette.resize(static_cast<std::size_t>(count));
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = (y * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
      const int index = std::min(static_cast<int>(src[i]), count - 1);
      const std::array<std::uint8_t, 3> &c = doc.palette[static_cast<std::size_t>(index)];
      doc.merged[i] = c[0];
      doc.merged[i + 1] = c[1];
      doc.merged[i + 2] = c[2];
      doc.merged[i + 3] = index == doc.transparent_index ? 0 : 255;
    }
  });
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

bool psd_kept_block(const std::string &key) {
  static const char *const kKeys[] = {"levl", "curv", "brit", "hue2", "blnc", "vibA", "expA", "mixr", "selc", "thrs",
                                      "post", "nvrt", "phfl", "blwh", "grdm", "CgEd", "SoCo", "GdFl", "lfx2", "lmfx",
                                      "vmsk", "vsms", "lclr"};
  return std::any_of(std::begin(kKeys), std::end(kKeys), [&](const char *k) { return key == k; });
}

std::vector<std::uint8_t> psd_icc(const std::uint8_t *data, std::size_t size) {
  if (size < 30 || std::memcmp(data, "8BPS", 4) != 0) {
    return {};
  }
  std::size_t pos = 26;
  pos += 4 + std::size_t{load_be32(data + pos)};
  if (pos + 4 > size) {
    return {};
  }
  const std::size_t end = std::min(size, pos + 4 + std::size_t{load_be32(data + pos)});
  pos += 4;
  while (pos + 12 <= end && std::memcmp(data + pos, "8BIM", 4) == 0) {
    const std::uint16_t id = load_be16(data + pos + 4);
    const std::size_t nlen = data[pos + 6];
    std::size_t at = pos + 7 + nlen + ((nlen + 1) % 2);
    if (at + 4 > end) {
      break;
    }
    const std::size_t len = load_be32(data + at);
    at += 4;
    if (at + len > end) {
      break;
    }
    if (id == 1039) {
      return std::vector<std::uint8_t>(data + at, data + at + len);
    }
    pos = at + len + (len % 2);
  }
  return {};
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
    if (out.color_mode == 0 && out.depth != 1) {
      throw PsdError("a Bitmap PSD must be 1 bit per pixel");
    }
    if (out.color_mode == 2 && out.depth != 8) {
      throw PsdError("an Indexed Color PSD must be 8 bits per pixel");
    }
    if (out.color_mode != 0 && out.depth != 8 && out.depth != 16) {
      throw PsdError("PSD bit depth " + std::to_string(out.depth) + " is not supported (8 and 16 are)");
    }
    if (out.color_mode > 3) {
      static const char *const kModes[] = {"Bitmap", "Grayscale", "Indexed",      "RGB",     "CMYK",
                                           "",       "",          "Multichannel", "Duotone", "Lab"};
      const std::string name = out.color_mode >= 0 && out.color_mode < 10 ? kModes[out.color_mode] : "";
      throw PsdError("PSD color mode " + (name.empty() ? std::to_string(out.color_mode) : name) +
                     " is not supported (RGB, Grayscale, Indexed Color and Bitmap are)");
    }
    const std::uint32_t mode_data = r.u32();
    if (out.color_mode == 2) {
      if (mode_data < 768) {
        throw PsdError("an Indexed Color PSD has no color table");
      }
      r.need(768);
      const std::uint8_t *table = r.at(r.pos());
      out.palette.resize(256);
      for (std::size_t i = 0; i < 256; ++i) {
        out.palette[i] = {table[i], table[256 + i], table[512 + i]};
      }
    }
    r.skip(mode_data);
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
    if (out.color_mode == 0 || out.color_mode == 2) {
      parse_flat(r, channels, out, pool);
    } else if (out.layers.empty() || !out.alpha_names.empty()) {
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

}
