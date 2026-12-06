#include "editor/worker/methods.hpp"

#include "editor/base/limits.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/vector_mask.hpp"
#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/layer_style.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>

namespace editor {
namespace methods {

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

constexpr NameEntry<ThumbnailChannel> kThumbnailChannels[] = {{"pixels", ThumbnailChannel::Pixels},
                                                              {"mask", ThumbnailChannel::Mask},
                                                              {"filter_mask", ThumbnailChannel::FilterMask}};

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

Document &document_of(Kernel &k, const Json &payload) { return k.documents().find(get_string(payload, "document_id")); }

bool planes_requested(const Json &payload) {
  if (!has_field(payload, "depth")) {
    return false;
  }
  const std::int64_t depth = get_int(payload, "depth");
  if (depth != 8 && depth != 16) {
    fail(StatusCode::InvalidArgument, "depth must be 8 or 16");
  }
  if (depth == 16 && (get_int_or(payload, "level", 0) != 0 || get_bool_or(payload, "uniform_ok", false))) {
    fail(StatusCode::InvalidArgument, "a 16-bit read is level 0 and does not pack uniform tiles");
  }
  return depth == 16;
}

void check_planes_size(const IRect &rect) {
  const std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 8;
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
}

Blob layer_planes(const Layer &layer, const IRect &rect, ThreadPool &pool) {
  const std::size_t n = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  Blob blob = make_blob(n * 8);
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  read_pixels(layer.raster, rect, blob.bytes(), stride, pool);
  const bool deep = layer.low.width() == layer.raster.width() && layer.low.height() == layer.raster.height();
  Raster low = deep ? layer.low : layer.raster;
  for (int ty = 0; ty < low.tiles_y(); ++ty) {
    for (int tx = 0; tx < low.tiles_x(); ++tx) {
      if (!low.tile(tx, ty) && layer.raster.tile(tx, ty)) {
        low.set_tile(tx, ty, layer.raster.tile_ptr(tx, ty));
      }
    }
  }
  read_pixels(low, rect, blob.bytes() + n * 4, stride, pool);
  return blob;
}

}

Reply layer_read(Kernel &k, const Json &payload, const InFrame &) {
  Document &doc = document_of(k, payload);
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
    Blob blob = read_raster_tiles(payload, past, rect, level, result, k.pool());
    return {std::move(result), std::move(blob)};
  }
  const Layer &layer = k.documents().find_layer(doc, layer_id);
  const std::string name = get_string_or(payload, "channel", "pixels");
  const ReadChannel channel = read_channel(name);
  if (planes_requested(payload)) {
    if (channel != ReadChannel::Pixels) {
      fail(StatusCode::InvalidArgument, "a 16-bit read takes the pixels channel only");
    }
    const IRect canvas{0, 0, doc.state.width, doc.state.height};
    const IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
    check_planes_size(rect);
    Json result = read_result(rect);
    result["generation"] = layer.generation;
    result["depth"] = 16;
    return {std::move(result), layer_planes(layer, rect, k.pool())};
  }
  if (channel == ReadChannel::SmartSource) {
    if (!layer.smart) {
      fail(StatusCode::InvalidArgument, "layer " + layer_id + " is not a smart object");
    }
    const Raster &src = layer.smart->source;
    const IRect whole{0, 0, src.width(), src.height()};
    check_output_size(whole);
    Blob blob = make_blob(static_cast<std::size_t>(whole.w) * static_cast<std::size_t>(whole.h) * 4);
    read_pixels(src, whole, blob.bytes(), static_cast<std::size_t>(whole.w) * 4, k.pool());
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
    source = layer.mask ? k.readers().mask_gray(doc, *layer.mask) : nullptr;
  } else if (channel == ReadChannel::Outside && has_field(payload, "fit")) {
    source = k.readers().fitted_outside(doc, layer);
  } else if (channel == ReadChannel::Outside) {
    source = nullptr;
    if (const OverflowPtr outside = k.readers().outside(layer)) {
      const int dx =
          static_cast<int>(get_int_in(payload, "dx", -kMaxCanvas - kMaxOffCanvas, kMaxCanvas + kMaxOffCanvas));
      const int dy =
          static_cast<int>(get_int_in(payload, "dy", -kMaxCanvas - kMaxOffCanvas, kMaxCanvas + kMaxOffCanvas));
      ghost = k.readers().outside_ghost(doc, *outside, rect, level, dx, dy);
      source = &ghost;
    }
  } else if (channel != ReadChannel::Pixels) {
    fail(StatusCode::InvalidArgument, "channel must be pixels, outside, shadow, stroke, fill, glow, inner, inner_glow, "
                                      "satin, pattern_overlay, bevel_highlight or bevel_shadow");
  }
  Json result = read_result(rect);
  result["generation"] = layer.generation;
  result["level"] = level;
  Blob blob = read_raster_tiles(payload, source, rect, level, result, k.pool());
  return {std::move(result), std::move(blob)};
}

Reply find_photos(Kernel &k, const Json &payload, const InFrame &) {
  Document &doc = document_of(k, payload);
  const std::int64_t threshold = get_int_or(payload, "threshold", 24);
  if (threshold < 1 || threshold > 200) {
    fail(StatusCode::InvalidArgument, "threshold must be 1..200");
  }
  const FoundPhotos found = k.readers().find_photos(doc, static_cast<int>(threshold));
  const int step = found.step;
  Json photos = Json::array();
  for (const FoundPhoto &f : found.photos) {
    const double inset = 2.0 * step;
    photos.push_back({{"cx", f.cx * step},
                      {"cy", f.cy * step},
                      {"width", std::max(1.0, f.width * step - inset)},
                      {"height", std::max(1.0, f.height * step - inset)},
                      {"angle", f.angle}});
  }
  return {Json{{"photos", std::move(photos)}, {"scale", step}}, {}};
}

