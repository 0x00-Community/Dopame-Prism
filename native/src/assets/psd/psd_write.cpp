#include "editor/assets/psd/psd_codec.hpp"

#include "editor/assets/codecs/zlib_stream.hpp"
#include "editor/base/endian.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/status.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include "psd_internal.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace editor {

using namespace psd_internal;

namespace {

constexpr int kBandRows = 64;

using Writer = ByteWriter<const PsdSink>;

struct Plane {
  int id = 0;
  IRect rect;
  int lane = 0;
  bool mask = false;
  std::vector<std::uint32_t> rows;
  std::uint64_t length = 2;
};

struct Layout {
  bool psb = false;

  std::uint64_t count_bytes() const { return psb ? 4 : 2; }
  std::uint64_t channel_entry() const { return psb ? 10 : 6; }
};

template <class W> void put_count(W &out, const Layout &layout, std::uint32_t n) {
  if (layout.psb) {
    out.u32(n);
  } else {
    out.u16(static_cast<std::uint16_t>(n));
  }
}

template <class W> void put_length(W &out, bool wide, std::uint64_t n) {
  if (wide) {
    out.u64(n);
  } else {
    out.u32(static_cast<std::uint32_t>(n));
  }
}

using PlaneRows = std::function<void(int y, int rows, std::uint8_t *dst, std::size_t stride)>;

void build_line(const std::uint8_t *src, int width, int lanes, int lane, int depth, std::vector<std::uint8_t> &line) {
  const std::size_t w = static_cast<std::size_t>(width);
  const std::size_t n = static_cast<std::size_t>(lanes);
  const std::size_t at = static_cast<std::size_t>(lane);
  if (depth != 16) {
    line.resize(w);
    for (std::size_t x = 0; x < w; ++x) {
      line[x] = src[x * n + at];
    }
    return;
  }
  line.resize(w * 2);
  for (std::size_t x = 0; x < w; ++x) {
    line[x * 2] = src[x * n + at];
    line[x * 2 + 1] = lanes == 8 ? src[x * n + 4 + at] : src[x * n + at];
  }
}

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

void measure(const std::vector<Plane *> &planes, int lanes, const PlaneRows &read, ThreadPool &pool, int depth,
             const Layout &layout) {
  const IRect rect = planes.front()->rect;
  for (Plane *plane : planes) {
    plane->rows.assign(static_cast<std::size_t>(rect.h), 0);
  }
  scan_rows(rect, lanes, read, pool, [&](int y, int rows, const std::uint8_t *band, std::size_t stride) {
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      std::vector<std::uint8_t> line;
      ByteBuffer packed;
      const std::uint8_t *src = band + r * stride;
      for (Plane *plane : planes) {
        build_line(src, rect.w, lanes, plane->lane, depth, line);
        packed.clear();
        packbits_encode(line.data(), line.size(), packed);
        plane->rows[static_cast<std::size_t>(y) + r] = static_cast<std::uint32_t>(packed.size());
      }
    });
  });
  for (Plane *plane : planes) {
    std::uint64_t total = rect.empty() ? 2 : 2 + static_cast<std::uint64_t>(rect.h) * layout.count_bytes();
    for (std::uint32_t n : plane->rows) {
      total += n;
    }
    plane->length = total;
  }
}

