#include "editor/document/kernel.hpp"

#include "editor/base/color_math.hpp"
#include "editor/base/color_profile.hpp"
#include "editor/operators/find_photos.hpp"

#include "editor/assets/image_codec.hpp"
#include "editor/assets/png_codec.hpp"
#include "editor/assets/psd_codec.hpp"
#include "editor/base/limits.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd_document.hpp"
#include "editor/operators/edge_map.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/layer_style.hpp"
#include "editor/operators/overflow.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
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

enum class ReadChannel : std::uint8_t { Pixels, Outside, MaskGray, SmartSource, Effect, Unknown };

constexpr NameEntry<ReadChannel> kReadChannels[] = {{"pixels", ReadChannel::Pixels},
                                                    {"outside", ReadChannel::Outside},
                                                    {"mask_gray", ReadChannel::MaskGray},
                                                    {"smart_source", ReadChannel::SmartSource}};

ReadChannel read_channel(const std::string &name) {
  if (is_effect_channel(name)) {
    return ReadChannel::Effect;
  }
  ReadChannel channel = ReadChannel::Unknown;
  find_name(kReadChannels, name, channel);
  return channel;
}

enum class ThumbnailChannel : std::uint8_t { Pixels, Mask };

constexpr NameEntry<ThumbnailChannel> kThumbnailChannels[] = {{"pixels", ThumbnailChannel::Pixels},
                                                              {"mask", ThumbnailChannel::Mask}};

int parse_level(const Json &payload) {
  std::int64_t level = get_int_or(payload, "level", 0);
  if (level < 0 || level > kMaxReadLevel) {
    fail(StatusCode::InvalidArgument, "level must be between 0 and 4");
  }
  return static_cast<int>(level);
}

Json read_result(const IRect &rect) {
  return Json{{"rect", rect_json(rect)},
              {"stride", static_cast<std::int64_t>(rect.w) * 4},
              {"format", "rgba8"},
              {"alpha", "straight"}};
}

std::vector<IRect> tile_pieces(const IRect &rect) {
  std::vector<IRect> out;
  for (int y = rect.y; y < rect.bottom();) {
    const int y1 = std::min(rect.bottom(), (y / kTileSize + 1) * kTileSize);
    for (int x = rect.x; x < rect.right();) {
      const int x1 = std::min(rect.right(), (x / kTileSize + 1) * kTileSize);
      out.push_back({x, y, x1 - x, y1 - y});
      x = x1;
    }
    y = y1;
  }
  return out;
}

using PieceProbe = std::function<bool(const IRect &, std::uint8_t *)>;
using PieceRead = std::function<void(const IRect &, std::uint8_t *, std::size_t)>;

Json uniform_value(const std::uint8_t *v, int bpp) {
  if (bpp == 1) {
    return v[0];
  }
  return Json::array({v[0], v[1], v[2], v[3]});
}

Blob read_tiles(const Json &payload, const IRect &rect, int bpp, const PieceProbe &probe, const PieceRead &read,
                Json &result, const Blob *whole = nullptr) {
  if (!rect.empty() && get_bool_or(payload, "uniform_ok", false)) {
    const std::vector<IRect> pieces = tile_pieces(rect);
    std::vector<std::array<std::uint8_t, 4>> values(pieces.size());
    std::vector<std::uint8_t> flat(pieces.size(), 0);
    std::size_t rest = 0;
    bool any = false;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      flat[i] = probe(pieces[i], values[i].data()) ? 1 : 0;
      any = any || flat[i];
      if (!flat[i]) {
        rest += static_cast<std::size_t>(pieces[i].w) * static_cast<std::size_t>(pieces[i].h) *
                static_cast<std::size_t>(bpp);
      }
    }
    if (any) {
      Json marks = Json::array();
      for (std::size_t i = 0; i < pieces.size(); ++i) {
        marks.push_back(flat[i] ? uniform_value(values[i].data(), bpp) : Json(nullptr));
      }
      result["uniform"] = std::move(marks);
      Blob blob = make_blob(rest);
      std::size_t at = 0;
      for (std::size_t i = 0; i < pieces.size(); ++i) {
        if (flat[i]) {
          continue;
        }
        const std::size_t stride = static_cast<std::size_t>(pieces[i].w) * static_cast<std::size_t>(bpp);
        read(pieces[i], blob.bytes() + at, stride);
        at += stride * static_cast<std::size_t>(pieces[i].h);
      }
      return blob;
    }
  }
  if (whole) {
    return *whole;
  }
  const std::size_t stride = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(bpp);
  Blob blob = make_blob(stride * static_cast<std::size_t>(rect.h));
  if (!rect.empty()) {
    read(rect, blob.bytes(), stride);
  }
  return blob;
}

