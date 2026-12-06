#include "editor/document/vector_mask.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/document.hpp"
#include "editor/document/path.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace editor {

namespace {

std::uint8_t product(std::uint8_t a, std::uint8_t b) {
  return static_cast<std::uint8_t>((static_cast<unsigned>(a) * b + 127u) / 255u);
}

bool coverage_current(const VectorMask &v, int width, int height) {
  return v.coverage && v.coverage_width == width && v.coverage_height == height && v.coverage_of == v.subpaths &&
         v.coverage_invert == v.invert && v.coverage_density == v.density && v.coverage_feather == v.feather;
}

void build_coverage(VectorMask &v, int width, int height, ThreadPool &pool) {
  const IRect canvas{0, 0, width, height};
  SelectionPtr area = path_area(v.subpaths, true, width, height, pool);
  LayerMask raw;
  raw.grid = area ? area : std::make_shared<const Mask>(width, height);
  raw.value = 0;
  if (v.invert) {
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    read_layer_mask(raw, canvas, bytes.data(), static_cast<std::size_t>(width), pool);
    for (std::uint8_t &b : bytes) {
      b = static_cast<std::uint8_t>(255 - b);
    }
    raw.grid = mask_from_bytes(width, height, 255, canvas, bytes.data(), static_cast<std::size_t>(width), pool);
    raw.value = 255;
  }
  raw.density = v.density;
  raw.feather = v.feather;
  refresh_mask_display(raw, width, height, pool);
  v.coverage = raw.shown ? raw.shown : raw.grid;
  v.coverage_value = display_value(raw);
  v.coverage_of = v.subpaths;
  v.coverage_invert = v.invert;
  v.coverage_density = v.density;
  v.coverage_feather = v.feather;
  v.coverage_width = width;
  v.coverage_height = height;
}

void build_combined(VectorMask &v, const LayerMask &pixel, ThreadPool &pool) {
  v.combined = multiply_masks(*pixel.grid, pixel.value, *v.coverage, v.coverage_value, v.combined_value, pool);
  v.combined_cov = v.coverage;
  v.combined_pixel = pixel.grid;
  v.combined_pixel_value = pixel.value;
}

}

MaskPtr multiply_masks(const Mask &a, std::uint8_t av, const Mask &b, std::uint8_t bv, std::uint8_t &value,
                       ThreadPool &pool) {
  value = product(av, bv);
  const std::uint8_t null_value = value;
  auto out = std::make_shared<Mask>(a.width(), a.height());
  const std::size_t count = static_cast<std::size_t>(a.tiles_x()) * static_cast<std::size_t>(a.tiles_y());
  pool.parallel_for(count, [&](std::size_t i) {
    const int tx = static_cast<int>(i % static_cast<std::size_t>(a.tiles_x()));
    const int ty = static_cast<int>(i / static_cast<std::size_t>(a.tiles_x()));
    const MaskTilePtr &pa = a.tile_ptr(tx, ty);
    const MaskTilePtr &pb = b.tile_ptr(tx, ty);
    if (!pa && !pb) {
      return;
    }
    if (!pa && av == 255) {
      out->set_tile(tx, ty, pb);
      return;
    }
    if (!pb && bv == 255) {
      out->set_tile(tx, ty, pa);
      return;
    }
    const IRect r = a.tile_rect(tx, ty);
    auto tile = std::make_shared<MaskTile>();
    std::memset(tile->px, 0, kMaskTilePixels);
    for (int y = 0; y < r.h; ++y) {
      const std::uint8_t *ra = pa ? mask_row(*pa, 0, y) : nullptr;
      const std::uint8_t *rb = pb ? mask_row(*pb, 0, y) : nullptr;
      std::uint8_t *dst = tile->px + static_cast<std::size_t>(y) * kTileSize;
      for (int x = 0; x < r.w; ++x) {
        dst[x] = product(ra ? ra[x] : av, rb ? rb[x] : bv);
      }
    }
    out->set_tile(tx, ty, finish_mask_tile(std::move(tile), {0, 0, r.w, r.h}, null_value));
  });
  return out;
}

