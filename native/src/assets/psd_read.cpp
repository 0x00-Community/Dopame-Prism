#include "editor/assets/psd_codec.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/off_canvas.hpp"
#include "editor/base/status.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include "psd_internal.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace editor {

using namespace psd_internal;

namespace {

constexpr int kMaxPsdSide = 300000;

ByteReader psd_reader(const std::uint8_t *data, std::size_t size) {
  return ByteReader(data, size, Endian::Big, "PSD file is truncated");
}

std::uint64_t length(ByteReader &r, bool wide) { return wide ? r.u64() : r.u32(); }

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
  const int compression = load_be16(src);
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
      if (!packbits_decode(p + off, n, raw.data() + static_cast<std::size_t>(y) * row, row)) {
        throw PsdError("PSD RLE row is shorter than the layer width");
      }
      off += n;
    }
  } else if (compression == 2 || compression == 3) {
    if (!inflate_fits(avail, total)) {
      throw PsdError("PSD ZIP channel is truncated");
    }
    raw.resize(total);
    if (!inflate_exact(p, avail, raw.data(), total)) {
      throw PsdError("PSD ZIP channel data is corrupt");
    }
    if (compression == 3) {
      for (int y = 0; y < h; ++y) {
        std::uint8_t *r = raw.data() + static_cast<std::size_t>(y) * row;
        if (bpc == 1) {
          for (std::size_t x = 1; x < row; ++x) {
            r[x] = static_cast<std::uint8_t>(r[x] + r[x - 1]);
          }
        } else {
          for (int x = 1; x < w; ++x) {
            const unsigned v = (load_be16(r + (x - 1) * 2) + load_be16(r + x * 2)) & 0xffffu;
            store_be16(r + x * 2, static_cast<std::uint16_t>(v));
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
    const unsigned v = load_be16(raw.data() + i * 2);
    out[i] = static_cast<std::uint8_t>((v * 255u + 32767u) / 65535u);
  }
  return out;
}

struct ChannelPlan {
  int compression = 0;
  int h = 0;
  std::size_t bpc = 1;
  std::size_t row = 0;
  const std::uint8_t *data = nullptr;
  std::size_t avail = 0;
  std::vector<std::size_t> rows;
  std::unique_ptr<InflateReader> zip;
  int next = 0;
  const PsdDocument *file = nullptr;

  bool empty() const { return row == 0 || h == 0; }
};

std::vector<std::size_t> rle_rows(const std::uint8_t *counts, bool wide, int h, std::size_t row, std::size_t avail) {
  const std::size_t width = wide ? 4 : 2;
  const std::size_t shortest = 2 * ((row + 127) / 128);
  std::vector<std::size_t> rows(static_cast<std::size_t>(h) + 1);
  std::size_t packed = 0;
  for (int y = 0; y < h; ++y) {
    const std::uint8_t *c = counts + static_cast<std::size_t>(y) * width;
    const std::size_t n = wide ? static_cast<std::size_t>(load_be32(c)) : static_cast<std::size_t>(load_be16(c));
    if (n < shortest || n > avail - packed) {
      throw PsdError("PSD RLE channel is truncated");
    }
    rows[static_cast<std::size_t>(y)] = packed;
    packed += n;
  }
  rows[static_cast<std::size_t>(h)] = packed;
  return rows;
}

ChannelPlan plan_channel(const std::uint8_t *src, std::uint64_t len, int w, int h, int depth, bool wide) {
  ChannelPlan plan;
  plan.bpc = depth == 16 ? 2 : 1;
  plan.row = static_cast<std::size_t>(w) * plan.bpc;
  plan.h = h;
  const std::size_t total = plan.row * static_cast<std::size_t>(h);
  if (total == 0) {
    return plan;
  }
  if (len < 2) {
    throw PsdError("PSD channel has no compression field");
  }
  plan.compression = load_be16(src);
  plan.data = src + 2;
  plan.avail = static_cast<std::size_t>(len - 2);
  if (plan.compression == 0) {
    if (plan.avail < total) {
      throw PsdError("PSD raw channel is truncated");
    }
  } else if (plan.compression == 1) {
    const std::size_t counts = static_cast<std::size_t>(h) * (wide ? 4 : 2);
    if (plan.avail < counts) {
      throw PsdError("PSD RLE channel is truncated");
    }
    plan.rows = rle_rows(plan.data, wide, h, plan.row, plan.avail - counts);
    plan.data += counts;
    plan.avail -= counts;
  } else if (plan.compression == 2 || plan.compression == 3) {
    if (!inflate_fits(plan.avail, total)) {
      throw PsdError("PSD ZIP channel is truncated");
    }
  } else {
    throw PsdError("PSD channel uses unknown compression " + std::to_string(plan.compression));
  }
  return plan;
}

void unpredict(std::uint8_t *r, std::size_t row, std::size_t bpc) {
  if (bpc == 1) {
    for (std::size_t x = 1; x < row; ++x) {
      r[x] = static_cast<std::uint8_t>(r[x] + r[x - 1]);
    }
    return;
  }
  for (std::size_t x = 1; x < row / 2; ++x) {
    const unsigned v = (load_be16(r + (x - 1) * 2) + load_be16(r + x * 2)) & 0xffffu;
    store_be16(r + x * 2, static_cast<std::uint16_t>(v));
  }
}

const std::uint8_t *fetched(const ChannelPlan &p, std::size_t from, std::size_t size, std::uint8_t *dst) {
  const std::size_t at = static_cast<std::size_t>(p.data - p.file->source) + from;
  if (!p.file->fetch(at, size, dst)) {
    throw PsdError("PSD file could not be read");
  }
  return dst;
}

void decode_rows(ChannelPlan &p, int y0, int n, std::uint8_t *dst, std::vector<std::uint8_t> &packed) {
  if (p.empty() || n <= 0) {
    return;
  }
  const bool fetch = p.file && p.file->fetch;
  if (p.compression == 0) {
    const std::size_t from = static_cast<std::size_t>(y0) * p.row;
    const std::size_t size = static_cast<std::size_t>(n) * p.row;
    if (fetch) {
      fetched(p, from, size, dst);
    } else {
      std::memcpy(dst, p.data + from, size);
    }
    return;
  }
  if (p.compression == 1) {
    const std::uint8_t *base = p.data;
    if (fetch) {
      const std::size_t from = p.rows[static_cast<std::size_t>(y0)];
      packed.resize(p.rows[static_cast<std::size_t>(y0 + n)] - from);
      base = fetched(p, from, packed.size(), packed.data()) - from;
    }
    for (int i = 0; i < n; ++i) {
      const std::size_t y = static_cast<std::size_t>(y0 + i);
      if (!packbits_decode(base + p.rows[y], p.rows[y + 1] - p.rows[y], dst + static_cast<std::size_t>(i) * p.row,
                           p.row)) {
        throw PsdError("PSD RLE row is shorter than the layer width");
      }
    }
    return;
  }
  if (!p.zip) {
    p.zip = std::make_unique<InflateReader>(p.data, p.avail);
  }
  while (p.next < y0) {
    const int skip = std::min(y0 - p.next, n);
    if (!p.zip->read(dst, static_cast<std::size_t>(skip) * p.row)) {
      throw PsdError("PSD ZIP channel data is corrupt");
    }
    p.next += skip;
  }
  if (!p.zip->read(dst, static_cast<std::size_t>(n) * p.row)) {
    throw PsdError("PSD ZIP channel data is corrupt");
  }
  p.next = y0 + n;
  if (p.compression == 3) {
    for (int i = 0; i < n; ++i) {
      unpredict(dst + static_cast<std::size_t>(i) * p.row, p.row, p.bpc);
    }
  }
}

using Strips = std::vector<std::vector<std::uint8_t>>;
using StripFn = std::function<void(int y, int n, const Strips &strips)>;

constexpr int kStripChunk = 16;

void decode_band(std::vector<ChannelPlan> &plans, int y0, int n, Strips &strips, Strips &packed, ThreadPool &pool) {
  struct Job {
    std::size_t plan;
    int y;
    int n;
  };
  std::vector<Job> jobs;
  for (std::size_t c = 0; c < plans.size(); ++c) {
    ChannelPlan &p = plans[c];
    strips[c].resize(p.row * static_cast<std::size_t>(n));
    if (p.empty()) {
      continue;
    }
    if (p.compression >= 2) {
      jobs.push_back({c, 0, n});
      continue;
    }
    for (int y = 0; y < n; y += kStripChunk) {
      jobs.push_back({c, y, std::min(kStripChunk, n - y)});
    }
  }
  if (packed.size() < jobs.size()) {
    packed.resize(jobs.size());
  }
  pool.parallel_for(jobs.size(), [&](std::size_t j) {
    const Job &job = jobs[j];
    ChannelPlan &p = plans[job.plan];
    decode_rows(p, y0 + job.y, job.n, strips[job.plan].data() + static_cast<std::size_t>(job.y) * p.row, packed[j]);
  });
}

void drain_rows(std::vector<ChannelPlan> &plans, int y0, int y1, ThreadPool &pool) {
  if (y1 <= y0) {
    return;
  }
  pool.parallel_for(plans.size(), [&](std::size_t c) {
    ChannelPlan &p = plans[c];
    if (p.empty() || p.compression == 0) {
      return;
    }
    std::vector<std::uint8_t> scratch(p.row * kTileSize);
    std::vector<std::uint8_t> packed;
    for (int y = y0; y < y1; y += kTileSize) {
      decode_rows(p, y, std::min(kTileSize, y1 - y), scratch.data(), packed);
    }
  });
}

int floor_div(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

void stream_rows(std::vector<ChannelPlan> &plans, int first, int count, int origin, int h, const StripFn &emit,
                 ThreadPool &pool) {
  drain_rows(plans, 0, first, pool);
  Strips strips(plans.size());
  Strips packed;
  for (int y = 0; y < count;) {
    const int next = (floor_div(origin + y, kTileSize) + 1) * kTileSize - origin;
    const int n = std::min(count, next) - y;
    decode_band(plans, first + y, n, strips, packed, pool);
    emit(y, n, strips);
    y += n;
  }
  drain_rows(plans, first + count, h, pool);
}

template <std::size_t Step>
void interleave_lanes(std::uint8_t *dst, const std::array<const std::uint8_t *, 4> &src, std::size_t at, int w) {
  const std::uint8_t *r = src[0] + at;
  const std::uint8_t *g = src[1] + at;
  const std::uint8_t *b = src[2] + at;
  const std::uint8_t *a = src[3] + at;
  for (std::size_t x = 0; x < static_cast<std::size_t>(w); ++x) {
    dst[x * 4] = r[x * Step];
    dst[x * 4 + 1] = g[x * Step];
    dst[x * 4 + 2] = b[x * Step];
    dst[x * 4 + 3] = a[x * Step];
  }
}

int layer_lane(int id, int color_mode) {
  return id == -1 ? 3 : color_mode == 1 ? (id == 0 ? 0 : -1) : (id <= 2 ? id : -1);
}

std::uint8_t rounded16(const std::uint8_t *p) {
  return static_cast<std::uint8_t>((load_be16(p) * 255u + 32767u) / 65535u);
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

IRect read_rect(ByteReader &r) {
  const std::int32_t top = r.i32();
  const std::int32_t left = r.i32();
  const std::int32_t bottom = r.i32();
  const std::int32_t right = r.i32();
  return rect_from(top, left, bottom, right);
}

void parse_mask_params(ByteReader &r, std::size_t end, PsdMaskParams &out) {
  if (r.pos() + 1 > end) {
    return;
  }
  const std::uint8_t bits = r.u8();
  if ((bits & 1u) != 0 && r.pos() + 1 <= end) {
    out.user_density = r.u8();
  }
  if ((bits & 2u) != 0 && r.pos() + 8 <= end) {
    out.user_feather = r.f64();
  }
  if ((bits & 4u) != 0 && r.pos() + 1 <= end) {
    out.vector_density = r.u8();
  }
  if ((bits & 8u) != 0 && r.pos() + 8 <= end) {
    out.vector_feather = r.f64();
  }
}

void parse_extra(ByteReader &r, std::size_t end, PsdLayer &layer, bool wide_file, bool real_channel) {
  const std::uint32_t mask_len = r.u32();
  const std::size_t mask_end = r.pos() + mask_len;
  if (mask_len >= 18) {
    layer.mask.rect = read_rect(r);
    layer.mask.default_color = r.u8();
    const std::uint8_t flags = r.u8();
    layer.mask.disabled = (flags & 0x02) != 0;
    layer.mask.from_render = (flags & 0x08) != 0;
    if (real_channel && r.pos() + 18 <= mask_end) {
      layer.real_mask.disabled = (r.u8() & 0x02) != 0;
      layer.real_mask.default_color = r.u8();
      layer.real_mask.rect = read_rect(r);
      layer.has_real_mask = true;
    }
    if ((flags & 0x10) != 0) {
      parse_mask_params(r, mask_end, layer.mask_params);
    }
  }
  r.seek(mask_end);
  const std::uint32_t ranges_len = r.u32();
  r.need(ranges_len);
  layer.blend_ranges.assign(r.at(r.pos()), r.at(r.pos()) + ranges_len);
  r.skip(ranges_len);
  const std::uint8_t name_len = r.u8();
  r.need(name_len);
  layer.name = mac_roman_to_utf8(std::string(reinterpret_cast<const char *>(r.at(r.pos())), name_len));
  r.skip(name_len);
  const std::size_t pad = (4 - ((1u + name_len) % 4)) % 4;
  r.skip(pad);
  while (r.pos() + 12 <= end) {
    const std::string sig = r.fourcc();
    if (sig != "8BIM" && sig != "8B64") {
      break;
    }
    const std::string key = r.fourcc();
    const std::uint64_t len = length(r, wide_file && wide_block(key));
    const std::size_t start = r.pos();
    if (start + len > end) {
      throw PsdError("PSD layer block " + key + " runs past the layer record");
    }
    layer.blocks.push_back(key);
    if (!psd_record_block(key)) {
      layer.kept.push_back({key, std::vector<std::uint8_t>(r.at(start), r.at(start) + len)});
    } else if (key == "luni" && len >= 4) {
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
      if (len >= 12 && r.fourcc() == "8BIM") {
        layer.blend_key = r.fourcc();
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

void parse_layers(ByteReader &r, std::size_t end, PsdDocument &doc, ThreadPool &pool) {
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
      ref.length = length(r, wide);
      rec.channels.push_back(ref);
    }
    if (r.fourcc() != "8BIM") {
      throw PsdError("PSD layer record has a bad blend signature");
    }
    rec.layer.blend_key = r.fourcc();
    rec.layer.opacity = r.u8();
    rec.layer.clipping = r.u8() != 0;
    rec.layer.visible = (r.u8() & 0x02) == 0;
    r.u8();
    const std::uint32_t extra = r.u32();
    const std::size_t extra_end = r.pos() + extra;
    if (extra_end > end) {
      throw PsdError("PSD layer record runs past the layer section");
    }
    const bool real_channel =
        std::any_of(rec.channels.begin(), rec.channels.end(), [](const ChannelRef &c) { return c.id == -3; });
    parse_extra(r, extra_end, rec.layer, wide, real_channel);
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
  const bool streamed = doc.pixels == PsdPixels::Streamed;
  if (streamed) {
    for (Record &rec : records) {
      for (const ChannelRef &ref : rec.channels) {
        if (ref.id >= -1) {
          plan_channel(r.at(ref.offset), ref.length, rec.layer.rect.w, rec.layer.rect.h, doc.depth, wide);
          rec.layer.channels.push_back({ref.id, ref.offset, ref.length});
        } else if (ref.id == -2 || (ref.id == -3 && rec.layer.has_real_mask)) {
          PsdMask &mask = ref.id == -2 ? rec.layer.mask : rec.layer.real_mask;
          plan_channel(r.at(ref.offset), ref.length, mask.rect.w, mask.rect.h, doc.depth, wide);
          mask.deferred = true;
          mask.offset = ref.offset;
          mask.length = ref.length;
        }
      }
    }
  }
  std::vector<std::vector<std::uint8_t>> planes(jobs.size());
  std::vector<std::vector<std::uint8_t>> lows(jobs.size());
  pool.parallel_for(jobs.size(), [&](std::size_t j) {
    const Record &rec = records[jobs[j].record];
    const ChannelRef &ref = rec.channels[jobs[j].channel];
    if (ref.id < -3 || (ref.id == -3 && !rec.layer.has_real_mask) || streamed) {
      return;
    }
    const IRect area = ref.id == -3 ? rec.layer.real_mask.rect : ref.id == -2 ? rec.layer.mask.rect : rec.layer.rect;
    planes[j] = decode_channel(r.at(ref.offset), ref.length, area.w, area.h, doc.depth, wide,
                               doc.depth == 16 && ref.id >= -1 ? &lows[j] : nullptr);
  });
  const IRect reach{-kMaxOffCanvas, -kMaxOffCanvas, doc.width + 2 * kMaxOffCanvas, doc.height + 2 * kMaxOffCanvas};
  std::size_t j = 0;
  for (Record &rec : records) {
    PsdLayer &layer = rec.layer;
    layer.pixels = intersect(layer.rect, reach);
    const std::size_t pixels = static_cast<std::size_t>(layer.pixels.w) * static_cast<std::size_t>(layer.pixels.h);
    if (!streamed) {
      layer.rgba.assign(pixels * 4, 0);
    }
    if (doc.depth == 16 && !streamed) {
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
      if (id == -3) {
        layer.real_mask.bytes = std::move(plane);
        continue;
      }
      const int lane = layer_lane(id, doc.color_mode);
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
    if (!has_alpha && !streamed) {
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

void parse_resources(ByteReader &r, PsdDocument &doc) {
  const std::uint32_t len = r.u32();
  const std::size_t end = r.pos() + len;
  if (end > r.size()) {
    throw PsdError("PSD image resources are truncated");
  }
  std::vector<std::string> pascal;
  std::vector<std::string> unicode;
  while (r.pos() + 12 <= end) {
    if (r.fourcc() != "8BIM") {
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
        std::vector<std::uint16_t> units(n);
        for (std::uint16_t &u : units) {
          u = r.u16();
        }
        unicode.push_back(utf16_to_utf8(units));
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
    } else if (psd_kept_resource(id)) {
      doc.resources.push_back({id, mac_roman_to_utf8(name), std::vector<std::uint8_t>(r.at(start), r.at(start) + size)});
    }
    r.seek(start + size + (size % 2));
  }
  doc.alpha_names = !unicode.empty() ? unicode : pascal;
  r.seek(end);
}

void parse_merged(ByteReader &r, int channels, PsdDocument &doc, ThreadPool &pool, bool composite = true) {
  const bool wide = doc.version == 2;
  const int compression = r.u16();
  const int w = doc.width;
  const int h = doc.height;
  const std::size_t bpc = doc.depth == 16 ? 2 : 1;
  const std::size_t plane = static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * bpc;
  const int lanes = doc.color_mode == 1 ? 1 : 3;
  const int used = std::min(channels, lanes + (doc.has_layer_section ? 1 : 0));
  if (composite && used < lanes) {
    throw PsdError("PSD composite image has fewer channels than its color mode needs");
  }
  int named = std::min(static_cast<int>(doc.alpha_names.size()), std::max(0, channels - lanes));
  int first = channels - named;
  if (named > 0 && doc.alpha_names.front() == "Transparency") {
    doc.alpha_names.erase(doc.alpha_names.begin());
    --named;
    ++first;
  }
  const int alphas = named;
  const bool defer = doc.pixels == PsdPixels::Streamed;
  const bool streamed = composite && defer;
  std::vector<int> want;
  for (int c = 0; c < (composite && !streamed ? used : 0); ++c) {
    want.push_back(c);
  }
  for (int c = first; c < first + alphas && !defer; ++c) {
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
    if (streamed) {
      const std::size_t counts =
          starts[0] - static_cast<std::size_t>(channels) * static_cast<std::size_t>(h) * (wide ? 4 : 2);
      for (int c = 0; c < used; ++c) {
        const std::size_t k = static_cast<std::size_t>(c);
        if (starts[k] + lengths[k] > r.size()) {
          throw PsdError("PSD image data is truncated");
        }
        if (compression == 1) {
          rle_rows(r.at(counts + k * static_cast<std::size_t>(h) * (wide ? 4 : 2)), wide, h,
                   static_cast<std::size_t>(w) * bpc, lengths[k]);
        }
      }
      PsdComposite &out = doc.composite;
      out.present = true;
      out.compression = compression;
      out.width = w;
      out.depth = doc.depth;
      out.mode = doc.color_mode;
      out.lanes = lanes;
      out.used = used;
      out.low = doc.depth == 16 && used <= lanes;
      out.counts = counts;
      out.starts.assign(starts.begin(), starts.begin() + used);
      out.lengths.assign(lengths.begin(), lengths.begin() + used);
    }
    doc.alpha_sources.clear();
    for (int c = first; c < first + alphas && defer; ++c) {
      const std::size_t k = static_cast<std::size_t>(c);
      if (starts[k] + lengths[k] > r.size()) {
        throw PsdError("PSD image data is truncated");
      }
      std::size_t at = 0;
      if (compression == 1) {
        const std::size_t table = static_cast<std::size_t>(h) * (wide ? 4 : 2);
        at = starts[0] - static_cast<std::size_t>(channels) * table + k * table;
        rle_rows(r.at(at), wide, h, static_cast<std::size_t>(w) * bpc, lengths[k]);
      }
      doc.alpha_sources.push_back({compression, starts[k], lengths[k], at});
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
  for (int c = first; c < first + alphas && !defer; ++c) {
    std::vector<std::uint8_t> &plane = planes[static_cast<std::size_t>(c)];
    doc.alpha_planes.push_back(composite && c < used ? plane : std::move(plane));
  }
  doc.alpha_names.resize(static_cast<std::size_t>(alphas));
  if (!composite || streamed) {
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

void parse_flat(ByteReader &r, int channels, PsdDocument &doc, ThreadPool &pool) {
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
  doc.alpha_sources.clear();
  doc.alpha_names.clear();
  if (doc.pixels == PsdPixels::Streamed) {
    doc.composite.mode = mode;
    if (mode == 2) {
      const int count = doc.palette_count > 0 && doc.palette_count <= 256 ? doc.palette_count : 256;
      doc.palette.resize(static_cast<std::size_t>(count));
    }
    return;
  }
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
  ByteReader r = psd_reader(data, size);
  r.skip(14);
  height = static_cast<int>(r.u32());
  width = static_cast<int>(r.u32());
  return width > 0 && height > 0 && width <= kMaxPsdSide && height <= kMaxPsdSide;
}

namespace {

struct LayerArea {
  int count = 0;
  std::uint64_t grid = 0;
};

LayerArea walk_layer_records(ByteReader &r, bool wide) {
  LayerArea area;
  area.count = std::abs(static_cast<int>(r.i16()));
  for (int i = 0; i < area.count; ++i) {
    const std::int64_t top = r.i32();
    const std::int64_t left = r.i32();
    const std::int64_t bottom = r.i32();
    const std::int64_t right = r.i32();
    const std::int64_t w = std::max<std::int64_t>(0, right - left);
    const std::int64_t h = std::max<std::int64_t>(0, bottom - top);
    area.grid += tile_grid_bytes(w, h);
    r.skip(static_cast<std::uint64_t>(r.u16()) * (wide ? 10 : 6));
    r.skip(12);
    r.skip(r.u32());
  }
  return area;
}

bool find_layer_area(ByteReader &r, bool wide, LayerArea &area) {
  const std::uint64_t lm_len = length(r, wide);
  const std::size_t lm_end = r.pos() + static_cast<std::size_t>(lm_len);
  if (lm_len == 0 || lm_end > r.size()) {
    return lm_len == 0;
  }
  const std::uint64_t li_len = length(r, wide);
  const std::size_t li_end = r.pos() + static_cast<std::size_t>(li_len);
  if (li_len > 0) {
    area = walk_layer_records(r, wide);
    return true;
  }
  r.seek(li_end);
  r.skip(r.u32());
  while (r.pos() + 12 <= lm_end) {
    const std::string sig = r.fourcc();
    if (sig != "8BIM" && sig != "8B64") {
      return true;
    }
    const std::string key = r.fourcc();
    const std::uint64_t len = length(r, wide && wide_block(key));
    const std::size_t start = r.pos();
    if ((key == "Lr16" || key == "Layr") && len > 0) {
      area = walk_layer_records(r, wide);
      return true;
    }
    r.seek(start + len);
    while (r.pos() < lm_end && r.pos() % 4 != 0 && *r.at(r.pos()) == 0) {
      r.skip(1);
    }
  }
  return true;
}

}

bool estimate_psd(const std::uint8_t *data, std::size_t size, ImportEstimate &out) {
  if (!psd_dimensions(data, size, out.width, out.height)) {
    return false;
  }
  const bool wide = load_be16(data + 4) == 2;
  const std::uint64_t depth = std::max<std::uint64_t>(1, load_be16(data + 22) / 8);
  const std::uint64_t canvas = tile_grid_bytes(out.width, out.height) * depth;
  LayerArea area;
  bool walked = false;
  try {
    ByteReader r = psd_reader(data, size);
    r.seek(26);
    r.skip(r.u32());
    r.skip(r.u32());
    walked = find_layer_area(r, wide, area);
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    walked = false;
  }
  out.partial = !walked;
  out.layers = std::max(1, area.count);
  out.bytes = (area.count == 0 ? canvas : 0) + area.grid * depth;
  return true;
}

bool psd_record_block(const std::string &key) {
  return key == "luni" || key == "lsct" || key == "lsdk" || key == "iOpa" || key == "lspf";
}

bool psd_kept_resource(std::uint16_t id) {
  static const std::uint16_t kModelled[] = {1006, 1007, 1024, 1026, 1032, 1033, 1036, 1039, 1045,
                                            1046, 1047, 1053, 1057, 1060, 1069, 1072, 1077, 1088};
  return !(id >= 2000 && id <= 2997) &&
         std::none_of(std::begin(kModelled), std::end(kModelled), [&](std::uint16_t m) { return id == m; });
}

bool psd_kept_global(const std::string &key) {
  static const char *const kDerived[] = {"Lr16", "Lr32", "Layr", "LMsk", "Mt16", "Mt32", "Mtrn", "Alph", "CAI "};
  return std::none_of(std::begin(kDerived), std::end(kDerived), [&](const char *k) { return key == k; });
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

bool read_psd(const std::uint8_t *data, std::size_t size, PsdDocument &out, std::string &error, ThreadPool &pool,
              PsdPixels pixels) {
  out.pixels = pixels;
  out.source = data;
  out.source_size = size;
  try {
    ByteReader r = psd_reader(data, size);
    if (r.fourcc() != "8BPS") {
      throw PsdError("not a PSD file");
    }
    out.version = r.u16();
    if (out.version != 1 && out.version != 2) {
      throw PsdError("PSD version " + std::to_string(out.version) + " is not supported");
    }
    const bool wide = out.version == 2;
    r.skip(6);
    const int channels = r.u16();
    if (channels < 1 || channels > 56) {
      throw PsdError("PSD has " + std::to_string(channels) + " channels (1 to 56 are valid)");
    }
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
    const std::uint64_t lm_len = length(r, wide);
    const std::size_t lm_end = r.pos() + static_cast<std::size_t>(lm_len);
    if (lm_end > size) {
      throw PsdError("PSD file is truncated");
    }
    if (lm_len > 0) {
      const std::uint64_t li_len = length(r, wide);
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
        const std::string sig = r.fourcc();
        if (sig != "8BIM" && sig != "8B64") {
          break;
        }
        const std::string key = r.fourcc();
        const std::uint64_t len = length(r, wide && wide_block(key));
        const std::size_t start = r.pos();
        if (start + len > lm_end) {
          break;
        }
        if ((key == "Lr16" || key == "Layr") && out.layers.empty() && len > 0) {
          out.has_layer_section = true;
          parse_layers(r, start + static_cast<std::size_t>(len), out, pool);
        } else if (psd_kept_global(key)) {
          out.globals.push_back({key, std::vector<std::uint8_t>(r.at(start), r.at(start) + len)});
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
  } catch (const ByteRangeError &e) {
    error = e.what();
  } catch (const std::bad_alloc &) {
    throw;
  } catch (const std::exception &e) {
    error = std::string("PSD read failed: ") + e.what();
  }
  return false;
}

namespace {

bool stream_failed(std::string &error, const std::function<void()> &body) {
  try {
    body();
    return true;
  } catch (const PsdError &e) {
    error = e.what();
  } catch (const ByteRangeError &e) {
    error = e.what();
  }
  return false;
}

}

bool psd_alpha_bytes(const PsdDocument &psd, std::size_t index, std::vector<std::uint8_t> &out, std::string &error) {
  return stream_failed(error, [&] {
    const PsdAlphaSource &a = psd.alpha_sources.at(index);
    const bool wide = psd.version == 2;
    const std::size_t table = a.compression == 1 ? static_cast<std::size_t>(psd.height) * (wide ? 4 : 2) : 0;
    if (a.start > psd.source_size || a.length > psd.source_size - a.start || a.counts > psd.source_size ||
        table > psd.source_size - a.counts) {
      throw PsdError("PSD file is truncated");
    }
    std::vector<std::uint8_t> packed(2 + table);
    packed[1] = static_cast<std::uint8_t>(a.compression);
    std::memcpy(packed.data() + 2, psd.source + a.counts, table);
    packed.insert(packed.end(), psd.source + a.start, psd.source + a.start + a.length);
    out = decode_channel(packed.data(), packed.size(), psd.width, psd.height, psd.depth, wide);
  });
}

bool psd_mask_bytes(const PsdDocument &psd, const PsdMask &mask, std::vector<std::uint8_t> &out, std::string &error) {
  return stream_failed(error, [&] {
    if (mask.offset > psd.source_size || mask.length > psd.source_size - mask.offset) {
      throw PsdError("PSD file is truncated");
    }
    out = decode_channel(psd.source + mask.offset, mask.length, mask.rect.w, mask.rect.h, psd.depth,
                         psd.version == 2);
  });
}

bool psd_layer_rows(const PsdDocument &psd, const PsdLayer &layer, const RowSink &rgba, const RowSink *low,
                    std::string &error, ThreadPool &pool) {
  return stream_failed(error, [&] {
    const bool wide = psd.version == 2;
    std::vector<ChannelPlan> plans;
    std::vector<int> lanes;
    for (const PsdChannelData &ch : layer.channels) {
      if (ch.offset > psd.source_size || ch.length > psd.source_size - ch.offset) {
        throw PsdError("PSD file is truncated");
      }
      plans.push_back(plan_channel(psd.source + ch.offset, ch.length, layer.rect.w, layer.rect.h, psd.depth, wide));
      plans.back().file = &psd;
      lanes.push_back(layer_lane(ch.id, psd.color_mode));
    }
    const IRect px = layer.pixels;
    const int first = px.empty() ? layer.rect.h : px.y - layer.rect.y;
    const int count = px.empty() ? 0 : px.h;
    const bool deep = low && psd.depth == 16;
    const bool gray = psd.color_mode == 1;
    const std::size_t stride = static_cast<std::size_t>(px.w) * 4;
    const std::size_t skip = static_cast<std::size_t>(px.x - layer.rect.x);
    std::array<int, 4> pick{-1, -1, -1, -1};
    for (std::size_t c = 0; c < plans.size(); ++c) {
      if (lanes[c] >= 0) {
        pick[static_cast<std::size_t>(lanes[c])] = static_cast<int>(c);
      }
    }
    if (gray) {
      pick[1] = pick[0];
      pick[2] = pick[0];
    }
    const std::size_t bpc = psd.depth == 16 ? 2 : 1;
    const std::vector<std::uint8_t> zeros(static_cast<std::size_t>(px.w) * bpc, 0);
    const std::vector<std::uint8_t> opaque(zeros.size(), 255);
    std::vector<std::uint8_t> out;
    std::vector<std::uint8_t> out_low;
    stream_rows(
        plans, first, count, px.y, layer.rect.h,
        [&](int y, int n, const Strips &strips) {
          out.resize(stride * static_cast<std::size_t>(n));
          if (deep) {
            out_low.resize(out.size());
          }
          pool.parallel_for(static_cast<std::size_t>(n), [&](std::size_t i) {
            std::array<const std::uint8_t *, 4> src{};
            for (std::size_t k = 0; k < 4; ++k) {
              const int c = pick[k];
              src[k] = c >= 0 ? strips[static_cast<std::size_t>(c)].data() + i * plans[static_cast<std::size_t>(c)].row +
                                    skip * bpc
                              : (k == 3 ? opaque.data() : zeros.data());
            }
            if (bpc == 1) {
              interleave_lanes<1>(out.data() + i * stride, src, 0, px.w);
              return;
            }
            interleave_lanes<2>(out.data() + i * stride, src, 0, px.w);
            if (deep) {
              interleave_lanes<2>(out_low.data() + i * stride, src, 1, px.w);
            }
          });
          rgba(y, n, out.data(), stride);
          if (deep) {
            (*low)(y, n, out_low.data(), stride);
          }
        },
        pool);
  });
}

bool psd_composite_rows(const PsdDocument &psd, const RowSink &rgba, const RowSink *low, std::string &error,
                        ThreadPool &pool) {
  const PsdComposite &cp = psd.composite;
  if (!cp.present) {
    return true;
  }
  return stream_failed(error, [&] {
    const bool wide = psd.version == 2;
    const int h = psd.height;
    const int w = psd.width;
    const std::size_t width = wide ? 4 : 2;
    std::vector<ChannelPlan> plans(static_cast<std::size_t>(cp.used));
    for (std::size_t c = 0; c < plans.size(); ++c) {
      ChannelPlan &p = plans[c];
      p.compression = cp.compression;
      p.h = h;
      p.bpc = cp.depth == 16 ? 2 : 1;
      p.row = static_cast<std::size_t>(cp.width) * p.bpc;
      p.data = psd.source + cp.starts[c];
      p.avail = cp.lengths[c];
      p.file = &psd;
      if (cp.compression == 1) {
        p.rows = rle_rows(psd.source + cp.counts + c * static_cast<std::size_t>(h) * width, wide, h, p.row, p.avail);
      }
    }
    const bool deep = low && cp.low;
    const int lanes = cp.lanes;
    const bool alpha = cp.used > lanes;
    const std::size_t stride = static_cast<std::size_t>(w) * 4;
    const int count = cp.mode == 2 ? std::max(1, static_cast<int>(psd.palette.size())) : 0;
    std::vector<std::uint8_t> out;
    std::vector<std::uint8_t> out_low;
    stream_rows(
        plans, 0, h, 0, h,
        [&](int y, int n, const Strips &strips) {
          out.assign(stride * static_cast<std::size_t>(n), 255);
          if (deep) {
            out_low.assign(out.size(), 255);
          }
          pool.parallel_for(static_cast<std::size_t>(n), [&](std::size_t i) {
            std::uint8_t *o = out.data() + i * stride;
            const std::size_t bpc = plans[0].bpc;
            const std::uint8_t *plane[3];
            for (int c = 0; c < 3; ++c) {
              plane[c] = strips[lanes == 1 ? 0 : static_cast<std::size_t>(c)].data() + i * plans[0].row;
            }
            if (cp.mode == 0) {
              for (int x = 0; x < w; ++x) {
                const bool black = (plane[0][x / 8] >> (7 - x % 8)) & 1;
                const std::uint8_t v = black ? 0 : 255;
                o[x * 4] = v;
                o[x * 4 + 1] = v;
                o[x * 4 + 2] = v;
              }
              return;
            }
            if (cp.mode == 2) {
              for (int x = 0; x < w; ++x) {
                const int index = std::min(static_cast<int>(plane[0][x]), count - 1);
                const std::array<std::uint8_t, 3> &c = psd.palette[static_cast<std::size_t>(index)];
                o[x * 4] = c[0];
                o[x * 4 + 1] = c[1];
                o[x * 4 + 2] = c[2];
                o[x * 4 + 3] = index == psd.transparent_index ? 0 : 255;
              }
              return;
            }
            const std::uint8_t *a =
                alpha ? strips[static_cast<std::size_t>(lanes)].data() + i * plans[static_cast<std::size_t>(lanes)].row
                      : nullptr;
            for (int x = 0; x < w; ++x) {
              const std::size_t at = static_cast<std::size_t>(x) * bpc;
              for (int c = 0; c < 3; ++c) {
                o[x * 4 + c] = plane[c][at];
              }
              if (alpha) {
                const unsigned av = bpc == 1 ? a[at] : rounded16(a + at);
                o[x * 4 + 3] = static_cast<std::uint8_t>(av);
                for (int c = 0; c < 3; ++c) {
                  std::uint8_t &v = o[x * 4 + c];
                  const int unmatted =
                      av == 0 ? 0
                              : ((static_cast<int>(v) - static_cast<int>(255 - av)) * 255 + static_cast<int>(av / 2)) /
                                    static_cast<int>(av);
                  v = static_cast<std::uint8_t>(std::clamp(unmatted, 0, 255));
                }
              }
              if (deep) {
                for (int c = 0; c < 3; ++c) {
                  out_low[i * stride + static_cast<std::size_t>(x) * 4 + static_cast<std::size_t>(c)] =
                      plane[c][at + 1];
                }
              }
            }
          });
          rgba(y, n, out.data(), stride);
          if (deep) {
            (*low)(y, n, out_low.data(), stride);
          }
        },
        pool);
  });
}

}