Blob read_raster_tiles(const Json &payload, const Raster *source, const IRect &rect, int level, Json &result,
                       ThreadPool &pool) {
  return read_tiles(
      payload, rect, 4,
      [&](const IRect &piece, std::uint8_t *v) {
        if (!source) {
          std::memset(v, 0, 4);
          return true;
        }
        Rgba8 c{};
        if (!raster_uniform(*source, piece, level, c)) {
          return false;
        }
        std::memcpy(v, c.data(), 4);
        return true;
      },
      [&](const IRect &piece, std::uint8_t *dst, std::size_t stride) {
        if (!source) {
          for (int y = 0; y < piece.h; ++y) {
            std::memset(dst + static_cast<std::size_t>(y) * stride, 0, static_cast<std::size_t>(piece.w) * 4);
          }
        } else if (level == 0) {
          read_pixels(*source, piece, dst, stride, pool);
        } else {
          read_level_rgba(*source, piece, level, dst, stride, pool);
        }
      },
      result);
}

Blob read_mask_tiles(const Json &payload, const LayerMask &mask, int width, int height, const IRect &rect, int level,
                     Json &result, ThreadPool &pool) {
  return read_tiles(
      payload, rect, 1,
      [&](const IRect &piece, std::uint8_t *v) { return mask_uniform(mask, width, height, piece, level, *v); },
      [&](const IRect &piece, std::uint8_t *dst, std::size_t stride) {
        if (level == 0) {
          read_layer_mask(mask, piece, dst, stride, pool);
        } else {
          read_level_mask(mask, width, height, piece, level, dst, stride, pool);
        }
      },
      result);
}

}

