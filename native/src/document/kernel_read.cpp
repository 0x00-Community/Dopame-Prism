#include "editor/kernel.hpp"

#include "editor/args.hpp"
#include "editor/frame.hpp"
#include "editor/image_codec.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"
#include "editor/png_codec.hpp"
#include "editor/psd_codec.hpp"
#include "editor/psd_document.hpp"
#include "editor/raster_ops.hpp"
#include "editor/sha256.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace editor {

namespace {

void check_output_size(const IRect &rect) {
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4;
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
}

constexpr int kMaxReadLevel = 4;

int parse_level(const Json &payload) {
  std::int64_t level = get_int_or(payload, "level", 0);
  if (level < 0 || level > kMaxReadLevel) {
    fail(StatusCode::InvalidArgument, "level must be between 0 and 4");
  }
  return static_cast<int>(level);
}

IRect level_canvas(int width, int height, int level) {
  const int n = 1 << level;
  return {0, 0, (width + n - 1) / n, (height + n - 1) / n};
}

void read_level_rgba(const Raster &raster, const IRect &rect, int level, std::uint8_t *dst, std::size_t stride,
                     ThreadPool &pool) {
  const int n = 1 << level;
  pool.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t i) {
    const int oy = rect.y + static_cast<int>(i);
    const int y0 = oy * n;
    const int y1 = std::min(raster.height(), y0 + n);
    const int ty = y0 / kTileSize;
    std::uint8_t *row = dst + i * stride;
    for (int ox = rect.x; ox < rect.right(); ++ox) {
      const int x0 = ox * n;
      const int x1 = std::min(raster.width(), x0 + n);
      const int tx = x0 / kTileSize;
      std::uint8_t *o = row + static_cast<std::size_t>(ox - rect.x) * 4;
      const Tile *tile = raster.tile(tx, ty);
      if (!tile) {
        std::memset(o, 0, 4);
        continue;
      }
      std::uint64_t sr = 0;
      std::uint64_t sg = 0;
      std::uint64_t sb = 0;
      std::uint64_t sa = 0;
      for (int y = y0; y < y1; ++y) {
        const std::uint8_t *p = tile->px + (static_cast<std::size_t>(y - ty * kTileSize) * kTileSize +
                                            static_cast<std::size_t>(x0 - tx * kTileSize)) *
                                               4;
        for (int x = x0; x < x1; ++x, p += 4) {
          const std::uint64_t a = p[3];
          sr += p[0] * a;
          sg += p[1] * a;
          sb += p[2] * a;
          sa += a;
        }
      }
      const std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
      if (sa == 0) {
        std::memset(o, 0, 4);
        continue;
      }
      o[0] = static_cast<std::uint8_t>((2 * sr + sa) / (2 * sa));
      o[1] = static_cast<std::uint8_t>((2 * sg + sa) / (2 * sa));
      o[2] = static_cast<std::uint8_t>((2 * sb + sa) / (2 * sa));
      o[3] = static_cast<std::uint8_t>((2 * sa + count) / (2 * count));
    }
  });
}

void read_level_mask(const LayerMask &mask, int width, int height, const IRect &rect, int level, std::uint8_t *dst,
                     std::size_t stride, ThreadPool &pool) {
  const int n = 1 << level;
  constexpr int kBandRows = 64;
  for (int band = rect.y; band < rect.bottom(); band += kBandRows) {
    const int rows = std::min(kBandRows, rect.bottom() - band);
    const IRect src = clip_rect64(static_cast<std::int64_t>(rect.x) * n, static_cast<std::int64_t>(band) * n,
                                  static_cast<std::int64_t>(rect.w) * n, static_cast<std::int64_t>(rows) * n,
                                  IRect{0, 0, width, height});
    std::vector<std::uint8_t> full(static_cast<std::size_t>(src.w) * static_cast<std::size_t>(src.h));
    read_layer_mask(mask, src, full.data(), static_cast<std::size_t>(src.w), pool);
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t i) {
      const int oy = band + static_cast<int>(i);
      std::uint8_t *row = dst + static_cast<std::size_t>(oy - rect.y) * stride;
      const int y0 = oy * n - src.y;
      const int y1 = std::min(src.h, y0 + n);
      for (int ox = rect.x; ox < rect.right(); ++ox) {
        const int x0 = ox * n - src.x;
        const int x1 = std::min(src.w, x0 + n);
        std::uint64_t sum = 0;
        for (int y = y0; y < y1; ++y) {
          const std::uint8_t *p = full.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(src.w);
          for (int x = x0; x < x1; ++x) {
            sum += p[x];
          }
        }
        const std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
        row[ox - rect.x] = static_cast<std::uint8_t>(count ? (2 * sum + count) / (2 * count) : mask.value);
      }
    });
  }
}