IRect vector_mask_reach(const Json &subpaths, double feather) {
  double x0 = 1e300;
  double y0 = 1e300;
  double x1 = -1e300;
  double y1 = -1e300;
  for (const Json &sp : subpaths) {
    for (const Json &a : sp["anchors"]) {
      for (std::size_t k = 0; k < 6; k += 2) {
        x0 = std::min(x0, a[k].get<double>());
        x1 = std::max(x1, a[k].get<double>());
        y0 = std::min(y0, a[k + 1].get<double>());
        y1 = std::max(y1, a[k + 1].get<double>());
      }
    }
  }
  if (x1 < x0) {
    return {};
  }
  const double grow = std::ceil(feather * 3.0) + 2.0;
  const int left = static_cast<int>(std::floor(x0 - grow));
  const int top = static_cast<int>(std::floor(y0 - grow));
  return {left, top, static_cast<int>(std::ceil(x1 + grow)) - left, static_cast<int>(std::ceil(y1 + grow)) - top};
}

bool same_vector_mask(const VectorMask *a, const VectorMask *b) {
  if (!a || !b) {
    return a == b;
  }
  return same_vector_geometry(*a, *b) && a->enabled == b->enabled && a->linked == b->linked &&
         a->in_pixels == b->in_pixels;
}

bool same_vector_geometry(const VectorMask &a, const VectorMask &b) {
  return a.subpaths == b.subpaths && a.invert == b.invert && a.density == b.density && a.feather == b.feather;
}

void refresh_vector_mask(Layer &layer, int width, int height, ThreadPool &pool) {
  if (!layer.vmask) {
    return;
  }
  VectorMask &v = *layer.vmask;
  if (!coverage_current(v, width, height)) {
    build_coverage(v, width, height, pool);
  }
  if (!(layer.mask && layer.mask->enabled && v.enabled)) {
    v.combined.reset();
    v.combined_cov.reset();
    v.combined_pixel.reset();
    return;
  }
  const LayerMask pixel = display_view(*layer.mask);
  if (v.combined && v.combined_cov == v.coverage && v.combined_pixel == pixel.grid &&
      v.combined_pixel_value == pixel.value) {
    return;
  }
  build_combined(v, pixel, pool);
}

std::optional<LayerMask> effective_mask(const Layer &layer) {
  const bool pixel_on = layer.mask && layer.mask->enabled;
  const VectorMask *v = layer.vmask ? &*layer.vmask : nullptr;
  const bool vector_on = v && v->enabled && v->coverage && !v->in_pixels;
  if (pixel_on && vector_on && v->combined) {
    return LayerMask(v->combined, v->combined_value, true, v->generation);
  }
  if (vector_on) {
    return LayerMask(v->coverage, v->coverage_value, true, v->generation);
  }
  if (pixel_on) {
    return display_view(*layer.mask);
  }
  return std::nullopt;
}

std::optional<LayerMask> display_mask(const Layer &layer) {
  if (std::optional<LayerMask> on = effective_mask(layer)) {
    return on;
  }
  if (layer.mask) {
    return display_view(*layer.mask);
  }
  if (layer.vmask && layer.vmask->coverage) {
    return LayerMask(layer.vmask->coverage, layer.vmask->coverage_value, false, layer.vmask->generation);
  }
  return std::nullopt;
}

std::uint64_t display_mask_generation(const Layer &layer) {
  return std::max(layer.mask ? layer.mask->generation : 0, layer.vmask ? layer.vmask->generation : 0);
}

Json vector_mask_json(const VectorMask &m) {
  Json out{{"enabled", m.enabled}, {"invert", m.invert},         {"density", m.density},
           {"feather", m.feather}, {"generation", m.generation}, {"subpaths", m.subpaths},
           {"linked", m.linked}};
  if (m.in_pixels) {
    out["in_pixels"] = true;
  }
  return out;
}

VectorMask parse_vector_mask(const Json &value) {
  if (!value.is_object()) {
    fail(StatusCode::InvalidArgument, "vector_mask: must be an object");
  }
  VectorMask m;
  m.subpaths = has_field(value, "subpaths") ? parse_subpaths(value.at("subpaths")) : Json::array();
  m.invert = get_bool_or(value, "invert", false);
  m.enabled = get_bool_or(value, "enabled", true);
  m.linked = get_bool_or(value, "linked", true);
  m.density = has_field(value, "density") ? get_number_in(value, "density", 0.0, 1.0) : 1.0;
  m.feather = has_field(value, "feather") ? get_number_in(value, "feather", 0.0, 1000.0) : 0.0;
  m.generation = value.value("generation", std::uint64_t{0});
  return m;
}

}