Reply Kernel::layer_read(const Json &payload) {
  Document &doc = document_for(payload);
  std::string layer_id = get_string(payload, "layer_id");
  if (has_field(payload, "step") || has_field(payload, "source_snapshot")) {
    const DocState &then = history_source(doc, payload, "step");
    const int level = parse_level(payload);
    IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
    IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
    check_output_size(rect);
    const int at = find_layer(then, layer_id);
    const Raster *past =
        at < 0 || canvas_changed(then, doc.state) ? nullptr : &then.layers[static_cast<std::size_t>(at)].raster;
    Json result = read_result(rect);
    result["level"] = level;
    Blob blob = read_raster_tiles(payload, past, rect, level, result, pool_);
    return {std::move(result), std::move(blob)};
  }
  int idx = find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  const Layer &layer = doc.state.layers[static_cast<std::size_t>(idx)];
  const std::string name = get_string_or(payload, "channel", "pixels");
  const ReadChannel channel = read_channel(name);
  if (channel == ReadChannel::SmartSource) {
    if (!layer.smart) {
      fail(StatusCode::InvalidArgument, "layer " + layer_id + " is not a smart object");
    }
    const Raster &src = layer.smart->source;
    const IRect whole{0, 0, src.width(), src.height()};
    check_output_size(whole);
    Blob blob = make_blob(static_cast<std::size_t>(whole.w) * static_cast<std::size_t>(whole.h) * 4);
    read_pixels(src, whole, blob.bytes(), static_cast<std::size_t>(whole.w) * 4, pool_);
    return {read_result(whole), std::move(blob)};
  }
  const LayerEffects *fx = layer.effects.get();
  const Raster *source = &layer.raster;
  const int level = parse_level(payload);
  IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  check_output_size(rect);
  Raster ghost;
  if (channel == ReadChannel::Effect) {
    source = effect_channel_raster(fx, name);
  } else if (channel == ReadChannel::MaskGray) {
    source = layer.mask ? read_cache_.mask_gray(*layer.mask, doc.state.width, doc.state.height, pool_) : nullptr;
  } else if (channel == ReadChannel::Outside && has_field(payload, "fit")) {
    source = read_cache_.fitted_outside(layer, doc.state.width, doc.state.height, pool_);
  } else if (channel == ReadChannel::Outside) {
    source = nullptr;
    if (const OverflowPtr outside = read_cache_.outside(layer, pool_)) {
      const int dx =
          static_cast<int>(get_int_in(payload, "dx", -kMaxCanvas - kMaxOffCanvas, kMaxCanvas + kMaxOffCanvas));
      const int dy =
          static_cast<int>(get_int_in(payload, "dy", -kMaxCanvas - kMaxOffCanvas, kMaxCanvas + kMaxOffCanvas));
      const IRect whole{0, 0, doc.state.width, doc.state.height};
      const IRect want = intersect({rect.x << level, rect.y << level, rect.w << level, rect.h << level}, whole);
      ghost = Raster(doc.state.width, doc.state.height);
      const Overflow &o = *outside;
      for (const IRect &s : subtract_rect(overflow_bounds(o), whole)) {
        const IRect moved = intersect({s.x + dx, s.y + dy, s.w, s.h}, want);
        copy_pixels(o.pixels, o.frame.x + dx, o.frame.y + dy, ghost, 0, 0, moved, pool_);
      }
      source = &ghost;
    }
  } else if (channel != ReadChannel::Pixels) {
    fail(StatusCode::InvalidArgument, "channel must be pixels, outside, shadow, stroke, fill, glow, inner, inner_glow, "
                                      "satin, pattern_overlay, bevel_highlight or bevel_shadow");
  }
  Json result = read_result(rect);
  result["generation"] = layer.generation;
  result["level"] = level;
  Blob blob = read_raster_tiles(payload, source, rect, level, result, pool_);
  return {std::move(result), std::move(blob)};
}

Reply Kernel::find_photos(const Json &payload) {
  Document &doc = document_for(payload);
  const int w = doc.state.width;
  const int h = doc.state.height;
  const std::int64_t threshold = get_int_or(payload, "threshold", 24);
  if (threshold < 1 || threshold > 200) {
    fail(StatusCode::InvalidArgument, "threshold must be 1..200");
  }
  const int step = std::max(1, (std::max(w, h) + 1023) / 1024);
  const int sw = (w + step - 1) / step;
  const int sh = (h + step - 1) / step;
  const std::vector<CompositeLayer> layers = visible_layers(doc);
  std::vector<std::uint8_t> small(static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh) * 4);
  std::vector<std::uint8_t> band(static_cast<std::size_t>(w) * 4 * static_cast<std::size_t>(step));
  for (int sy = 0; sy < sh; ++sy) {
    const int y0 = sy * step;
    const int rows = std::min(step, h - y0);
    composite_region(layers, IRect{0, y0, w, rows}, band.data(), static_cast<std::size_t>(w) * 4, pool_);
    pool_.parallel_for(static_cast<std::size_t>(sw), [&](std::size_t sx) {
      const int x0 = static_cast<int>(sx) * step;
      const int cols = std::min(step, w - x0);
      std::array<unsigned, 4> sum{0, 0, 0, 0};
      for (int r = 0; r < rows; ++r) {
        const std::uint8_t *p = band.data() + (static_cast<std::size_t>(r) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x0)) * 4;
        for (int c = 0; c < cols * 4; ++c) {
          sum[static_cast<std::size_t>(c % 4)] += p[c];
        }
      }
      const unsigned count = static_cast<unsigned>(rows * cols);
      std::uint8_t *o = small.data() + (static_cast<std::size_t>(sy) * static_cast<std::size_t>(sw) + sx) * 4;
      for (int c = 0; c < 4; ++c) {
        o[c] = static_cast<std::uint8_t>((sum[static_cast<std::size_t>(c)] + count / 2) / count);
      }
    });
  }
  Json photos = Json::array();
  for (const FoundPhoto &f : editor::find_photos(small.data(), sw, sh, static_cast<int>(threshold))) {
    const double inset = 2.0 * step;
    photos.push_back({{"cx", f.cx * step},
                      {"cy", f.cy * step},
                      {"width", std::max(1.0, f.width * step - inset)},
                      {"height", std::max(1.0, f.height * step - inset)},
                      {"angle", f.angle}});
  }
  return {Json{{"photos", std::move(photos)}, {"scale", step}}, {}};
}