Json read_result(const IRect &rect) {
  return Json{{"rect", rect_json(rect)},
              {"stride", static_cast<std::int64_t>(rect.w) * 4},
              {"format", "rgba8"},
              {"alpha", "straight"}};
}

}

Reply Kernel::layer_read(const Json &payload) {
  Document &doc = document_for(payload);
  std::string layer_id = get_string(payload, "layer_id");
  if (has_field(payload, "step")) {
    // The layer's pixels at a History step (the History Brush's source); a layer that
    // did not exist then, or a different canvas, reads as transparent.
    const DocState &then = history_state(doc, get_int(payload, "step"));
    const int level = parse_level(payload);
    IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
    IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
    check_output_size(rect);
    Blob blob = make_blob(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4);
    const int at = find_layer(then, layer_id);
    if (at < 0 || canvas_changed(then, doc.state)) {
      std::memset(blob.bytes(), 0, blob.size);
    } else if (level == 0) {
      read_pixels(then.layers[static_cast<std::size_t>(at)].raster, rect, blob.bytes(),
                  static_cast<std::size_t>(rect.w) * 4, pool_);
    } else {
      read_level_rgba(then.layers[static_cast<std::size_t>(at)].raster, rect, level, blob.bytes(),
                      static_cast<std::size_t>(rect.w) * 4, pool_);
    }
    Json result = read_result(rect);
    result["level"] = level;
    return {std::move(result), std::move(blob)};
  }
  int idx = find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  const Layer &layer = doc.state.layers[static_cast<std::size_t>(idx)];
  // channel: the layer's own pixels, or one of its derived effect rasters
  // (protocol §5.12); an effect the layer does not have reads as transparent.
  const std::string channel = get_string_or(payload, "channel", "pixels");
  const LayerEffects *fx = layer.effects.get();
  const Raster *source = &layer.raster;
  const bool bevel = channel == "bevel_highlight" || channel == "bevel_shadow";
  if (channel == "shadow" || channel == "stroke" || channel == "fill" || channel == "glow" || channel == "inner" ||
      channel == "inner_glow" || channel == "satin" || bevel) {
    const bool has = fx && (channel == "shadow"       ? fx->has_shadow
                            : channel == "stroke"     ? fx->has_stroke
                            : channel == "glow"       ? fx->has_glow
                            : channel == "inner"      ? fx->has_inner
                            : channel == "inner_glow" ? fx->has_inner_glow
                            : channel == "satin"      ? fx->has_satin
                            : bevel                   ? fx->has_bevel
                                                      : fx->has_fill);
    source = !has                           ? nullptr
             : channel == "shadow"          ? &fx->shadow
             : channel == "stroke"          ? &fx->stroke
             : channel == "glow"            ? &fx->glow
             : channel == "inner"           ? &fx->inner
             : channel == "inner_glow"      ? &fx->inner_glow
             : channel == "satin"           ? &fx->satin
             : channel == "bevel_highlight" ? &fx->bevel_highlight
             : channel == "bevel_shadow"    ? &fx->bevel_shadow
                                            : &fx->fill;
  } else if (channel != "pixels") {
    fail(StatusCode::InvalidArgument, "channel must be pixels, shadow, stroke, fill, glow, inner, inner_glow, satin, "
                                      "bevel_highlight or bevel_shadow");
  }
  const int level = parse_level(payload);
  IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  check_output_size(rect);
  Blob blob = make_blob(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4);
  if (!source) {
    std::memset(blob.bytes(), 0, blob.size);
  } else if (level == 0) {
    read_pixels(*source, rect, blob.bytes(), static_cast<std::size_t>(rect.w) * 4, pool_);
  } else {
    read_level_rgba(*source, rect, level, blob.bytes(), static_cast<std::size_t>(rect.w) * 4, pool_);
  }
  Json result = read_result(rect);
  result["generation"] = layer.generation;
  result["level"] = level;
  return {std::move(result), std::move(blob)};
}