void emit(const Plane &plane, int lanes, const PlaneRows &read, Writer &out, ThreadPool &pool, int depth,
          const Layout &layout) {
  if (plane.rect.empty()) {
    out.u16(0);
    return;
  }
  out.u16(1);
  for (std::uint32_t n : plane.rows) {
    put_count(out, layout, n);
  }
  scan_rows(plane.rect, lanes, read, pool, [&](int y, int rows, const std::uint8_t *band, std::size_t stride) {
    std::vector<ByteBuffer> packed(static_cast<std::size_t>(rows));
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      std::vector<std::uint8_t> line;
      build_line(band + r * stride, plane.rect.w, lanes, plane.lane, depth, line);
      packbits_encode(line.data(), line.size(), packed[r]);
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

std::uint64_t resources_length(const std::vector<PsdResource> &blocks) {
  std::uint64_t len = 0;
  for (const PsdResource &b : blocks) {
    const std::size_t name = utf8_to_mac_roman(b.name).substr(0, 255).size();
    len += 4 + 2 + name + 1 + ((name + 1) % 2) + 4 + b.data.size() + (b.data.size() % 2);
  }
  return len;
}

void write_resources(Writer &out, const std::vector<PsdResource> &blocks) {
  for (const PsdResource &b : blocks) {
    const std::string name = utf8_to_mac_roman(b.name).substr(0, 255);
    out.fourcc("8BIM");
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
}

std::uint8_t palette_index(const std::vector<std::array<std::uint8_t, 3>> &palette, const std::uint8_t *p) {
  int best = 0;
  int dist = 1 << 30;
  for (std::size_t i = 0; i < palette.size(); ++i) {
    const int dr = p[0] - palette[i][0];
    const int dg = p[1] - palette[i][1];
    const int db = p[2] - palette[i][2];
    const int d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
    if (d < dist) {
      dist = d;
      best = static_cast<int>(i);
      if (d == 0) {
        break;
      }
    }
  }
  return static_cast<std::uint8_t>(best);
}

void check_psd_size(int width, int height, PsdVersion version) {
  const int limit = version == PsdVersion::Psb ? kPsbMaxSide : kPsdMaxSide;
  if (width > limit || height > limit) {
    fail(StatusCode::Unsupported, version == PsdVersion::Psb
                                      ? "PSB documents are limited to 300,000 pixels a side"
                                      : "PSD documents are limited to 30,000 pixels a side; save as PSB (Large Document Format)");
  }
}

}

bool psd_mask_params_set(const PsdMaskParams &p) {
  return p.user_density != 255 || p.user_feather > 0.0 || p.vector_density != 255 || p.vector_feather > 0.0;
}

std::vector<std::uint8_t> psd_mask_record(const IRect &rect, std::uint8_t default_color, bool disabled, bool from_render,
                                          const PsdMaskParams &params, bool real) {
  std::vector<std::uint8_t> out;
  ByteWriter<std::vector<std::uint8_t>> w(out);
  const bool with_params = psd_mask_params_set(params);
  auto put_rect = [&] {
    w.i32(rect.y);
    w.i32(rect.x);
    w.i32(rect.bottom());
    w.i32(rect.right());
  };
  put_rect();
  w.u8(default_color);
  w.u8(static_cast<std::uint8_t>((disabled ? 0x02 : 0x00) | (from_render ? 0x08 : 0x00) | (with_params ? 0x10 : 0x00)));
  if (real) {
    w.u8(disabled ? 0x02 : 0x00);
    w.u8(default_color);
    put_rect();
  }
  if (with_params) {
    const bool user_density = params.user_density != 255;
    const bool user_feather = params.user_feather > 0.0;
    const bool vector_density = params.vector_density != 255;
    const bool vector_feather = params.vector_feather > 0.0;
    w.u8(static_cast<std::uint8_t>((user_density ? 1 : 0) | (user_feather ? 2 : 0) | (vector_density ? 4 : 0) |
                                   (vector_feather ? 8 : 0)));
    if (user_density) {
      w.u8(params.user_density);
    }
    if (user_feather) {
      w.f64(params.user_feather);
    }
    if (vector_density) {
      w.u8(params.vector_density);
    }
    if (vector_feather) {
      w.f64(params.vector_feather);
    }
  }
  w.zeros((4 - out.size() % 4) % 4);
  return out;
}

void write_psd_flat(int width, int height, int mode, const std::vector<std::array<std::uint8_t, 3>> &palette,
                    const PsdRows &rgba, const PsdSink &sink, ThreadPool &pool,
                    const std::vector<PsdResource> &resources, PsdVersion version) {
  if (mode != 0 && mode != 2) {
    fail(StatusCode::InternalError, "flat PSD export is for Bitmap and Indexed Color only");
  }
  if (mode == 2 && (palette.empty() || palette.size() > 256)) {
    fail(StatusCode::InternalError, "an Indexed Color PSD needs 1 to 256 colors");
  }
  std::vector<PsdResource> blocks = resources;
  if (mode == 2) {
    const std::uint16_t n = static_cast<std::uint16_t>(palette.size());
    PsdResource count{1046, "", {}};
    ByteWriter<std::vector<std::uint8_t>>(count.data).u16(n);
    blocks.push_back(std::move(count));
  }
  check_psd_size(width, height, version);
  Writer out(sink);
  out.fourcc("8BPS");
  out.u16(static_cast<std::uint16_t>(version));
  const std::uint8_t reserved[6] = {0, 0, 0, 0, 0, 0};
  out.bytes(reserved, 6);
  out.u16(1);
  out.u32(static_cast<std::uint32_t>(height));
  out.u32(static_cast<std::uint32_t>(width));
  out.u16(mode == 0 ? 1 : 8);
  out.u16(static_cast<std::uint16_t>(mode));
  if (mode == 2) {
    out.u32(768);
    std::uint8_t table[768] = {};
    for (std::size_t i = 0; i < palette.size(); ++i) {
      table[i] = palette[i][0];
      table[256 + i] = palette[i][1];
      table[512 + i] = palette[i][2];
    }
    out.bytes(table, sizeof table);
  } else {
    out.u32(0);
  }
  out.u32(static_cast<std::uint32_t>(resources_length(blocks)));
  write_resources(out, blocks);
  put_length(out, version == PsdVersion::Psb, 0);
  out.u16(0);
  const std::size_t row_bytes = mode == 0 ? static_cast<std::size_t>((width + 7) / 8) : static_cast<std::size_t>(width);
  scan_rows(IRect{0, 0, width, height}, 4, rgba, pool, [&](int, int rows, const std::uint8_t *band, std::size_t stride) {
    std::vector<std::uint8_t> packed(row_bytes * static_cast<std::size_t>(rows), 0);
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      const std::uint8_t *src = band + r * stride;
      std::uint8_t *dst = packed.data() + r * row_bytes;
      std::uint32_t last_key = 0xFFFFFFFFu;
      std::uint8_t last_index = 0;
      for (int x = 0; x < width; ++x) {
        const std::uint8_t *p = src + static_cast<std::size_t>(x) * 4;
        if (mode == 0) {
          const unsigned gray = p[3] == 0 ? 255u : (30u * p[0] + 59u * p[1] + 11u * p[2] + 50u) / 100u;
          if (gray < 128u) {
            dst[x / 8] = static_cast<std::uint8_t>(dst[x / 8] | (0x80u >> (x % 8)));
          }
          continue;
        }
        const std::uint32_t key = (static_cast<std::uint32_t>(p[0]) << 16) | (static_cast<std::uint32_t>(p[1]) << 8) | p[2];
        if (key != last_key) {
          last_key = key;
          last_index = palette_index(palette, p);
        }
        dst[x] = last_index;
      }
    });
    out.bytes(packed.data(), packed.size());
  });
}

namespace {

struct Prepared {
  const PsdOutLayer *layer;
  std::vector<Plane> planes;
  ByteBuffer extra;
};

std::vector<std::uint8_t> layer_mask_record(const PsdOutLayer &layer, bool record, bool &real) {
  std::vector<std::uint8_t> mask_record;
  if (layer.has_mask) {
    mask_record = psd_mask_record(layer.mask_rect, layer.mask_default, layer.mask_disabled, false, layer.mask_params,
                                  false);
    if (mask_record.size() >= 36) {
      real = true;
      mask_record = psd_mask_record(layer.mask_rect, layer.mask_default, layer.mask_disabled, false,
                                    layer.mask_params, true);
    }
  } else if (record) {
    mask_record = psd_mask_record(IRect{}, 255, false, true, layer.mask_params, false);
  }
  return mask_record;
}

// A Background layer has no transparency channel, so its colour planes start after the -1 entry.
int first_colour_plane(const PsdOutLayer &layer) { return layer.background ? 1 : 0; }

void add_layer_planes(Prepared &p, const PsdOutLayer &layer, int colour_planes, bool record, bool real) {
  const int ids[4] = {-1, 0, 1, 2};
  const int lanes[4] = {3, 0, 1, 2};
  for (int i = first_colour_plane(layer); i < colour_planes; ++i) {
    Plane plane;
    plane.id = ids[i];
    plane.rect = layer.rect;
    plane.lane = lanes[i];
    p.planes.push_back(std::move(plane));
  }
  if (record) {
    Plane plane;
    plane.id = -2;
    plane.rect = layer.has_mask ? layer.mask_rect : IRect{};
    plane.mask = true;
    p.planes.push_back(std::move(plane));
  }
  if (real) {
    Plane plane;
    plane.id = -3;
    plane.rect = layer.mask_rect;
    plane.mask = true;
    p.planes.push_back(std::move(plane));
  }
}

void measure_layer_planes(Prepared &p, const PsdOutLayer &layer, int colour_planes, int layer_lanes, bool record,
                          ThreadPool &pool, int depth, const Layout &layout) {
  std::vector<Plane *> colour;
  const int count = colour_planes - first_colour_plane(layer);
  for (int i = 0; i < count; ++i) {
    colour.push_back(&p.planes[static_cast<std::size_t>(i)]);
  }
  measure(colour, layer_lanes, layer.rgba, pool, depth, layout);
  if (record) {
    std::vector<Plane *> masks;
    for (std::size_t i = static_cast<std::size_t>(count); i < p.planes.size(); ++i) {
      masks.push_back(&p.planes[i]);
    }
    measure(masks, 1, layer.mask, pool, depth, layout);
  }
}

void write_layer_extra(ByteBuffer &x, const PsdOutLayer &layer, const std::vector<std::uint8_t> &mask_record,
                       const Layout &layout) {
  ByteWriter<ByteBuffer> w(x);
  w.u32(static_cast<std::uint32_t>(mask_record.size()));
  w.bytes(mask_record.data(), mask_record.size());
  w.u32(static_cast<std::uint32_t>(layer.blend_ranges.size()));
  w.bytes(layer.blend_ranges.data(), layer.blend_ranges.size());
  const std::string pascal = utf8_to_mac_roman(layer.name).substr(0, 255);
  w.u8(static_cast<std::uint8_t>(pascal.size()));
  w.raw(pascal);
  w.zeros((4 - (1 + pascal.size()) % 4) % 4);
  const std::vector<std::uint16_t> units = utf8_to_utf16(layer.name);
  w.fourcc("8BIM");
  w.fourcc("luni");
  const std::uint32_t luni = 4 + static_cast<std::uint32_t>(units.size()) * 2;
  const std::uint32_t padded = (luni + 3) & ~3u;
  w.u32(padded);
  w.u32(static_cast<std::uint32_t>(units.size()));
  for (std::uint16_t u : units) {
    w.u16(u);
  }
  w.zeros(padded - luni);
  if (layer.fill != 255) {
    w.fourcc("8BIM");
    w.fourcc("iOpa");
    w.u32(4);
    w.u8(layer.fill);
    w.zeros(3);
  }
  if (layer.protect != 0) {
    w.fourcc("8BIM");
    w.fourcc("lspf");
    w.u32(4);
    w.u32(layer.protect);
  }
  for (const PsdBlock &b : layer.blocks) {
    w.fourcc("8BIM");
    w.raw(b.key);
    const std::uint64_t block_padded = (static_cast<std::uint64_t>(b.data.size()) + 3) & ~std::uint64_t{3};
    put_length(w, layout.psb && psb_wide_block(b.key), block_padded);
    w.bytes(b.data.data(), b.data.size());
    w.zeros(block_padded - b.data.size());
  }
  for (const PsdBlock &b : layer.kept) {
    w.fourcc("8BIM");
    w.raw(b.key);
    put_length(w, layout.psb && psb_wide_block(b.key), b.data.size());
    w.bytes(b.data.data(), b.data.size());
    w.zeros(b.data.size() % 2);
  }
  if (layer.section != PsdSection::None) {
    w.fourcc("8BIM");
    w.fourcc("lsct");
    w.u32(12);
    w.u32(layer.section == PsdSection::GroupEnd ? 3u : layer.section == PsdSection::GroupClosed ? 2u : 1u);
    w.fourcc("8BIM");
    w.fourcc(layer.blend_key.size() == 4 ? layer.blend_key.c_str() : "pass");
  }
}

Prepared prepare_layer(const PsdOutLayer &layer, int colour_planes, int layer_lanes, ThreadPool &pool, int depth,
                       const Layout &layout) {
  Prepared p{&layer, {}, {}};
  const bool record = layer.has_mask || psd_mask_params_set(layer.mask_params);
  bool real = false;
  const std::vector<std::uint8_t> mask_record = layer_mask_record(layer, record, real);
  add_layer_planes(p, layer, colour_planes, record, real);
  measure_layer_planes(p, layer, colour_planes, layer_lanes, record, pool, depth, layout);
  write_layer_extra(p.extra, layer, mask_record, layout);
  return p;
}

std::vector<Prepared> prepare_layers(const std::vector<PsdOutLayer> &layers, int colour_planes, int layer_lanes,
                                     ThreadPool &pool, int depth, const Layout &layout, std::uint64_t &info) {
  std::vector<Prepared> prepared;
  for (const PsdOutLayer &layer : layers) {
    Prepared p = prepare_layer(layer, colour_planes, layer_lanes, pool, depth, layout);
    info += 16 + 2 + static_cast<std::uint64_t>(p.planes.size()) * layout.channel_entry() + 12 + 4 + p.extra.size();
    for (const Plane &plane : p.planes) {
      info += plane.length;
    }
    prepared.push_back(std::move(p));
  }
  return prepared;
}

std::uint64_t global_length(const std::vector<PsdBlock> &globals, const Layout &layout) {
  std::uint64_t global_len = 0;
  for (const PsdBlock &b : globals) {
    global_len += (layout.psb && psb_wide_block(b.key) ? 16 : 12) + ((b.data.size() + 3) & ~std::uint64_t{3});
  }
  return global_len;
}

PsdRows matted_rows(const PsdRows &merged, int width, int merged_lanes) {
  return [&merged, width, merged_lanes](int y, int rows, std::uint8_t *dst, std::size_t stride) {
    merged(y, rows, dst, stride);
    for (int r = 0; r < rows; ++r) {
      std::uint8_t *p = dst + static_cast<std::size_t>(r) * stride;
      for (int x = 0; x < width; ++x, p += merged_lanes) {
        if (merged_lanes == 8) {
          const unsigned a = (static_cast<unsigned>(p[3]) << 8) | p[7];
          for (int c = 0; c < 3; ++c) {
            const unsigned v = (static_cast<unsigned>(p[c]) << 8) | p[4 + c];
            const unsigned m = static_cast<unsigned>(
                (static_cast<std::uint64_t>(v) * a + 65535ull * (65535u - a) + 32767u) / 65535u);
            p[c] = static_cast<std::uint8_t>(m >> 8);
            p[4 + c] = static_cast<std::uint8_t>(m & 255u);
          }
          continue;
        }
        const unsigned a = p[3];
        for (int c = 0; c < 3; ++c) {
          p[c] = static_cast<std::uint8_t>((p[c] * a + 255u * (255u - a) + 127u) / 255u);
        }
      }
    }
  };
}

std::vector<Plane> merged_planes_of(const IRect &canvas, int colour_planes, bool gray, int merged_lanes,
                                    const PsdRows &matted, ThreadPool &pool, int depth, const Layout &layout) {
  const int merged_lane_ids[4] = {0, 1, 2, 3};
  const int gray_lane_ids[2] = {0, 3};
  std::vector<Plane> merged_planes(static_cast<std::size_t>(colour_planes));
  std::vector<Plane *> merged_ptrs;
  for (int c = 0; c < colour_planes; ++c) {
    merged_planes[static_cast<std::size_t>(c)].rect = canvas;
    merged_planes[static_cast<std::size_t>(c)].lane = gray ? gray_lane_ids[c] : merged_lane_ids[c];
    merged_ptrs.push_back(&merged_planes[static_cast<std::size_t>(c)]);
  }
  measure(merged_ptrs, merged_lanes, matted, pool, depth, layout);
  return merged_planes;
}

std::vector<Plane> alpha_planes_of(const std::vector<PsdOutChannel> &channels, const IRect &canvas, ThreadPool &pool,
                                   int depth, const Layout &layout) {
  std::vector<Plane> alpha_planes(channels.size());
  for (std::size_t i = 0; i < channels.size(); ++i) {
    alpha_planes[i].rect = canvas;
    measure({&alpha_planes[i]}, 1, channels[i].rows, pool, depth, layout);
  }
  return alpha_planes;
}

std::vector<PsdResource> channel_resources(const std::vector<PsdResource> &resources,
                                           const std::vector<PsdOutChannel> &channels) {
  std::vector<PsdResource> blocks = resources;
  if (!channels.empty()) {
    PsdResource pascal{1006, "", {}};
    PsdResource unicode{1045, "", {}};
    std::vector<std::string> names{"Transparency"};
    for (const PsdOutChannel &ch : channels) {
      names.push_back(ch.name);
    }
    ByteWriter<std::vector<std::uint8_t>> pw(pascal.data);
    ByteWriter<std::vector<std::uint8_t>> uw(unicode.data);
    for (const std::string &n : names) {
      const std::string roman = utf8_to_mac_roman(n).substr(0, 255);
      pw.u8(static_cast<std::uint8_t>(roman.size()));
      pw.raw(roman);
      const std::vector<std::uint16_t> units = utf8_to_utf16(n);
      uw.u32(static_cast<std::uint32_t>(units.size() + 1));
      for (std::uint16_t u : units) {
        uw.u16(u);
      }
      uw.u16(0);
    }
    PsdResource ids{1053, "", {}};
    ByteWriter<std::vector<std::uint8_t>> iw(ids.data);
    for (std::uint32_t i = 0; i < names.size(); ++i) {
      iw.u32(i);
    }
    blocks.push_back(std::move(pascal));
    blocks.push_back(std::move(unicode));
    blocks.push_back(std::move(ids));
  }
  return blocks;
}

void write_header(Writer &out, int width, int height, int colour_planes, const std::vector<PsdOutChannel> &channels,
                  int depth, bool gray, const Layout &layout) {
  out.fourcc("8BPS");
  out.u16(layout.psb ? 2 : 1);
  const std::uint8_t reserved[6] = {0, 0, 0, 0, 0, 0};
  out.bytes(reserved, 6);
  out.u16(static_cast<std::uint16_t>(colour_planes + static_cast<int>(channels.size())));
  out.u32(static_cast<std::uint32_t>(height));
  out.u32(static_cast<std::uint32_t>(width));
  out.u16(static_cast<std::uint16_t>(depth));
  out.u16(gray ? 1 : 3);
  out.u32(0);
}

void write_layer_records(Writer &out, const std::vector<Prepared> &prepared, const Layout &layout) {
  for (const Prepared &p : prepared) {
    const PsdOutLayer &layer = *p.layer;
    out.u32(static_cast<std::uint32_t>(layer.rect.y));
    out.u32(static_cast<std::uint32_t>(layer.rect.x));
    out.u32(static_cast<std::uint32_t>(layer.rect.bottom()));
    out.u32(static_cast<std::uint32_t>(layer.rect.right()));
    out.u16(static_cast<std::uint16_t>(p.planes.size()));
    for (const Plane &plane : p.planes) {
      out.u16(static_cast<std::uint16_t>(plane.id));
      put_length(out, layout.psb, plane.length);
    }
    out.fourcc("8BIM");
    out.fourcc(pad_key(layer.blend_key));
    out.u8(layer.opacity);
    out.u8(layer.clipping ? 1 : 0);
    out.u8(static_cast<std::uint8_t>(0x08 | (layer.visible ? 0 : 0x02) | (layer.irrelevant ? 0x10 : 0)));
    out.u8(0);
    out.u32(static_cast<std::uint32_t>(p.extra.size()));
    out.bytes(p.extra.data(), p.extra.size());
  }
}

void write_layer_channels(Writer &out, const std::vector<Prepared> &prepared, int layer_lanes, ThreadPool &pool,
                          int depth, const Layout &layout) {
  std::uint64_t written = 2;
  for (const Prepared &p : prepared) {
    written += 16 + 2 + static_cast<std::uint64_t>(p.planes.size()) * layout.channel_entry() + 12 + 4 + p.extra.size();
    for (const Plane &plane : p.planes) {
      emit(plane, plane.mask ? 1 : layer_lanes, plane.mask ? p.layer->mask : p.layer->rgba, out, pool, depth, layout);
      written += plane.length;
    }
  }
  if (written % 2 != 0) {
    out.u8(0);
  }
}

void write_globals(Writer &out, const std::vector<PsdBlock> &globals, const Layout &layout) {
  for (const PsdBlock &b : globals) {
    out.fourcc("8BIM");
    out.fourcc(b.key.c_str());
    put_length(out, layout.psb && psb_wide_block(b.key), b.data.size());
    out.bytes(b.data.data(), b.data.size());
    for (std::size_t i = b.data.size(); i % 4 != 0; ++i) {
      out.u8(0);
    }
  }
}

void write_row_counts(Writer &out, const std::vector<Plane> &merged_planes, const std::vector<Plane> &alpha_planes,
                      const Layout &layout) {
  out.u16(1);
  for (const Plane &plane : merged_planes) {
    for (std::uint32_t n : plane.rows) {
      put_count(out, layout, n);
    }
  }
  for (const Plane &plane : alpha_planes) {
    for (std::uint32_t n : plane.rows) {
      put_count(out, layout, n);
    }
  }
}

void write_merged_pixels(Writer &out, const std::vector<Plane> &merged_planes, const PsdRows &matted, int width,
                         int merged_lanes, ThreadPool &pool, int depth) {
  for (const Plane &plane : merged_planes) {
    scan_rows(plane.rect, merged_lanes, matted, pool, [&](int y, int rows, const std::uint8_t *band, std::size_t stride) {
      std::vector<ByteBuffer> packed(static_cast<std::size_t>(rows));
      pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        std::vector<std::uint8_t> line;
        build_line(band + r * stride, width, merged_lanes, plane.lane, depth, line);
        packbits_encode(line.data(), line.size(), packed[r]);
      });
      for (int r = 0; r < rows; ++r) {
        out.bytes(packed[static_cast<std::size_t>(r)].data(), packed[static_cast<std::size_t>(r)].size());
      }
      (void)y;
    });
  }
}