Reply Kernel::composite_histogram(const Json &payload) {
  Document &doc = document_for(payload);
  const int w = doc.state.width;
  const int h = doc.state.height;
  constexpr int kBand = 512;
  constexpr int kChunkRows = 16;
  const int bands = (h + kBand - 1) / kBand;
  const std::vector<CompositeLayer> layers = visible_layers(doc);
  std::vector<std::array<std::uint32_t, 1024>> bins;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * kBand * 4);
  for (int b = 0; b < bands; ++b) {
    const IRect band{0, b * kBand, w, std::min(kBand, h - b * kBand)};
    composite_region(layers, band, px.data(), static_cast<std::size_t>(band.w) * 4, pool_);
    const int chunks = (band.h + kChunkRows - 1) / kChunkRows;
    const std::size_t base = bins.size();
    bins.resize(base + static_cast<std::size_t>(chunks));
    pool_.parallel_for(static_cast<std::size_t>(chunks), [&](std::size_t c) {
      std::array<std::uint32_t, 1024> &bin = bins[base + c];
      bin.fill(0);
      const std::size_t from = c * kChunkRows * static_cast<std::size_t>(band.w) * 4;
      const std::size_t to =
          std::min<std::size_t>(static_cast<std::size_t>(band.h) * static_cast<std::size_t>(band.w) * 4,
                                (c + 1) * kChunkRows * static_cast<std::size_t>(band.w) * 4);
      for (std::size_t i = from; i < to; i += 4) {
        if (px[i + 3] == 0) {
          continue;
        }
        ++bin[px[i]];
        ++bin[256 + px[i + 1]];
        ++bin[512 + px[i + 2]];
        const int l = (luma601_milli(px[i], px[i + 1], px[i + 2]) + 500) / 1000;
        ++bin[768 + static_cast<std::size_t>(l)];
      }
    });
  }
  std::array<std::uint32_t, 1024> total{};
  for (const auto &bin : bins) {
    for (std::size_t i = 0; i < total.size(); ++i) {
      total[i] += bin[i];
    }
  }
  const auto slice = [&](std::size_t from) {
    return Json(std::vector<std::uint32_t>(total.begin() + static_cast<std::ptrdiff_t>(from),
                                           total.begin() + static_cast<std::ptrdiff_t>(from + 256)));
  };
  return {Json{{"r", slice(0)}, {"g", slice(256)}, {"b", slice(512)}, {"l", slice(768)}}, {}};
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
      if (c.board) {
        c.clip = level_clip(c.clip, level);
      }
      if (c.op != CompositeOp::Layer && c.op != CompositeOp::Adjust) {
        continue;
      }
      if (c.index >= doc.state.layers.size()) {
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
  if (get_bool_or(payload, "to_srgb", false) && doc.state.profile) {
    transform_rgba(ColorTransform(*doc.state.profile, *srgb_profile()), blob.bytes(),
                   static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h), &pool_);
  }
  Json result = read_result(rect);
  result["level"] = level;
  const std::uint8_t *full = blob.bytes();
  Blob packed = read_tiles(
      payload, rect, 4,
      [&](const IRect &piece, std::uint8_t *v) {
        return span_uniform(full + static_cast<std::size_t>(piece.y - rect.y) * stride +
                                static_cast<std::size_t>(piece.x - rect.x) * 4,
                            stride, piece.w, piece.h, 4, v);
      },
      [&](const IRect &piece, std::uint8_t *dst, std::size_t out_stride) {
        for (int y = 0; y < piece.h; ++y) {
          std::memcpy(dst + static_cast<std::size_t>(y) * out_stride,
                      full + static_cast<std::size_t>(piece.y - rect.y + y) * stride +
                          static_cast<std::size_t>(piece.x - rect.x) * 4,
                      static_cast<std::size_t>(piece.w) * 4);
        }
      },
      result, &blob);
  return {std::move(result), std::move(packed)};
}

