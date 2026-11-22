#include "editor/fill_layer.hpp"

#include "editor/raster_ops.hpp"
#include "editor/thread_pool.hpp"

namespace editor {

namespace {

std::array<std::uint8_t, 3> rgb_of(const Json &spec, const char *key, std::array<std::uint8_t, 3> fallback) {
  if (!has_field(spec, key)) {
    return fallback;
  }
  const Rgba8 c = parse_color(spec[key], 3, key);
  return {c[0], c[1], c[2]};
}

Json rgb_json(const std::array<std::uint8_t, 3> &c) { return Json::array({c[0], c[1], c[2]}); }

}

FillLayerSpec parse_fill_layer(const Json &spec) {
  if (!spec.is_object()) {
    fail(StatusCode::InvalidArgument, "fill: must be an object");
  }
  FillLayerSpec out;
  const std::string kind = get_string(spec, "kind");
  if (kind == "solid") {
    out.kind = FillLayerKind::Solid;
    out.color = rgb_of(spec, "color", out.color);
    return out;
  }
  if (kind != "gradient") {
    fail(StatusCode::InvalidArgument, "fill.kind: must be solid or gradient");
  }
  out.kind = FillLayerKind::Gradient;
  GradientOverlay &g = out.gradient;
  g.from = rgb_of(spec, "from", g.from);
  g.to = rgb_of(spec, "to", g.to);
  const std::string style = get_string_or(spec, "style", "linear");
  if (style != "linear" && style != "radial") {
    fail(StatusCode::InvalidArgument, "fill.style: must be linear or radial");
  }
  g.style = style == "linear" ? GradientStyle::Linear : GradientStyle::Radial;
  g.angle = has_field(spec, "angle") ? get_number(spec, "angle") : g.angle;
  if (g.angle < -180.0 || g.angle > 360.0) {
    fail(StatusCode::InvalidArgument, "fill.angle: must be in [-180, 360]");
  }
  g.scale = static_cast<int>(has_field(spec, "scale") ? get_int_in(spec, "scale", 10, 150) : g.scale);
  g.reverse = get_bool_or(spec, "reverse", false);
  return out;
}

Json fill_layer_json(const FillLayerSpec &spec) {
  if (spec.kind == FillLayerKind::Solid) {
    return Json{{"kind", "solid"}, {"color", rgb_json(spec.color)}};
  }
  const GradientOverlay &g = spec.gradient;
  return Json{{"kind", "gradient"},   {"from", rgb_json(g.from)},
              {"to", rgb_json(g.to)}, {"style", g.style == GradientStyle::Linear ? "linear" : "radial"},
              {"angle", g.angle},     {"scale", g.scale},
              {"reverse", g.reverse}};
}

Raster render_fill_layer(const FillLayerSpec &spec, int width, int height, ThreadPool &pool) {
  Raster out(width, height);
  if (spec.kind == FillLayerKind::Solid) {
    fill_raw(out, Rgba8{spec.color[0], spec.color[1], spec.color[2], 255});
    return out;
  }
  // The gradient spans the canvas (Photoshop's Gradient Fill aligned with the layer,
  // which covers the canvas); same formula as Gradient Overlay.
  const IRect canvas{0, 0, width, height};
  const GradientLine line = gradient_line(spec.gradient, canvas);
  const std::size_t count = static_cast<std::size_t>(out.tiles_x()) * static_cast<std::size_t>(out.tiles_y());
  std::vector<TilePtr> tiles(count);
  pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(out.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(out.tiles_x()));
    const IRect r = out.tile_rect(tx, ty);
    TilePtr tile = make_zero_tile();
    for (int y = r.y; y < r.bottom(); ++y) {
      std::uint8_t *row = tile->px + static_cast<std::size_t>(y - ty * kTileSize) * kTileStride;
      for (int x = r.x; x < r.right(); ++x) {
        const double t = gradient_at(line, x + 0.5, y + 0.5);
        std::uint8_t *p = row + static_cast<std::size_t>(x - tx * kTileSize) * 4;
        for (int c = 0; c < 3; ++c) {
          const float a = unorm8(spec.gradient.from[static_cast<std::size_t>(c)]);
          const float b = unorm8(spec.gradient.to[static_cast<std::size_t>(c)]);
          p[c] = quantize8(a + (b - a) * static_cast<float>(t));
        }
        p[3] = 255;
      }
    }
    update_tile_bounds(*tile);
    tiles[i] = std::move(tile);
  });
  for (std::size_t i = 0; i < count; ++i) {
    out.set_tile(static_cast<int>(i % static_cast<std::size_t>(out.tiles_x())),
                 static_cast<int>(i / static_cast<std::size_t>(out.tiles_x())), std::move(tiles[i]));
  }
  return out;
}

}