void write_alpha_pixels(Writer &out, const std::vector<PsdOutChannel> &channels, const IRect &canvas, int width,
                        ThreadPool &pool, int depth) {
  for (std::size_t i = 0; i < channels.size(); ++i) {
    scan_rows(canvas, 1, channels[i].rows, pool, [&](int, int rows, const std::uint8_t *band, std::size_t stride) {
      std::vector<ByteBuffer> packed(static_cast<std::size_t>(rows));
      pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        std::vector<std::uint8_t> line;
        build_line(band + r * stride, width, 1, 0, depth, line);
        packbits_encode(line.data(), line.size(), packed[r]);
      });
      for (int r = 0; r < rows; ++r) {
        out.bytes(packed[static_cast<std::size_t>(r)].data(), packed[static_cast<std::size_t>(r)].size());
      }
    });
  }
}

}

void write_psd(int width, int height, const std::vector<PsdOutLayer> &layers, const PsdRows &merged,
               const PsdSink &sink, ThreadPool &pool, const std::vector<PsdOutChannel> &channels,
               const std::vector<PsdResource> &resources, int depth, bool gray,
               const std::vector<PsdBlock> &globals, PsdVersion version) {
  check_psd_size(width, height, version);
  const Layout layout{version == PsdVersion::Psb};
  const std::uint64_t length_bytes = layout.psb ? 8 : 4;
  const int layer_lanes = depth == 16 ? 8 : 4;
  const int colour_planes = gray ? 2 : 4;
  std::uint64_t info = 2;
  const std::vector<Prepared> prepared = prepare_layers(layers, colour_planes, layer_lanes, pool, depth, layout, info);
  if (info % 2 != 0) {
    ++info;
  }
  const std::uint64_t global_len = global_length(globals, layout);
  const IRect canvas{0, 0, width, height};
  const int merged_lanes = layer_lanes;
  const PsdRows matted = matted_rows(merged, width, merged_lanes);
  const std::vector<Plane> merged_planes =
      merged_planes_of(canvas, colour_planes, gray, merged_lanes, matted, pool, depth, layout);
  const std::vector<Plane> alpha_planes = alpha_planes_of(channels, canvas, pool, depth, layout);
  const std::vector<PsdResource> blocks = channel_resources(resources, channels);
  const std::uint64_t resource_len = resources_length(blocks);
  const std::uint64_t info_pad = (26 + 4 + 4 + resource_len + length_bytes * 2 + info + 4) % 4;
  if (!layout.psb && info + info_pad + 4 + 4 + global_len > 0xffffffffull) {
    fail(StatusCode::Unsupported, "PSD layer data exceeds 4 GiB; save as PSB (Large Document Format)");
  }
  Writer out(sink);
  write_header(out, width, height, colour_planes, channels, depth, gray, layout);
  out.u32(static_cast<std::uint32_t>(resource_len));
  write_resources(out, blocks);
  put_length(out, layout.psb, length_bytes + info + info_pad + 4 + global_len);
  put_length(out, layout.psb, info + info_pad);
  out.u16(static_cast<std::uint16_t>(-static_cast<int>(layers.size())));
  write_layer_records(out, prepared, layout);
  write_layer_channels(out, prepared, layer_lanes, pool, depth, layout);
  for (std::uint64_t i = 0; i < info_pad; ++i) {
    out.u8(0);
  }
  out.u32(0);
  write_globals(out, globals, layout);
  write_row_counts(out, merged_planes, alpha_planes, layout);
  write_merged_pixels(out, merged_planes, matted, width, merged_lanes, pool, depth);
  write_alpha_pixels(out, channels, canvas, width, pool, depth);
}

}
