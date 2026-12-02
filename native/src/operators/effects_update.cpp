#include "editor/operators/layer_style.hpp"

#include "effects_internal.hpp"

#include "editor/operators/layer_mask.hpp"
#include "editor/operators/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace editor {

namespace {

using namespace effects_detail;

struct Channel {
  unsigned bit;
  bool LayerEffects::*has;
  Raster LayerEffects::*raster;
};

const Channel kChannels[] = {
    {kShadow, &LayerEffects::has_shadow, &LayerEffects::shadow},
    {kStroke, &LayerEffects::has_stroke, &LayerEffects::stroke},
    {kGradient, &LayerEffects::has_gradient_fill, &LayerEffects::gradient_fill},
    {kColor, &LayerEffects::has_color_fill, &LayerEffects::color_fill},
    {kPattern, &LayerEffects::has_pattern_fill, &LayerEffects::pattern_fill},
    {kGlow, &LayerEffects::has_glow, &LayerEffects::glow},
    {kInner, &LayerEffects::has_inner, &LayerEffects::inner},
    {kInnerGlow, &LayerEffects::has_inner_glow, &LayerEffects::inner_glow},
    {kSatin, &LayerEffects::has_satin, &LayerEffects::satin},
    {kBevel, &LayerEffects::has_bevel, &LayerEffects::bevel_highlight},
    {kBevel, &LayerEffects::has_bevel, &LayerEffects::bevel_shadow},
};

constexpr unsigned kRegionBound = kShadow | kGlow | kInner | kInnerGlow | kSatin | kBevel;

unsigned present(const LayerStyle &s, const IRect &bounds) {
  unsigned bits = 0;
  bits |= s.gradient.enabled ? kGradient : 0u;
  bits |= s.overlay.enabled ? kColor : 0u;
  bits |= s.pattern_overlay.enabled && s.pattern_overlay.pattern ? kPattern : 0u;
  if (bounds.empty()) {
    return bits;
  }
  bits |= s.shadow.enabled ? kShadow : 0u;
  bits |= s.stroke.enabled ? kStroke : 0u;
  bits |= s.glow.enabled ? kGlow : 0u;
  bits |= s.inner.enabled ? kInner : 0u;
  bits |= s.inner_glow.enabled ? kInnerGlow : 0u;
  bits |= s.satin.enabled ? kSatin : 0u;
  bits |= s.bevel.enabled ? kBevel : 0u;
  return bits;
}

bool same_cast(const StrokeEffect &a, const StrokeEffect &b) {
  return a.enabled == b.enabled && (!a.enabled || (a.size == b.size && a.position == b.position));
}

bool same_stops(const GradientOverlay &a, const GradientOverlay &b) {
  if (a.stops.size() != b.stops.size() || a.alpha_stops.size() != b.alpha_stops.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.stops.size(); ++i) {
    const GradientColorStop &p = a.stops[i];
    const GradientColorStop &q = b.stops[i];
    if (p.at != q.at || p.mid != q.mid || p.color != q.color) {
      return false;
    }
  }
  for (std::size_t i = 0; i < a.alpha_stops.size(); ++i) {
    const GradientAlphaStop &p = a.alpha_stops[i];
    const GradientAlphaStop &q = b.alpha_stops[i];
    if (p.at != q.at || p.mid != q.mid || p.opacity != q.opacity) {
      return false;
    }
  }
  return true;
}

bool same_gradient(const GradientOverlay &a, const GradientOverlay &b) {
  return a.from == b.from && a.to == b.to && a.from_alpha == b.from_alpha && a.to_alpha == b.to_alpha &&
         a.style == b.style && a.angle == b.angle && a.scale == b.scale && a.reverse == b.reverse &&
         a.interpolation == b.interpolation && same_stops(a, b);
}

template <class E> bool same_shape(const E &a, const E &b) {
  return a.contour == b.contour && a.anti_aliased == b.anti_aliased && a.noise == b.noise;
}

template <class G> bool same_glow_fill(const G &a, const G &b) {
  return a.range == b.range && a.gradient_fill == b.gradient_fill &&
         (!a.gradient_fill || (a.jitter == b.jitter && same_gradient(a.gradient, b.gradient)));
}

bool same_pixels(unsigned bit, const LayerStyle &a, const LayerStyle &b) {
  switch (bit) {
  case kShadow:
    return same_cast(a.stroke, b.stroke) && a.shadow.color == b.shadow.color && a.shadow.angle == b.shadow.angle &&
           a.shadow.distance == b.shadow.distance && a.shadow.spread == b.shadow.spread &&
           a.shadow.size == b.shadow.size && same_shape(a.shadow, b.shadow);
  case kStroke:
    return a.stroke.size == b.stroke.size && a.stroke.position == b.stroke.position &&
           a.stroke.color == b.stroke.color && a.stroke.fill == b.stroke.fill &&
           (a.stroke.fill != StrokeFill::Gradient || same_gradient(a.stroke.gradient, b.stroke.gradient)) &&
           (a.stroke.fill != StrokeFill::Pattern ||
            (a.stroke.pattern.pattern == b.stroke.pattern.pattern && a.stroke.pattern.scale == b.stroke.pattern.scale));
  case kGradient:
    return same_gradient(a.gradient, b.gradient);
  case kColor:
    return a.overlay.color == b.overlay.color;
  case kPattern:
    return a.pattern_overlay.pattern == b.pattern_overlay.pattern && a.pattern_overlay.scale == b.pattern_overlay.scale;
  case kGlow:
    return same_cast(a.stroke, b.stroke) && a.glow.color == b.glow.color && a.glow.spread == b.glow.spread &&
           a.glow.size == b.glow.size && same_shape(a.glow, b.glow) && same_glow_fill(a.glow, b.glow);
  case kInner:
    return a.inner.color == b.inner.color && a.inner.angle == b.inner.angle && a.inner.distance == b.inner.distance &&
           a.inner.choke == b.inner.choke && a.inner.size == b.inner.size && same_shape(a.inner, b.inner);
  case kInnerGlow:
    return a.inner_glow.color == b.inner_glow.color && a.inner_glow.source == b.inner_glow.source &&
           a.inner_glow.choke == b.inner_glow.choke && a.inner_glow.size == b.inner_glow.size &&
           same_shape(a.inner_glow, b.inner_glow) && same_glow_fill(a.inner_glow, b.inner_glow);
  case kSatin:
    return a.satin.color == b.satin.color && a.satin.angle == b.satin.angle && a.satin.distance == b.satin.distance &&
           a.satin.size == b.satin.size && a.satin.invert == b.satin.invert && a.satin.contour == b.satin.contour &&
           a.satin.anti_aliased == b.satin.anti_aliased;
  case kBevel:
    return a.bevel.style == b.bevel.style && a.bevel.technique == b.bevel.technique && a.bevel.depth == b.bevel.depth && a.bevel.up == b.bevel.up &&
           a.bevel.size == b.bevel.size && a.bevel.soften == b.bevel.soften && a.bevel.angle == b.bevel.angle &&
           a.bevel.altitude == b.bevel.altitude && a.bevel.highlight_color == b.bevel.highlight_color &&
           a.bevel.shadow_color == b.bevel.shadow_color && a.bevel.gloss == b.bevel.gloss &&
           a.bevel.gloss_anti_aliased == b.bevel.gloss_anti_aliased &&
           a.bevel.contour_enabled == b.bevel.contour_enabled && a.bevel.contour == b.bevel.contour &&
           a.bevel.contour_anti_aliased == b.bevel.contour_anti_aliased &&
           a.bevel.texture_enabled == b.bevel.texture_enabled &&
           (!a.bevel.texture_enabled ||
            (a.bevel.texture.pattern == b.bevel.texture.pattern && a.bevel.texture.scale == b.bevel.texture.scale &&
             a.bevel.texture_depth == b.bevel.texture_depth && a.bevel.texture_invert == b.bevel.texture_invert &&
             a.bevel.texture_link == b.bevel.texture_link));
  default:
    return false;
  }
}

int blur_of(int size, int choke) { return size - choke >= 1 ? blur_reach((size - choke) / 3.0) : 0; }

int choke_reach(int choke) { return choke > 0 ? choke + 2 : 0; }

int reach(unsigned bit, const LayerStyle &s) {
  const int cast = s.stroke.enabled ? std::max(s.stroke.size, 0) + 2 : 0;
  switch (bit) {
  case kStroke:
    return cast;
  case kShadow: {
    const int choke = static_cast<int>(std::lround(s.shadow.size * s.shadow.spread / 100.0));
    return std::abs(s.shadow.distance) + cast + choke_reach(choke) + blur_of(s.shadow.size, choke);
  }
  case kGlow: {
    const int choke = static_cast<int>(std::lround(s.glow.size * s.glow.spread / 100.0));
    return cast + choke_reach(choke) + blur_of(s.glow.size, choke);
  }
  case kInner: {
    const int choke = static_cast<int>(std::lround(s.inner.size * s.inner.choke / 100.0));
    return std::abs(s.inner.distance) + choke_reach(choke) + blur_of(s.inner.size, choke);
  }
  case kInnerGlow: {
    const int choke = static_cast<int>(std::lround(s.inner_glow.size * s.inner_glow.choke / 100.0));
    return choke_reach(choke) + blur_of(s.inner_glow.size, choke);
  }
  case kSatin:
    return std::abs(s.satin.distance) + blur_of(s.satin.size, 0);
  case kBevel: {
    const float size = static_cast<float>(std::max(s.bevel.size, 1));
    const double sigma = bevel_sigma(s.bevel);
    const double dir = bevel_direction_sigma(s.bevel);
    return static_cast<int>(size) + 3 + (sigma >= 0.5 ? blur_reach(sigma) : 0) + (dir > 0.0 ? blur_reach(dir) + 1 : 0);
  }
  default:
    return 0;
  }
}

std::vector<std::uint8_t> dilate(const std::vector<std::uint8_t> &on, int tw, int th, int k) {
  if (k <= 0) {
    return on;
  }
  std::vector<std::uint8_t> rows(on.size(), 0);
  for (int y = 0; y < th; ++y) {
    for (int x = 0; x < tw; ++x) {
      for (int d = std::max(0, x - k); d <= std::min(tw - 1, x + k) && !rows[static_cast<std::size_t>(y * tw + x)];
           ++d) {
        rows[static_cast<std::size_t>(y * tw + x)] = on[static_cast<std::size_t>(y * tw + d)];
      }
    }
  }
  std::vector<std::uint8_t> out(on.size(), 0);
  for (int y = 0; y < th; ++y) {
    for (int x = 0; x < tw; ++x) {
      for (int d = std::max(0, y - k); d <= std::min(th - 1, y + k) && !out[static_cast<std::size_t>(y * tw + x)];
           ++d) {
        out[static_cast<std::size_t>(y * tw + x)] = rows[static_cast<std::size_t>(d * tw + x)];
      }
    }
  }
  return out;
}

IRect tile_box(const std::vector<std::uint8_t> &on, int tw, int th) {
  int x0 = tw;
  int y0 = th;
  int x1 = -1;
  int y1 = -1;
  for (int y = 0; y < th; ++y) {
    for (int x = 0; x < tw; ++x) {
      if (on[static_cast<std::size_t>(y * tw + x)]) {
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
      }
    }
  }
  return x1 < 0 ? IRect{} : IRect{x0, y0, x1 - x0 + 1, y1 - y0 + 1};
}

bool same_tile(const TilePtr &a, const TilePtr &b) {
  if (a == b) {
    return true;
  }
  if (!a || !b) {
    return false;
  }
  return a->bounds == b->bounds && std::memcmp(a->px, b->px, kTileBytes) == 0;
}

}