Reply Kernel::edges_read(const Json &payload) {
  Document &doc = document_for(payload);
  const IRect canvas{0, 0, doc.state.width, doc.state.height};
  const IRect rect = parse_rect(require_field(payload, "rect"), canvas, "rect");
  check_output_size(rect);
  Json result{{"rect", rect_json(rect)}, {"stride", static_cast<std::int64_t>(rect.w) * 4}, {"format", "edge8"}};
  if (rect.empty()) {
    return {std::move(result), Blob()};
  }
  const IRect source = edge_source_rect(rect, canvas);
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(source.w) * static_cast<std::size_t>(source.h) * 4);
  composite_region(visible_layers(doc), source, rgba.data(), static_cast<std::size_t>(source.w) * 4, pool_);
  Blob blob = make_blob(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4);
  edge_features(rgba.data(), source, rect, blob.bytes(), pool_);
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
  const ThumbnailChannel channel =
      get_enum_or(payload, "channel", kThumbnailChannels, ThumbnailChannel::Pixels, true);
  const Layer &layer = doc.state.layers[static_cast<std::size_t>(idx)];
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> pixels;
  if (channel == ThumbnailChannel::Mask) {
    if (!layer.mask) {
      fail(StatusCode::NotFound, "layer " + layer_id + " has no mask");
    }
    pixels = mask_thumbnail(*layer.mask, max, w, h, pool_);
  } else {
    pixels = thumbnail(layer.raster, max, w, h, pool_);
  }
  return {Json{{"width", w}, {"height", h}}, blob_from(std::move(pixels))};
}

Reply Kernel::trace_bitmap(const Json &payload, const std::vector<std::uint8_t> &binary) {
  const Json &rect = require_object(payload, "rect");
  const std::int64_t lim = std::int64_t{1} << 30;
  const std::int64_t x = get_int_in(rect, "x", -lim, lim);
  const std::int64_t y = get_int_in(rect, "y", -lim, lim);
  const int w = static_cast<int>(get_int_in(rect, "w", 1, kMaxCanvas * 4));
  const int h = static_cast<int>(get_int_in(rect, "h", 1, kMaxCanvas * 4));
  if (binary.size() != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) {
    fail(StatusCode::InvalidArgument, "binary must hold w * h RGBA pixels; the alpha is traced");
  }
  const double tolerance = get_number_or(payload, "tolerance", 1.0);
  if (!(tolerance >= 0.2 && tolerance <= 10.0)) {
    fail(StatusCode::InvalidArgument, "tolerance must be in [0.2, 10]");
  }
  std::vector<std::uint8_t> alpha(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  for (std::size_t i = 0; i < alpha.size(); ++i) {
    alpha[i] = binary[i * 4 + 3];
  }
  const MaskPtr mask = mask_from_bytes(w, h, 0, IRect{0, 0, w, h}, alpha.data(), static_cast<std::size_t>(w), pool_);
  Json subpaths = trace_selection(*mask, tolerance, pool_);
  for (Json &sp : subpaths) {
    for (Json &a : sp["anchors"]) {
      for (std::size_t k = 0; k < 6; k += 2) {
        a[k] = a[k].get<double>() + static_cast<double>(x);
        a[k + 1] = a[k + 1].get<double>() + static_cast<double>(y);
      }
    }
  }
  return {Json{{"subpaths", std::move(subpaths)}}, {}};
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
  const std::optional<LayerMask> shown = display_mask(layer);
  if (!shown) {
    fail(StatusCode::NotFound, "layer " + layer_id + " has no mask");
  }
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", display_mask_generation(layer)},
              {"level", level}};
  Blob blob;
  if (!rect.empty()) {
    blob = read_mask_tiles(payload, *shown, doc.state.width, doc.state.height, rect, level, result, pool_);
  }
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
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", ch.mask.generation},
              {"level", level}};
  Blob blob;
  if (!rect.empty()) {
    blob = read_mask_tiles(payload, ch.mask, doc.state.width, doc.state.height, rect, level, result, pool_);
  }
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