Reply Kernel::composite_read(const Json &payload) {
  Document &doc = document_for(payload);
  const int level = parse_level(payload);
  const IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  check_output_size(rect);
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  Blob blob = make_blob(stride * static_cast<std::size_t>(rect.h));
  if (level == 0) {
    composite_region(visible_layers(doc), rect, blob.bytes(), stride, pool_);
  } else {
    std::vector<CompositeLayer> layers = composite_program(doc.state);
    std::vector<Raster> rasters;
    std::vector<MaskPtr> masks;
    rasters.reserve(layers.size());
    masks.reserve(layers.size());
    std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(rect.h));
    std::vector<std::uint8_t> grey(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h));
    for (CompositeLayer &c : layers) {
      if (c.op != CompositeOp::Layer && c.op != CompositeOp::Adjust) {
        continue;
      }
      const Layer &l = doc.state.layers[c.index];
      if (c.op == CompositeOp::Layer) {
        read_level_rgba(*c.raster, rect, level, rgba.data(), stride, pool_);
        rasters.emplace_back(rect.right(), rect.bottom());
        write_pixels(rasters.back(), rect.x, rect.y, rgba.data(), rect.w, rect.h, stride, pool_);
        c.raster = &rasters.back();
      }
      if (c.mask) {
        read_level_mask(*l.mask, doc.state.width, doc.state.height, rect, level, grey.data(),
                        static_cast<std::size_t>(rect.w), pool_);
        masks.push_back(mask_from_bytes(rect.right(), rect.bottom(), l.mask->value, rect, grey.data(),
                                        static_cast<std::size_t>(rect.w), pool_));
        c.mask = masks.back().get();
      }
    }
    composite_region(layers, rect, blob.bytes(), stride, pool_);
  }
  Json result = read_result(rect);
  result["level"] = level;
  return {std::move(result), std::move(blob)};
}

Reply Kernel::layer_thumbnail(const Json &payload) {
  Document &doc = document_for(payload);
  std::string layer_id = get_string(payload, "layer_id");
  int idx = find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  int max = static_cast<int>(has_field(payload, "max") ? get_int_in(payload, "max", 1, 1024) : 64);
  std::string channel = get_string_or(payload, "channel", "pixels");
  if (channel != "pixels" && channel != "mask") {
    fail(StatusCode::InvalidArgument, "channel must be \"pixels\" or \"mask\"");
  }
  const Layer &layer = doc.state.layers[static_cast<std::size_t>(idx)];
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> pixels;
  if (channel == "mask") {
    if (!layer.mask) {
      fail(StatusCode::NotFound, "layer " + layer_id + " has no mask");
    }
    pixels = mask_thumbnail(*layer.mask, max, w, h, pool_);
  } else {
    pixels = thumbnail(layer.raster, max, w, h, pool_);
  }
  return {Json{{"width", w}, {"height", h}}, blob_from(std::move(pixels))};
}

Reply Kernel::mask_read(const Json &payload) {
  Document &doc = document_for(payload);
  std::string layer_id = get_string(payload, "layer_id");
  int idx = find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  const Layer &layer = doc.state.layers[static_cast<std::size_t>(idx)];
  const int level = parse_level(payload);
  IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  if (!layer.mask) {
    fail(StatusCode::NotFound, "layer " + layer_id + " has no mask");
  }
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
  Blob blob;
  if (!rect.empty()) {
    blob = make_blob(bytes);
    if (level == 0) {
      read_layer_mask(*layer.mask, rect, blob.bytes(), static_cast<std::size_t>(rect.w), pool_);
    } else {
      read_level_mask(*layer.mask, doc.state.width, doc.state.height, rect, level, blob.bytes(),
                      static_cast<std::size_t>(rect.w), pool_);
    }
  }
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", layer.mask->generation},
              {"level", level}};
  return {std::move(result), std::move(blob)};
}

Reply Kernel::channel_read(const Json &payload) {
  Document &doc = document_for(payload);
  const std::string id = get_string(payload, "channel_id");
  const int idx = find_channel(doc.state, id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "channel " + id + " not found");
  }
  const AlphaChannel &ch = doc.state.channels[static_cast<std::size_t>(idx)];
  const int level = parse_level(payload);
  IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
  Blob blob;
  if (!rect.empty()) {
    blob = make_blob(bytes);
    if (level == 0) {
      read_layer_mask(ch.mask, rect, blob.bytes(), static_cast<std::size_t>(rect.w), pool_);
    } else {
      read_level_mask(ch.mask, doc.state.width, doc.state.height, rect, level, blob.bytes(),
                      static_cast<std::size_t>(rect.w), pool_);
    }
  }
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", ch.mask.generation},
              {"level", level}};
  return {std::move(result), std::move(blob)};
}

Reply Kernel::selection_read(const Json &payload) {
  Document &doc = document_for(payload);
  const Mask *mask = doc.state.selection.get();
  IRect canvas{0, 0, doc.state.width, doc.state.height};
  IRect rect;
  if (mask) {
    rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : mask->bounds();
  } else if (has_field(payload, "rect")) {
    parse_rect(payload["rect"], canvas, "rect");
  }
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
  Blob blob;
  if (mask && !rect.empty()) {
    blob = make_blob(bytes);
    read_selection(*mask, rect, blob.bytes(), static_cast<std::size_t>(rect.w), pool_);
  }
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", doc.state.selection_generation}};
  return {std::move(result), std::move(blob)};
}

}