LayerEffects::Source effects_source(const Raster &pixels, const LayerMask *mask, std::uint64_t style_version) {
  LayerEffects::Source s;
  s.tiles.reserve(static_cast<std::size_t>(pixels.tiles_x()) * static_cast<std::size_t>(pixels.tiles_y()));
  for (int ty = 0; ty < pixels.tiles_y(); ++ty) {
    for (int tx = 0; tx < pixels.tiles_x(); ++tx) {
      s.tiles.push_back(pixels.tile_ptr(tx, ty));
    }
  }
  if (mask) {
    s.mask = mask->grid;
    s.mask_value = mask->value;
    s.mask_enabled = mask->enabled;
  }
  s.style_version = style_version;
  s.width = pixels.width();
  s.height = pixels.height();
  return s;
}

namespace {

std::shared_ptr<const LayerEffects> update_one(const std::shared_ptr<const LayerEffects> &old, const Raster &pixels,
                                               const LayerMask *mask, const LayerStyle &style,
                                               LayerEffects::Source source, ThreadPool &pool, EffectsUpdate *info) {
  EffectsUpdate scratch;
  EffectsUpdate &out = info ? *info : scratch;
  out = EffectsUpdate{};
  const int width = pixels.width();
  const int height = pixels.height();
  const IRect bounds = pixels.bounds();
  const unsigned now = present(style, bounds);
  auto full = [&]() {
    out.kind = EffectsUpdate::Kind::Full;
    out.rebuilt = now;
    return std::shared_ptr<const LayerEffects>(render_one(pixels, mask, style, std::move(source), pool));
  };
  const int tw = pixels.tiles_x();
  const int th = pixels.tiles_y();
  const std::size_t count = static_cast<std::size_t>(tw) * static_cast<std::size_t>(th);
  if (!old) {
    return full();
  }
  const LayerEffects::Source &was = old->source;
  if (was.width != width || was.height != height || source.width != width || source.height != height ||
      was.tiles.size() != count || source.tiles.size() != count || old->bounds != bounds ||
      was.mask_enabled != source.mask_enabled) {
    return full();
  }
  std::vector<std::uint8_t> changed(count, 0);
  for (std::size_t i = 0; i < count; ++i) {
    changed[i] = was.tiles[i] != source.tiles[i] ? 1 : 0;
  }
  if (source.mask_enabled && was.mask != source.mask) {
    if (!was.mask || !source.mask || was.mask_value != source.mask_value || was.mask->tiles_x() != tw ||
        was.mask->tiles_y() != th || source.mask->tiles_x() != tw || source.mask->tiles_y() != th) {
      return full();
    }
    for (int ty = 0; ty < th; ++ty) {
      for (int tx = 0; tx < tw; ++tx) {
        if (was.mask->tile_ptr(tx, ty) != source.mask->tile_ptr(tx, ty)) {
          changed[static_cast<std::size_t>(ty * tw + tx)] = 1;
        }
      }
    }
  } else if (source.mask_enabled && was.mask_value != source.mask_value) {
    return full();
  }
  const unsigned before = present(old->style, bounds);
  const IRect region = bounds.empty() ? IRect{} : effect_region(bounds, style, width, height);
  const IRect old_region = bounds.empty() ? IRect{} : effect_region(bounds, old->style, width, height);
  unsigned rebuild = 0;
  for (const Channel &c : kChannels) {
    if ((now & c.bit) && (!(before & c.bit) || !same_pixels(c.bit, old->style, style) ||
                          ((c.bit & kRegionBound) && region != old_region))) {
      rebuild |= c.bit;
    }
  }
  if (rebuild == now && now != 0) {
    return full();
  }
  const int changed_tiles = static_cast<int>(std::count(changed.begin(), changed.end(), 1));
  const unsigned windowed = changed_tiles > 0 ? now & ~rebuild : 0u;
  auto fx = std::make_shared<LayerEffects>(*old);
  fx->source = std::move(source);
  fx->style = style;
  for (const Channel &c : kChannels) {
    if (!(now & c.bit) || (rebuild & c.bit)) {
      fx.get()->*c.has = false;
      fx.get()->*c.raster = Raster();
    }
  }
  if (rebuild & kOverlays) {
    render_overlays(pixels, mask, style, rebuild & kOverlays, IRect{0, 0, tw, th}, *fx, pool);
  }
  if (rebuild & kPlanes) {
    render_planes(pixels, mask, style, region, rebuild & kPlanes, *fx, pool);
  }
  out.kind = rebuild || windowed ? EffectsUpdate::Kind::Partial : EffectsUpdate::Kind::Reused;
  out.changed_tiles = changed_tiles;
  out.rebuilt = rebuild;
  out.windowed = windowed;
  if (!windowed) {
    return fx;
  }
  LayerEffects fresh;
  if (windowed & kOverlays) {
    render_overlays(pixels, mask, style, windowed & kOverlays, tile_box(changed, tw, th), fresh, pool);
  }
  if (windowed & kPlanes) {
    int widest = 0;
    for (const Channel &c : kChannels) {
      if (windowed & kPlanes & c.bit) {
        widest = std::max(widest, reach(c.bit, style));
      }
    }
    const IRect tiles = tile_box(dilate(changed, tw, th, (widest + kTileSize - 1) / kTileSize), tw, th);
    const IRect outer = intersect(IRect{tiles.x * kTileSize, tiles.y * kTileSize, tiles.w * kTileSize,
                                        tiles.h * kTileSize},
                                  IRect{0, 0, width, height});
    const IRect window =
        intersect(IRect{outer.x - widest, outer.y - widest, outer.w + 2 * widest, outer.h + 2 * widest}, region);
    out.window = window;
    if (!window.empty()) {
      render_planes(pixels, mask, style, window, windowed & kPlanes, fresh, pool);
    }
  }
  for (const Channel &c : kChannels) {
    if (!(windowed & c.bit)) {
      continue;
    }
    const std::vector<std::uint8_t> area = dilate(changed, tw, th, (reach(c.bit, style) + kTileSize - 1) / kTileSize);
    Raster &target = fx.get()->*c.raster;
    const bool made = fresh.*c.has;
    const Raster &source_raster = fresh.*c.raster;
    std::vector<TilePtr> picked(count);
    pool.parallel_for(count, [&](std::size_t i) {
      if (!area[i]) {
        return;
      }
      const int tx = static_cast<int>(i % static_cast<std::size_t>(tw));
      const int ty = static_cast<int>(i / static_cast<std::size_t>(tw));
      TilePtr next = made ? source_raster.tile_ptr(tx, ty) : nullptr;
      picked[i] = same_tile(target.tile_ptr(tx, ty), next) ? target.tile_ptr(tx, ty) : std::move(next);
    });
    for (std::size_t i = 0; i < count; ++i) {
      if (area[i]) {
        target.set_tile(static_cast<int>(i % static_cast<std::size_t>(tw)),
                        static_cast<int>(i / static_cast<std::size_t>(tw)), std::move(picked[i]));
      }
    }
  }
  return fx;
}

}

std::shared_ptr<const LayerEffects> update_effects(const std::shared_ptr<const LayerEffects> &old, const Raster &pixels,
                                                   const LayerMask *mask, const LayerStyle &style,
                                                   LayerEffects::Source source, ThreadPool &pool,
                                                   EffectsUpdate *info) {
  if (!style.has_instances() && (!old || old->more.empty())) {
    return update_one(old, pixels, mask, style, std::move(source), pool, info);
  }
  const std::vector<LayerStyle> subs = instance_styles(style);
  std::shared_ptr<const LayerEffects> primary = update_one(old, pixels, mask, style, source, pool, info);
  auto out = std::make_shared<LayerEffects>(*primary);
  out->more.clear();
  for (std::size_t i = 0; i < subs.size(); ++i) {
    const std::shared_ptr<const LayerEffects> prev = old && i < old->more.size() ? old->more[i] : nullptr;
    out->more.push_back(update_one(prev, pixels, mask, subs[i], source, pool, nullptr));
  }
  return out;
}

}