Reply composite_histogram(Kernel &k, const Json &payload, const InFrame &) {
  const std::array<std::uint32_t, 1024> total = k.readers().histogram(document_of(k, payload));
  const auto slice = [&](std::size_t from) {
    return Json(std::vector<std::uint32_t>(total.begin() + static_cast<std::ptrdiff_t>(from),
                                           total.begin() + static_cast<std::ptrdiff_t>(from + 256)));
  };
  return {Json{{"r", slice(0)}, {"g", slice(256)}, {"b", slice(512)}, {"l", slice(768)}}, {}};
}

Reply composite_read(Kernel &k, const Json &payload, const InFrame &) {
  Document &doc = document_of(k, payload);
  if (planes_requested(payload)) {
    if (get_bool_or(payload, "to_srgb", false)) {
      fail(StatusCode::InvalidArgument, "a 16-bit read does not convert to sRGB");
    }
    const IRect canvas{0, 0, doc.state.width, doc.state.height};
    const IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
    check_planes_size(rect);
    Json result = read_result(rect);
    result["level"] = 0;
    result["depth"] = 16;
    return {std::move(result), k.readers().composite_planes(doc, rect)};
  }
  const int level = parse_level(payload);
  const IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  check_output_size(rect);
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  Blob blob = k.readers().composite(doc, rect, level);
  if (get_bool_or(payload, "to_srgb", false)) {
    k.readers().composite_to_srgb(doc, rect, blob);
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

Reply edges_read(Kernel &k, const Json &payload, const InFrame &) {
  Document &doc = document_of(k, payload);
  const IRect canvas{0, 0, doc.state.width, doc.state.height};
  const IRect rect = parse_rect(require_field(payload, "rect"), canvas, "rect");
  check_output_size(rect);
  Json result{{"rect", rect_json(rect)}, {"stride", static_cast<std::int64_t>(rect.w) * 4}, {"format", "edge8"}};
  if (rect.empty()) {
    return {std::move(result), Blob()};
  }
  return {std::move(result), k.readers().edges(doc, rect)};
}

Reply layer_thumbnail(Kernel &k, const Json &payload, const InFrame &) {
  Document &doc = document_of(k, payload);
  std::string layer_id = get_string(payload, "layer_id");
  const Layer &layer = k.documents().find_layer(doc, layer_id);
  int max = static_cast<int>(has_field(payload, "max") ? get_int_in(payload, "max", 1, 1024) : 64);
  const ThumbnailChannel channel =
      get_enum_or(payload, "channel", kThumbnailChannels, ThumbnailChannel::Pixels, true);
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> pixels = k.readers().thumbnail(layer, channel, max, w, h);
  return {Json{{"width", w}, {"height", h}}, blob_from(std::move(pixels))};
}

Reply path_trace(Kernel &k, const Json &payload, const InFrame &in) {
  const std::vector<std::uint8_t> &binary = in.binary;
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
  Json subpaths = k.readers().trace_alpha(binary.data(), w, h, tolerance);
  for (Json &sp : subpaths) {
    for (Json &a : sp["anchors"]) {
      for (std::size_t i = 0; i < 6; i += 2) {
        a[i] = a[i].get<double>() + static_cast<double>(x);
        a[i + 1] = a[i + 1].get<double>() + static_cast<double>(y);
      }
    }
  }
  return {Json{{"subpaths", std::move(subpaths)}}, {}};
}

Reply mask_read(Kernel &k, const Json &payload, const InFrame &) {
  Document &doc = document_of(k, payload);
  std::string layer_id = get_string(payload, "layer_id");
  const Layer &layer = k.documents().find_layer(doc, layer_id);
  const int level = parse_level(payload);
  IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  const bool filter = get_bool_or(payload, "filter", false);
  if (filter && (!layer.smart || !layer.smart->mask)) {
    fail(StatusCode::NotFound, "layer " + layer_id + " has no smart filter mask");
  }
  const std::optional<LayerMask> shown = filter ? layer.smart->mask : display_mask(layer);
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
              {"generation", filter ? shown->generation : display_mask_generation(layer)},
              {"level", level}};
  Blob blob;
  if (!rect.empty()) {
    blob = read_mask_tiles(payload, *shown, doc.state.width, doc.state.height, rect, level, result, k.pool());
  }
  return {std::move(result), std::move(blob)};
}

Reply channel_read(Kernel &k, const Json &payload, const InFrame &) {
  Document &doc = document_of(k, payload);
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
    blob = read_mask_tiles(payload, ch.mask, doc.state.width, doc.state.height, rect, level, result, k.pool());
  }
  return {std::move(result), std::move(blob)};
}

Reply selection_read(Kernel &k, const Json &payload, const InFrame &) {
  Document &doc = document_of(k, payload);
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
    read_selection(*mask, rect, blob.bytes(), static_cast<std::size_t>(rect.w), k.pool());
  }
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", doc.state.selection_generation}};
  return {std::move(result), std::move(blob)};
}

}
}
