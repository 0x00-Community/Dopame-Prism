#include "editor/psd_codec.hpp"

#include "editor/endian.hpp"
#include "editor/memory.hpp"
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

constexpr int kBandRows = 64;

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
    std::uint8_t b[2];
    store_be16(b, v);
    bytes(b, 2);
  }
  void u32(std::uint32_t v) {
    std::uint8_t b[4];
    store_be32(b, v);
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

void measure(const std::vector<Plane *> &planes, int lanes, const PlaneRows &read, ThreadPool &pool, int depth) {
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

void emit(const Plane &plane, int lanes, const PlaneRows &read, Writer &out, ThreadPool &pool, int depth) {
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
      std::vector<std::uint8_t> line;
      build_line(band + r * stride, plane.rect.w, lanes, plane.lane, depth, line);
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

}

void write_psd_flat(int width, int height, int mode, const std::vector<std::array<std::uint8_t, 3>> &palette,
                    const PsdRows &rgba, const PsdSink &sink, ThreadPool &pool,
                    const std::vector<PsdResource> &resources) {
  if (mode != 0 && mode != 2) {
    fail(StatusCode::InternalError, "flat PSD export is for Bitmap and Indexed Color only");
  }
  if (mode == 2 && (palette.empty() || palette.size() > 256)) {
    fail(StatusCode::InternalError, "an Indexed Color PSD needs 1 to 256 colors");
  }
  std::vector<PsdResource> blocks = resources;
  if (mode == 2) {
    const std::uint16_t n = static_cast<std::uint16_t>(palette.size());
    blocks.push_back({1046, "", {static_cast<std::uint8_t>(n >> 8), static_cast<std::uint8_t>(n & 0xFF)}});
  }
  Writer out(sink);
  out.key("8BPS");
  out.u16(1);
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
  out.u32(0);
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

void write_psd(int width, int height, const std::vector<PsdOutLayer> &layers, const PsdRows &merged,
               const PsdSink &sink, ThreadPool &pool, const std::vector<PsdOutChannel> &channels,
               const std::vector<PsdResource> &resources, int depth, bool gray) {
  const int layer_lanes = depth == 16 ? 8 : 4;
  const int colour_planes = gray ? 2 : 4;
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
    for (int i = 0; i < colour_planes; ++i) {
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
    std::vector<Plane *> colour;
    for (int i = 0; i < colour_planes; ++i) {
      colour.push_back(&p.planes[static_cast<std::size_t>(i)]);
    }
    measure(colour, layer_lanes, layer.rgba, pool, depth);
    if (layer.has_mask) {
      measure({&p.planes[static_cast<std::size_t>(colour_planes)]}, 1, layer.mask, pool, depth);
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
    for (const PsdBlock &b : layer.blocks) {
      x.insert(x.end(), {'8', 'B', 'I', 'M'});
      x.insert(x.end(), b.key.begin(), b.key.end());
      const std::uint32_t padded = (static_cast<std::uint32_t>(b.data.size()) + 3) & ~3u;
      put32(padded);
      x.insert(x.end(), b.data.begin(), b.data.end());
      x.resize(x.size() + (padded - b.data.size()), 0);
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
  const int merged_lanes = layer_lanes;
  const PsdRows matted = [&merged, width, merged_lanes](int y, int rows, std::uint8_t *dst, std::size_t stride) {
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
  const int merged_lane_ids[4] = {0, 1, 2, 3};
  const int gray_lane_ids[2] = {0, 3};
  std::vector<Plane> merged_planes(static_cast<std::size_t>(colour_planes));
  std::vector<Plane *> merged_ptrs;
  for (int c = 0; c < colour_planes; ++c) {
    merged_planes[static_cast<std::size_t>(c)].rect = canvas;
    merged_planes[static_cast<std::size_t>(c)].lane = gray ? gray_lane_ids[c] : merged_lane_ids[c];
    merged_ptrs.push_back(&merged_planes[static_cast<std::size_t>(c)]);
  }
  measure(merged_ptrs, merged_lanes, matted, pool, depth);
  std::vector<Plane> alpha_planes(channels.size());
  for (std::size_t i = 0; i < channels.size(); ++i) {
    alpha_planes[i].rect = canvas;
    measure({&alpha_planes[i]}, 1, channels[i].rows, pool, depth);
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
      units.push_back(0);
      const std::uint32_t count = static_cast<std::uint32_t>(units.size());
      for (int b = 3; b >= 0; --b) {
        unicode.data.push_back(static_cast<std::uint8_t>(count >> (8 * b)));
      }
      for (std::uint16_t u : units) {
        unicode.data.push_back(static_cast<std::uint8_t>(u >> 8));
        unicode.data.push_back(static_cast<std::uint8_t>(u & 0xFF));
      }
    }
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
  const std::uint64_t resource_len = resources_length(blocks);
  if (info + 4 + 4 > 0xffffffffull) {
    fail(StatusCode::Unsupported, "PSD layer data exceeds 4 GiB; PSB export is not supported");
  }
  Writer out(sink);
  out.key("8BPS");
  out.u16(1);
  const std::uint8_t reserved[6] = {0, 0, 0, 0, 0, 0};
  out.bytes(reserved, 6);
  out.u16(static_cast<std::uint16_t>(colour_planes + static_cast<int>(channels.size())));
  out.u32(static_cast<std::uint32_t>(height));
  out.u32(static_cast<std::uint32_t>(width));
  out.u16(static_cast<std::uint16_t>(depth));
  out.u16(gray ? 1 : 3);
  out.u32(0);
  out.u32(static_cast<std::uint32_t>(resource_len));
  write_resources(out, blocks);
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
      emit(plane, plane.mask ? 1 : layer_lanes, plane.mask ? p.layer->mask : p.layer->rgba, out, pool, depth);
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
    scan_rows(plane.rect, merged_lanes, matted, pool, [&](int y, int rows, const std::uint8_t *band, std::size_t stride) {
      std::vector<ByteBuffer> packed(static_cast<std::size_t>(rows));
      pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        std::vector<std::uint8_t> line;
        build_line(band + r * stride, width, merged_lanes, plane.lane, depth, line);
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
        std::vector<std::uint8_t> line;
        build_line(band + r * stride, width, 1, 0, depth, line);
        pack_bits(line.data(), line.size(), packed[r]);
      });
      for (int r = 0; r < rows; ++r) {
        out.bytes(packed[static_cast<std::size_t>(r)].data(), packed[static_cast<std::size_t>(r)].size());
      }
    });
  }
}

}
