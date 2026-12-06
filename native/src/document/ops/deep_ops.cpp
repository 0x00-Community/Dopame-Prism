#include "op_context_internal.hpp"

#include "editor/document/args/args.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/deep_pixels.hpp"
#include "editor/operators/filter/bitmap_mode.hpp"
#include "editor/operators/filter/palette.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace editor {

namespace ops {

namespace {

constexpr NameEntry<BitmapMethod> kBitmapMethods[] = {{"threshold", BitmapMethod::Threshold},
                                                      {"pattern", BitmapMethod::Pattern},
                                                      {"diffusion", BitmapMethod::Diffusion},
                                                      {"halftone", BitmapMethod::Halftone}};

constexpr NameEntry<HalftoneShape> kHalftoneShapes[] = {
    {"round", HalftoneShape::Round},   {"ellipse", HalftoneShape::Ellipse}, {"line", HalftoneShape::Line},
    {"square", HalftoneShape::Square}, {"cross", HalftoneShape::Cross},     {"diamond", HalftoneShape::Diamond}};

bool same_frame(const OverflowPtr &a, const OverflowPtr &b) {
  if (!a || !b) {
    return !a && !b;
  }
  const IRect &x = a->frame;
  const IRect &y = b->frame;
  return x.x == y.x && x.y == y.y && x.w == y.w && x.h == y.h;
}

struct LowJob {
  const Raster *hi;
  Raster *low;
  const Raster *was_hi;
  const Raster *was_lo;
  int tx;
  int ty;
};

alignas(64) const std::uint8_t kZeroTile[kTileBytes] = {};

TilePtr reconciled_low(const TilePtr &was_hi, const TilePtr &was_lo, const TilePtr &now_hi) {
  if (!was_lo || was_lo == was_hi) {
    return now_hi;
  }
  const std::uint8_t *h0 = was_hi ? was_hi->px : kZeroTile;
  const std::uint8_t *h1 = now_hi ? now_hi->px : kZeroTile;
  const std::uint8_t *l0 = was_lo->px;
  TilePtr out = std::make_shared<Tile>();
  std::uint8_t *d = out->px;
  unsigned off_hi = 0;
  unsigned off_old = 0;
  for (std::size_t i = 0; i < kTileBytes; ++i) {
    const std::uint8_t v = h1[i] != h0[i] ? h1[i] : l0[i];
    d[i] = v;
    off_hi |= static_cast<unsigned>(v ^ h1[i]);
    off_old |= static_cast<unsigned>(v ^ l0[i]);
  }
  if (off_hi == 0) {
    return now_hi;
  }
  if (off_old == 0) {
    return was_lo;
  }
  update_tile_bounds(*out);
  return out;
}

void queue_low_jobs(const Raster &hi, Raster &low, const Raster &was_hi, const Raster &was_lo, std::vector<LowJob> &jobs) {
  for (int ty = 0; ty < hi.tiles_y(); ++ty) {
    for (int tx = 0; tx < hi.tiles_x(); ++tx) {
      if (!hi.shares_tile(was_hi, tx, ty) && low.shares_tile(was_lo, tx, ty)) {
        jobs.push_back(LowJob{&hi, &low, &was_hi, &was_lo, tx, ty});
      }
    }
  }
}

TilePtr rounded_tile(const Tile &hi, const Tile &lo) {
  TilePtr out = clone_tile(hi);
  for (std::size_t i = 0; i < kTileBytes; ++i) {
    const unsigned v = (static_cast<unsigned>(hi.px[i]) << 8) | lo.px[i];
    out->px[i] = static_cast<std::uint8_t>((v + 128u) / 257u);
  }
  update_tile_bounds(*out);
  return out;
}

IRect round_raster(Raster &hi, const Raster &lo, ThreadPool &pool) {
  std::vector<std::pair<int, int>> todo;
  for (int ty = 0; ty < hi.tiles_y(); ++ty) {
    for (int tx = 0; tx < hi.tiles_x(); ++tx) {
      if (hi.tile(tx, ty) && lo.tile(tx, ty) && !hi.shares_tile(lo, tx, ty)) {
        todo.emplace_back(tx, ty);
      }
    }
  }
  std::vector<TilePtr> out(todo.size());
  pool.parallel_for(todo.size(), [&](std::size_t i) {
    out[i] = rounded_tile(*hi.tile(todo[i].first, todo[i].second), *lo.tile(todo[i].first, todo[i].second));
  });
  IRect changed;
  for (std::size_t i = 0; i < todo.size(); ++i) {
    hi.set_tile(todo[i].first, todo[i].second, out[i]);
    changed = unite(changed, hi.tile_rect(todo[i].first, todo[i].second));
  }
  return changed;
}

void convert_to_gray(OpContext &c) {
  const AdjustParams &mixer = grayscale_mixer();
  for (Layer &l : c.state.layers) {
    if (l.group || l.adjust) {
      continue;
    }
    const bool deep = c.state.depth == 16 && l.low.width() == l.raster.width() && l.low.height() == l.raster.height();
    const IRect changed =
        deep ? apply_adjustment_deep(l.raster, l.low, mixer, c.pool) : apply_adjustment(l.raster, mixer, c.pool);
    if (!changed.empty()) {
      add_rect(c, l.id, changed);
    }
    if (l.outside) {
      auto out = std::make_shared<Overflow>(*l.outside);
      if (deep && l.low_outside) {
        auto low = std::make_shared<Overflow>(*l.low_outside);
        apply_adjustment_deep(out->pixels, low->pixels, mixer, c.pool);
        l.low_outside = std::move(low);
      } else {
        apply_adjustment(out->pixels, mixer, c.pool);
      }
      l.outside = std::move(out);
    }
  }
}

void convert_to_indexed(OpContext &c, const Json &args) {
  const int colors = static_cast<int>(has_field(args, "colors") ? get_int_in(args, "colors", 2, 256) : 256);
  const std::string kind = get_string_or(args, "palette", "adaptive");
  const bool dither = get_string_or(args, "dither", "diffusion") == "diffusion";
  const IRect canvas = canvas_of(c.state);
  std::vector<std::uint8_t> comp(static_cast<std::size_t>(canvas.w) * static_cast<std::size_t>(canvas.h) * 4);
  composite_region(composite_layers(c.state), canvas, comp.data(), static_cast<std::size_t>(canvas.w) * 4, c.pool);
  std::vector<PaletteColor> palette;
  std::string error;
  if (!build_palette(comp.data(), comp.size() / 4, kind, colors, palette, error)) {
    fail(StatusCode::InvalidArgument, error);
  }
  PaletteLut lut = palette_lut(palette, c.pool);
  for (Layer &l : c.state.layers) {
    if (l.group || l.adjust) {
      continue;
    }
    const IRect changed = quantize_raster(l.raster, l.raster.canvas(), palette, lut, dither, c.pool);
    if (!changed.empty()) {
      add_rect(c, l.id, changed);
    }
    if (l.outside) {
      auto out = std::make_shared<Overflow>(*l.outside);
      quantize_raster(out->pixels, out->pixels.canvas(), palette, lut, dither, c.pool);
      l.outside = std::move(out);
    }
  }
  c.state.palette = std::move(palette);
  c.state.palette_lut = std::move(lut);
}

void bake_duotone(OpContext &c) {
  const AdjustParams &map = *c.state.duotone_map;
  for (Layer &l : c.state.layers) {
    if (l.group || l.adjust) {
      continue;
    }
    const IRect changed = apply_adjustment(l.raster, map, c.pool);
    if (!changed.empty()) {
      add_rect(c, l.id, changed);
    }
    if (l.outside) {
      auto out = std::make_shared<Overflow>(*l.outside);
      apply_adjustment(out->pixels, map, c.pool);
      l.outside = std::move(out);
    }
  }
}

void convert_to_bitmap(OpContext &c, const Json &args) {
  if (c.state.depth != 8 || !c.state.gray || !c.state.duotone.empty()) {
    fail(StatusCode::InvalidArgument, "only 8-bit Grayscale documents can be converted to Bitmap; convert to Grayscale first");
  }
  Layer *only = nullptr;
  for (Layer &l : c.state.layers) {
    if (only || l.group || l.adjust || l.text || l.shape || l.smart || l.fill_layer) {
      fail(StatusCode::InvalidArgument, "Bitmap mode has a single pixel layer; flatten the image first");
    }
    only = &l;
  }
  if (!only) {
    fail(StatusCode::InvalidArgument, "the document has no pixel layer to convert");
  }
  BitmapParams params;
  params.method = name_to_enum(get_string_or(args, "method", "diffusion"), kBitmapMethods, "method");
  if (params.method == BitmapMethod::Halftone) {
    params.frequency = get_number_in(args, "frequency", 1.0, 999.0);
    params.angle = has_field(args, "angle") ? get_number_in(args, "angle", -180.0, 180.0) : 45.0;
    params.shape = name_to_enum(get_string_or(args, "shape", "round"), kHalftoneShapes, "shape");
  }
  const IRect changed = bitmap_raster(only->raster, only->raster.canvas(), params, c.pool);
  if (!changed.empty()) {
    add_rect(c, only->id, changed);
  }
  only->outside = nullptr;
  c.state.bitmap = true;
}

void set_duotone(OpContext &c, const Json &args) {
  if (c.state.depth != 8 || (has_field(args, "depth") && get_int(args, "depth") != 8)) {
    fail(StatusCode::InvalidArgument, "Duotone needs 8 bits per channel; convert to 8 bits first");
  }
  if (!c.state.gray) {
    fail(StatusCode::InvalidArgument, "only Grayscale documents can be converted to Duotone; convert to Grayscale first");
  }
  c.state.duotone = parse_duotone_inks(require_field(args, "inks"), "inks");
  c.state.duotone_map = duotone_map(c.state.duotone);
}

void op_image_mode(OpContext &c, const Json &, const Json &args) {
  if (!has_field(args, "color") && !has_field(args, "depth")) {
    fail(StatusCode::InvalidArgument, "image.mode needs depth and/or color");
  }
  if (has_field(args, "color")) {
    const std::string color = get_string(args, "color");
    if (color != "rgb" && color != "gray" && color != "indexed" && color != "duotone" && color != "bitmap") {
      fail(StatusCode::InvalidArgument, "color must be \"rgb\", \"gray\", \"indexed\", \"duotone\" or \"bitmap\"");
    }
    if (c.state.bitmap) {
      if (color != "gray" && color != "bitmap") {
        fail(StatusCode::InvalidArgument, "a Bitmap document converts to Grayscale only; convert to Grayscale first");
      }
      if (color == "gray") {
        c.state.bitmap = false;
        return;
      }
    }
    if (color == "bitmap") {
      convert_to_bitmap(c, args);
      return;
    }
    if (color == "duotone") {
      set_duotone(c, args);
      return;
    }
    if (!c.state.duotone.empty()) {
      if (color == "rgb") {
        bake_duotone(c);
        c.state.gray = false;
      }
      c.state.duotone.clear();
      c.state.duotone_map = nullptr;
      if (color != "indexed") {
        return;
      }
    }
    if (color == "indexed") {
      if (c.state.depth != 8 || (has_field(args, "depth") && get_int(args, "depth") != 8)) {
        fail(StatusCode::InvalidArgument, "Indexed Color needs 8 bits per channel; convert to 8 bits first");
      }
      if (c.state.gray) {
        fail(StatusCode::InvalidArgument, "convert to RGB Color before Indexed Color");
      }
      convert_to_indexed(c, args);
      return;
    }
    if (!c.state.palette.empty()) {
      c.state.palette.clear();
      c.state.palette_lut = nullptr;
      if (color == "rgb") {
        return;
      }
    }
    const bool gray = color == "gray";
    if (gray == c.state.gray) {
      c.warnings.push_back(c.prefix + "the document is already in " + (gray ? "Grayscale" : "RGB Color") + " mode");
    } else {
      if (gray) {
        convert_to_gray(c);
      }
      c.state.gray = gray;
    }
  }
  if (!has_field(args, "depth")) {
    return;
  }
  const std::int64_t depth = get_int(args, "depth");
  if (depth == 16 && (!c.state.duotone.empty() || c.state.bitmap)) {
    fail(StatusCode::InvalidArgument, "a Duotone document is 8 bits per channel; convert to Grayscale first");
  }
  if (depth == 16 && !c.state.palette.empty()) {
    fail(StatusCode::InvalidArgument, "an Indexed Color document is 8 bits per channel; convert to RGB Color first");
  }
  if (depth != 8 && depth != 16) {
    fail(StatusCode::Unsupported, "depth must be 8 or 16 bits per channel");
  }
  if (depth == c.state.depth) {
    c.warnings.push_back(c.prefix + "the document is already " + std::to_string(depth) + " bits per channel");
    return;
  }
  for (Layer &l : c.state.layers) {
    if (depth == 16) {
      l.low = l.raster;
      l.low_outside = l.outside;
      continue;
    }
    if (l.low.width() == l.raster.width() && l.low.height() == l.raster.height()) {
      const IRect changed = round_raster(l.raster, l.low, c.pool);
      if (!changed.empty()) {
        add_rect(c, l.id, changed);
      }
      if (l.outside && l.low_outside && same_frame(l.outside, l.low_outside)) {
        auto rounded = std::make_shared<Overflow>(*l.outside);
        round_raster(rounded->pixels, l.low_outside->pixels, c.pool);
        l.outside = std::move(rounded);
      }
    }
    l.low = Raster();
    l.low_outside = nullptr;
  }
  c.state.depth = static_cast<int>(depth);
}

}

bool low_twin_op(const Json &op) {
  const std::string name = op.value("op", "");
  if (name == "layer.translate" || name == "canvas.resize" || name == "canvas.crop" || name == "canvas.trim" ||
      name == "canvas.reveal_all") {
    return true;
  }
  if (name == "image.rotate") {
    const Json &args = op.contains("args") ? op.at("args") : Json::object();
    return args.is_object() && args.value("rotation", "") != "arbitrary";
  }
  return false;
}

LowTwin run_low_twin(OpContext &c, const Json &op, void (*apply)(OpContext &, const Json &)) {
  DocState shadow = c.state;
  for (Layer &l : shadow.layers) {
    l.raster = l.low;
    l.outside = l.low_outside;
  }
  PixelRects rects;
  PixelRects mask_rects;
  TouchedSet touched;
  std::vector<std::string> warnings;
  std::uint64_t ids = c.next_layer_id;
  OpContext s{c.doc, shadow, rects, mask_rects, touched, warnings, c.binaries, ids, c.pool, c.typeset, c.prefix};
  const std::string name = op.value("op", "");
  const Json &args = op.contains("args") && op.at("args").is_object() ? op.at("args") : Json::object();
  if (name == "canvas.trim") {
    trim_canvas(s, args, c.state);
  } else if (name == "canvas.reveal_all") {
    reveal_canvas(s, args, c.state);
  } else {
    apply(s, op);
  }
  LowTwin out;
  for (Layer &l : shadow.layers) {
    out.emplace(l.id, std::make_pair(std::move(l.raster), std::move(l.outside)));
  }
  return out;
}

void install_low_twin(DocState &state, LowTwin &twin) {
  for (Layer &l : state.layers) {
    auto it = twin.find(l.id);
    if (it == twin.end()) {
      continue;
    }
    l.low = std::move(it->second.first);
    l.low_outside = std::move(it->second.second);
  }
}

void keep_bitmap(DocState &state, const PixelRects &rects, ThreadPool &pool) {
  BitmapParams params;
  params.method = BitmapMethod::Threshold;
  for (const auto &kv : rects) {
    for (Layer &l : state.layers) {
      if (l.id == kv.first && !l.group && !l.adjust) {
        bitmap_raster(l.raster, kv.second, params, pool);
      }
    }
  }
}

void keep_indexed_layers(DocState &state, const PixelRects &rects, ThreadPool &pool) {
  for (const auto &kv : rects) {
    for (Layer &l : state.layers) {
      if (l.id == kv.first && !l.group && !l.adjust) {
        quantize_raster(l.raster, kv.second, state.palette, state.palette_lut, false, pool);
      }
    }
  }
}

void keep_gray(DocState &state, const PixelRects &rects, ThreadPool &pool) {
  for (const auto &kv : rects) {
    Layer *layer = nullptr;
    for (Layer &l : state.layers) {
      if (l.id == kv.first) {
        layer = &l;
        break;
      }
    }
    if (!layer || layer->group || layer->adjust) {
      continue;
    }
    Raster &hi = layer->raster;
    const bool deep = state.depth == 16 && layer->low.width() == hi.width() && layer->low.height() == hi.height();
    const IRect rect = intersect(kv.second, IRect{0, 0, hi.width(), hi.height()});
    if (rect.empty()) {
      continue;
    }
    std::vector<std::pair<int, int>> tiles;
    for (int ty = rect.y / kTileSize; ty <= (rect.bottom() - 1) / kTileSize; ++ty) {
      for (int tx = rect.x / kTileSize; tx <= (rect.right() - 1) / kTileSize; ++tx) {
        if (hi.tile(tx, ty)) {
          tiles.emplace_back(tx, ty);
        }
      }
    }
    pool.parallel_for(tiles.size(), [&](std::size_t i) {
      const int tx = tiles[i].first;
      const int ty = tiles[i].second;
      const IRect t = intersect(rect, IRect{tx * kTileSize, ty * kTileSize, kTileSize, kTileSize});
      Tile &h = hi.writable(tx, ty);
      Tile *l = deep && layer->low.tile(tx, ty) ? &layer->low.writable(tx, ty) : nullptr;
      for (int y = t.y; y < t.bottom(); ++y) {
        for (int x = t.x; x < t.right(); ++x) {
          const std::size_t o = static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
                                static_cast<std::size_t>(x - tx * kTileSize) * 4;
          std::uint8_t *p = h.px + o;
          if (p[0] == p[1] && p[1] == p[2] && (!l || (l->px[o] == l->px[o + 1] && l->px[o + 1] == l->px[o + 2]))) {
            continue;
          }
          if (l) {
            std::uint8_t *q = l->px + o;
            const unsigned v =
                (30u * (p[0] * 256u + q[0]) + 59u * (p[1] * 256u + q[1]) + 11u * (p[2] * 256u + q[2]) + 50u) / 100u;
            p[0] = p[1] = p[2] = static_cast<std::uint8_t>(v >> 8);
            q[0] = q[1] = q[2] = static_cast<std::uint8_t>(v & 255u);
          } else {
            p[0] = p[1] = p[2] = static_cast<std::uint8_t>((30u * p[0] + 59u * p[1] + 11u * p[2] + 50u) / 100u);
          }
        }
      }
      if (l) {
        finish_pair(hi, layer->low, tx, ty);
      } else {
        hi.finish(tx, ty);
      }
    });
  }
}

void keep_components(const DocState &before, DocState &state, const PixelRects &rects, int channel, ThreadPool &pool) {
  for (const auto &kv : rects) {
    Layer *layer = nullptr;
    for (Layer &l : state.layers) {
      if (l.id == kv.first) {
        layer = &l;
        break;
      }
    }
    const Layer *old = nullptr;
    for (const Layer &l : before.layers) {
      if (l.id == kv.first) {
        old = &l;
        break;
      }
    }
    if (!layer || !old || layer->group || layer->adjust || old->group || old->adjust) {
      continue;
    }
    Raster &hi = layer->raster;
    const Raster &was = old->raster;
    if (was.width() != hi.width() || was.height() != hi.height()) {
      continue;
    }
    const bool deep = state.depth == 16 && layer->low.width() == hi.width() && old->low.width() == hi.width();
    const IRect rect = intersect(kv.second, IRect{0, 0, hi.width(), hi.height()});
    if (rect.empty()) {
      continue;
    }
    std::vector<std::pair<int, int>> tiles;
    for (int ty = rect.y / kTileSize; ty <= (rect.bottom() - 1) / kTileSize; ++ty) {
      for (int tx = rect.x / kTileSize; tx <= (rect.right() - 1) / kTileSize; ++tx) {
        if (hi.tile(tx, ty) || was.tile(tx, ty)) {
          tiles.emplace_back(tx, ty);
        }
      }
    }
    pool.parallel_for(tiles.size(), [&](std::size_t i) {
      const int tx = tiles[i].first;
      const int ty = tiles[i].second;
      const IRect t = intersect(rect, IRect{tx * kTileSize, ty * kTileSize, kTileSize, kTileSize});
      const Tile *b = was.tile(tx, ty);
      Tile &h = hi.writable(tx, ty);
      const Tile *bl = deep ? old->low.tile(tx, ty) : nullptr;
      Tile *l = nullptr;
      if (deep && (layer->low.tile(tx, ty) || bl)) {
        if (!layer->low.tile(tx, ty)) {
          layer->low.set_tile(tx, ty, clone_tile(h));
        }
        l = &layer->low.writable(tx, ty);
      }
      for (int y = t.y; y < t.bottom(); ++y) {
        for (int x = t.x; x < t.right(); ++x) {
          const std::size_t o = static_cast<std::size_t>(y - ty * kTileSize) * kTileStride +
                                static_cast<std::size_t>(x - tx * kTileSize) * 4;
          for (int k = 0; k < 4; ++k) {
            if (k == channel) {
              continue;
            }
            h.px[o + k] = b ? b->px[o + k] : 0;
            if (l) {
              l->px[o + k] = bl ? bl->px[o + k] : b ? b->px[o + k] : 0;
            }
          }
        }
      }
      if (l) {
        finish_pair(hi, layer->low, tx, ty);
      } else {
        hi.finish(tx, ty);
      }
    });
  }
}

std::size_t reconcile_low(const DocState &before, DocState &after, ThreadPool &pool) {
  std::unordered_map<std::string, const Layer *> old;
  for (const Layer &l : before.layers) {
    old.emplace(l.id, &l);
  }
  std::vector<LowJob> jobs;
  std::size_t rebuilt = 0;
  for (Layer &l : after.layers) {
    auto it = old.find(l.id);
    const Layer *prev = it == old.end() ? nullptr : it->second;
    const bool sized = l.low.width() == l.raster.width() && l.low.height() == l.raster.height();
    const bool comparable = sized && prev && prev->raster.width() == l.raster.width() &&
                            prev->raster.height() == l.raster.height() && prev->low.width() == l.low.width() &&
                            prev->low.height() == l.low.height();
    if (!comparable) {
      if (!sized) {
        rebuilt += prev && l.raster.width() > 0 ? 1 : 0;
        l.low = l.raster;
      }
    } else {
      queue_low_jobs(l.raster, l.low, prev->raster, prev->low, jobs);
    }
    const bool outside_moved = !prev || l.outside != prev->outside;
    const bool low_outside_kept = prev && l.low_outside == prev->low_outside;
    if (outside_moved && low_outside_kept && l.outside && same_frame(l.outside, prev->outside) &&
        same_frame(prev->outside, prev->low_outside)) {
      auto low = std::make_shared<Overflow>(*prev->low_outside);
      queue_low_jobs(l.outside->pixels, low->pixels, prev->outside->pixels, prev->low_outside->pixels, jobs);
      l.low_outside = std::move(low);
    } else if (!same_frame(l.outside, l.low_outside) || (outside_moved && low_outside_kept)) {
      l.low_outside = l.outside;
    }
  }
  std::vector<TilePtr> out(jobs.size());
  pool.parallel_for(jobs.size(), [&](std::size_t i) {
    const LowJob &j = jobs[i];
    out[i] = reconciled_low(j.was_hi->tile_ptr(j.tx, j.ty), j.was_lo->tile_ptr(j.tx, j.ty), j.hi->tile_ptr(j.tx, j.ty));
  });
  std::size_t narrowed = rebuilt;
  for (std::size_t i = 0; i < jobs.size(); ++i) {
    narrowed += out[i] != jobs[i].was_lo->tile_ptr(jobs[i].tx, jobs[i].ty) ? 1 : 0;
    jobs[i].low->set_tile(jobs[i].tx, jobs[i].ty, std::move(out[i]));
  }
  return narrowed;
}

void add_deep_ops(OpTable &table) {
  table.insert(table.end(), {
      {"image.mode", op_image_mode, {"angle", "color", "colors", "depth", "dither", "frequency", "inks", "method",
          "palette", "shape"}, no_binary},
  });
}

}

}
