#include "op_context_internal.hpp"

#include "editor/operators/geometry/perspective_warp.hpp"

#include "editor/color/color_convert.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/composite/plane.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/liquify.hpp"
#include "editor/operators/geometry/resize.hpp"
#include "editor/operators/geometry/rotate.hpp"
#include "editor/operators/geometry/seam_carve.hpp"
#include "editor/operators/geometry/transform.hpp"
#include "editor/operators/paint/move_pixels.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/mask_transform.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/fill_layer.hpp"
#include "editor/operators/style/shape.hpp"
#include "editor/operators/style/smart_object.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace editor {

namespace ops {

namespace {

constexpr std::int64_t kMaxCropCoord = 1 << 20;
constexpr std::int64_t kMaxWarpPatches = 64;

template <typename Map> void map_vector_data(OpContext &c, Map map) {
  auto snap = [](double v) { return std::round(v * 100.0) / 100.0; };
  for (Layer &l : c.state.layers) {
    if (!l.artboard) {
      continue;
    }
    const IRect r = l.artboard->rect;
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (int k = 0; k < 4; ++k) {
      double ox = 0.0;
      double oy = 0.0;
      map(static_cast<double>((k & 1) ? r.right() : r.x), static_cast<double>((k & 2) ? r.bottom() : r.y), ox, oy);
      x0 = std::min(x0, ox);
      y0 = std::min(y0, oy);
      x1 = std::max(x1, ox);
      y1 = std::max(y1, oy);
    }
    const int nx = static_cast<int>(std::lround(x0));
    const int ny = static_cast<int>(std::lround(y0));
    l.artboard->rect = IRect{nx, ny, std::max(1, static_cast<int>(std::lround(x1)) - nx),
                             std::max(1, static_cast<int>(std::lround(y1)) - ny)};
  }
  std::vector<Json *> lists;
  for (PathItem &p : c.state.paths) {
    lists.push_back(&p.subpaths);
  }
  for (Layer &l : c.state.layers) {
    if (l.vmask) {
      lists.push_back(&l.vmask->subpaths);
      c.mask_rects[l.id] = IRect{0, 0, c.state.width, c.state.height};
    }
  }
  for (Json *list : lists) {
    for (Json &sub : *list) {
      for (Json &a : sub["anchors"]) {
        for (std::size_t k = 0; k < 6; k += 2) {
          double ox = 0.0;
          double oy = 0.0;
          map(a[k].get<double>(), a[k + 1].get<double>(), ox, oy);
          a[k] = snap(ox);
          a[k + 1] = snap(oy);
        }
      }
    }
  }
  Guides out;
  auto line = [&](bool vertical, double at) {
    double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
    map(vertical ? at : 0.0, vertical ? 0.0 : at, x0, y0);
    map(vertical ? at : 1.0, vertical ? 1.0 : at, x1, y1);
    if (std::abs(x0 - x1) < 1e-6) {
      out.v.push_back(snap(x0));
    } else if (std::abs(y0 - y1) < 1e-6) {
      out.h.push_back(snap(y0));
    } else {
      (vertical ? out.v : out.h).push_back(at);
    }
  };
  for (double y : c.state.guides.h) {
    line(false, y);
  }
  for (double x : c.state.guides.v) {
    line(true, x);
  }
  c.state.guides = std::move(out);
}

void shift_anchors(OpContext &c, int dx, int dy) {
  if (dx != 0 || dy != 0) {
    map_vector_data(c, [&](double x, double y, double &ox, double &oy) {
      ox = x + dx;
      oy = y + dy;
    });
  }
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    Layer &l = c.state.layers[i];
    if (l.text && (dx != 0 || dy != 0)) {
      shift_anchor(*l.text, dx, dy);
    }
    if (l.shape) {
      ShapeSpec s = *l.shape;
      s.x += dx;
      s.y += dy;
      set_shape(c, i, s);
    }
  }
}

int parse_dimension(const Json &args, const char *key) {
  std::int64_t v = get_int(args, key);
  if (v < 1) {
    fail(StatusCode::InvalidArgument, std::string(key) + " must be >= 1");
  }
  if (v > kMaxCanvas) {
    fail(StatusCode::OutOfBudget, std::string(key) + " larger than max_canvas " + std::to_string(kMaxCanvas));
  }
  return static_cast<int>(v);
}

double parse_anchor(const Json &value) {
  if (!value.is_number()) {
    fail(StatusCode::InvalidArgument, "anchor must be [ax, ay] with each in {0, 0.5, 1}");
  }
  double a = value.get<double>();
  if (a != 0.0 && a != 0.5 && a != 1.0) {
    fail(StatusCode::InvalidArgument, "anchor must be [ax, ay] with each in {0, 0.5, 1}");
  }
  return a;
}

std::vector<const Raster *> layer_rasters(const DocState &state) {
  std::vector<const Raster *> out;
  out.reserve(state.layers.size());
  for (const Layer &l : state.layers) {
    out.push_back(&l.raster);
  }
  return out;
}

void install_rasters(OpContext &c, std::vector<Raster> rasters, std::vector<MaskPtr> masks, int width, int height) {
  c.state.width = width;
  c.state.height = height;
  c.state.selection = nullptr;
  const IRect canvas{0, 0, width, height};
  for (std::size_t i = 0; i < rasters.size(); ++i) {
    Layer &l = c.state.layers[i];
    l.raster = l.fill_layer ? render_fill_layer(*l.fill_layer, width, height, c.pool) : std::move(rasters[i]);
    c.rects[l.id] = canvas;
    if (l.mask) {
      l.mask->grid = std::move(masks[i]);
      c.mask_rects[l.id] = canvas;
    }
  }
}

template <typename Remap> void remap_channels(OpContext &c, const SelectionPtr &selection, Remap remap) {
  for (AlphaChannel &ch : c.state.channels) {
    ch.mask.grid = remap(*ch.mask.grid, ch.mask.value);
    c.mask_rects[channel_key(ch.id)] = canvas_of(c.state);
  }
  for (Layer &l : c.state.layers) {
    if (l.smart && l.smart->mask) {
      auto next = std::make_shared<SmartObject>(*l.smart);
      next->mask->grid = remap(*next->mask->grid, next->mask->value);
      next->mask->outside = nullptr;
      l.smart = std::move(next);
      c.mask_rects[filter_mask_key(l.id)] = canvas_of(c.state);
    }
  }
  if (selection) {
    MaskPtr moved = remap(*selection, 0);
    c.state.selection = moved->empty() ? nullptr : moved;
  }
  c.state.last_selection = nullptr;
}

}

void resize_canvas_to(OpContext &c, int width, int height, int dx, int dy, const Rgba8 *fill) {
  std::vector<Raster> out = resize_canvas(layer_rasters(c.state), width, height, dx, dy, fill, c.pool);
  std::vector<MaskPtr> masks(c.state.layers.size());
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if (const auto &m = c.state.layers[i].mask) {
      masks[i] = shift_mask(*m->grid, m->value, width, height, dx, dy, c.pool);
    }
  }
  const SelectionPtr selection = c.state.selection;
  const std::vector<LayerPlanes> old = capture_planes(c.state);
  install_rasters(c, std::move(out), std::move(masks), width, height);
  relayout_planes(c, old, dx, dy, true);
  shift_anchors(c, dx, dy);
  remap_channels(c, selection, [&](const Mask &grid, std::uint8_t value) {
    return shift_mask(grid, value, width, height, dx, dy, c.pool);
  });
  {
    Projective t;
    t.m[2] = dx;
    t.m[5] = dy;
    remap_smart(c, t);
  }
}

namespace {

void op_canvas_resize(OpContext &c, const Json &args) {
  int width = parse_dimension(args, "width");
  int height = parse_dimension(args, "height");
  const Json &anchor = require_field(args, "anchor");
  if (!anchor.is_array() || anchor.size() != 2) {
    fail(StatusCode::InvalidArgument, "anchor must be [ax, ay] with each in {0, 0.5, 1}");
  }
  double ax = parse_anchor(anchor[0]);
  double ay = parse_anchor(anchor[1]);
  bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  Rgba8 fill{};
  if (has_fill) {
    fill = parse_color(args["fill"], 4, "fill");
  }
  if (width == c.state.width && height == c.state.height) {
    c.warnings.push_back(c.prefix + "canvas size unchanged");
    return;
  }
  int dx = anchor_offset(width, c.state.width, ax);
  int dy = anchor_offset(height, c.state.height, ay);
  resize_canvas_to(c, width, height, dx, dy, has_fill ? &fill : nullptr);
}

void op_canvas_reveal_all(OpContext &c, const Json &args) { reveal_canvas(c, args, c.state); }

void op_canvas_crop(OpContext &c, const Json &args);

void op_canvas_trim(OpContext &c, const Json &args) { trim_canvas(c, args, c.state); }

}

void reveal_canvas(OpContext &c, const Json &args, const DocState &measure) {
  IRect all{0, 0, measure.width, measure.height};
  for (const Layer &l : measure.layers) {
    if (!l.fill_layer) {
      all = unite(all, content_bounds(l.raster, l.outside));
    }
  }
  if (all == IRect{0, 0, measure.width, measure.height}) {
    c.warnings.push_back(c.prefix + "nothing is outside the canvas");
    return;
  }
  check_canvas(all.w, all.h, "the canvas revealing everything");
  const bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  const Rgba8 fill = has_fill ? parse_color(args["fill"], 4, "fill") : Rgba8{};
  resize_canvas_to(c, all.w, all.h, -all.x, -all.y, has_fill ? &fill : nullptr);
}

void trim_canvas(OpContext &c, const Json &args, const DocState &measure) {
  const std::string based = get_string_or(args, "based_on", "transparent");
  if (based != "transparent" && based != "top_left" && based != "bottom_right") {
    fail(StatusCode::InvalidArgument, "based_on must be \"transparent\", \"top_left\" or \"bottom_right\"");
  }
  const int w = measure.width;
  const int h = measure.height;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  composite_region(composite_layers(measure), IRect{0, 0, w, h}, px.data(), static_cast<std::size_t>(w) * 4, c.pool);
  const std::size_t corner =
      based == "bottom_right" ? (static_cast<std::size_t>(h) * static_cast<std::size_t>(w) - 1) * 4 : 0;
  const std::uint8_t ref[4] = {px[corner], px[corner + 1], px[corner + 2], px[corner + 3]};
  int x0 = w;
  int y0 = h;
  int x1 = -1;
  int y1 = -1;
  for (int y = 0; y < h; ++y) {
    const std::uint8_t *row = px.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4;
    for (int x = 0; x < w; ++x) {
      const std::uint8_t *p = row + static_cast<std::size_t>(x) * 4;
      const bool keep = based == "transparent" ? p[3] != 0 : std::memcmp(p, ref, 4) != 0;
      if (keep) {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
      }
    }
  }
  if (x1 < 0) {
    fail(StatusCode::InvalidArgument, "nothing to keep: every pixel matches the trim colour");
  }
  const int left = get_bool_or(args, "left", true) ? x0 : 0;
  const int top = get_bool_or(args, "top", true) ? y0 : 0;
  const int right = get_bool_or(args, "right", true) ? x1 + 1 : w;
  const int bottom = get_bool_or(args, "bottom", true) ? y1 + 1 : h;
  if (left == 0 && top == 0 && right == w && bottom == h) {
    fail(StatusCode::InvalidArgument, "nothing to trim");
  }
  op_canvas_crop(c, Json{{"x", left}, {"y", top}, {"w", right - left}, {"h", bottom - top}});
}

namespace {

void op_canvas_crop(OpContext &c, const Json &args) {
  std::int64_t x = get_int_in(args, "x", -kMaxCropCoord, kMaxCropCoord);
  std::int64_t y = get_int_in(args, "y", -kMaxCropCoord, kMaxCropCoord);
  std::int64_t w = get_int_in(args, "w", 0, kMaxCropCoord);
  std::int64_t h = get_int_in(args, "h", 0, kMaxCropCoord);
  std::int64_t x0 = std::max<std::int64_t>(x, 0);
  std::int64_t y0 = std::max<std::int64_t>(y, 0);
  std::int64_t x1 = std::min<std::int64_t>(x + w, c.state.width);
  std::int64_t y1 = std::min<std::int64_t>(y + h, c.state.height);
  if (x1 <= x0 || y1 <= y0) {
    fail(StatusCode::InvalidArgument, "crop rect does not intersect the canvas");
  }
  int dx = -static_cast<int>(x0);
  int dy = -static_cast<int>(y0);
  int width = static_cast<int>(x1 - x0);
  int height = static_cast<int>(y1 - y0);
  if (dx == 0 && dy == 0 && width == c.state.width && height == c.state.height) {
    c.warnings.push_back(c.prefix + "crop covers the whole canvas");
    return;
  }
  std::vector<Raster> out = resize_canvas(layer_rasters(c.state), width, height, dx, dy, nullptr, c.pool);
  std::vector<MaskPtr> masks(c.state.layers.size());
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if (const auto &m = c.state.layers[i].mask) {
      masks[i] = shift_mask(*m->grid, m->value, width, height, dx, dy, c.pool);
    }
  }
  const SelectionPtr selection = c.state.selection;
  const std::vector<LayerPlanes> old = capture_planes(c.state);
  install_rasters(c, std::move(out), std::move(masks), width, height);
  relayout_planes(c, old, dx, dy, !get_bool_or(args, "delete_cropped", true));
  shift_anchors(c, dx, dy);
  remap_channels(c, selection, [&](const Mask &grid, std::uint8_t value) {
    return shift_mask(grid, value, width, height, dx, dy, c.pool);
  });
  {
    Projective t;
    t.m[2] = dx;
    t.m[5] = dy;
    remap_smart(c, t);
  }
}

Resample parse_resample(const Json &args) {
  static constexpr NameEntry<Resample> kResamples[] = {
      {"nearest", Resample::Nearest}, {"bilinear", Resample::Bilinear}, {"bicubic", Resample::Bicubic}};
  return get_enum(args, "resample", kResamples, true);
}

void op_image_resize(OpContext &c, const Json &args) {
  int width = parse_dimension(args, "width");
  int height = parse_dimension(args, "height");
  Resample mode = parse_resample(args);
  if (width == c.state.width && height == c.state.height) {
    c.warnings.push_back(c.prefix + "image size unchanged");
    return;
  }
  const double sx = static_cast<double>(width) / c.state.width;
  const double sy = static_cast<double>(height) / c.state.height;
  std::vector<Raster> out = resample_layers(layer_rasters(c.state), width, height, mode, c.pool);
  std::vector<MaskPtr> masks(c.state.layers.size());
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if (const auto &m = c.state.layers[i].mask) {
      masks[i] = resample_mask(*m->grid, m->value, width, height, mode, c.pool);
    }
  }
  const SelectionPtr selection = c.state.selection;
  install_rasters(c, std::move(out), std::move(masks), width, height);
  resample_outside(c, sx, sy, mode);
  remap_channels(c, selection, [&](const Mask &grid, std::uint8_t value) {
    return resample_mask(grid, value, width, height, mode, c.pool);
  });
  map_vector_data(c, [&](double x, double y, double &ox, double &oy) {
    ox = x * sx;
    oy = y * sy;
  });
  {
    Projective s;
    s.m[0] = sx;
    s.m[4] = sy;
    remap_smart(c, s);
  }
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    Layer &l = c.state.layers[i];
    l.text.reset();
    if (l.shape) {
      ShapeSpec s = *l.shape;
      const double v[6] = {sx, 0.0, 0.0, sy, 0.0, 0.0};
      if (!transform_spec(s, v)) {
        s.x *= sx;
        s.y *= sy;
        s.w *= sx;
        s.h *= sy;
        s.radius *= std::min(sx, sy);
      }
      s.stroke *= std::sqrt(sx * sy);
      set_shape(c, i, s);
    }
  }
}

void op_image_rotate_arbitrary(OpContext &c, const Json &args) {
  const double degrees = get_number_in(args, "angle", -360.0, 360.0);
  const double a = degrees * 3.14159265358979323846 / 180.0;
  const double cs = std::cos(a);
  const double sn = std::sin(a);
  const int w = c.state.width;
  const int h = c.state.height;
  const int width = std::max(1, static_cast<int>(std::ceil(std::fabs(w * cs) + std::fabs(h * sn) - 1e-6)));
  const int height = std::max(1, static_cast<int>(std::ceil(std::fabs(w * sn) + std::fabs(h * cs) - 1e-6)));
  check_canvas(width, height, "the rotated canvas");
  const bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  const Rgba8 fill = has_fill ? parse_color(args["fill"], 4, "fill") : Rgba8{};
  Affine m;
  m.a = cs;
  m.b = sn;
  m.c = -sn;
  m.d = cs;
  m.e = width / 2.0 - (cs * w / 2.0 - sn * h / 2.0);
  m.f = height / 2.0 - (sn * w / 2.0 + cs * h / 2.0);
  std::vector<Raster> out;
  out.reserve(c.state.layers.size());
  std::vector<MaskPtr> masks(c.state.layers.size());
  std::vector<OverflowPtr> outside(c.state.layers.size());
  std::vector<MaskOverflowPtr> mask_outside(c.state.layers.size());
  const Projective turn = from_affine(m);
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    const Layer &l = c.state.layers[i];
    Raster r = l.raster;
    outside[i] = pixels_are_source(l) ? l.outside : nullptr;
    transform_plane(RasterPlane{}, r, outside[i], turn, true, Resample::Bicubic, c.pool, width, height);
    if (i == 0 && has_fill && !l.group) {
      const IRect canvas{0, 0, width, height};
      const std::size_t stride = static_cast<std::size_t>(width) * 4;
      std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(height));
      read_pixels(r, canvas, px.data(), stride, c.pool);
      const float fa = fill[3] / 255.0f;
      for (std::size_t k = 0; k < px.size(); k += 4) {
        const float ta = px[k + 3] / 255.0f;
        const float oa = ta + fa * (1.0f - ta);
        if (oa <= 0.0f) {
          continue;
        }
        for (int ch = 0; ch < 3; ++ch) {
          const float v = (px[k + ch] * ta + fill[static_cast<std::size_t>(ch)] * fa * (1.0f - ta)) / oa;
          px[k + ch] = static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
        }
        px[k + 3] = static_cast<std::uint8_t>(std::clamp(std::lround(oa * 255.0f), 0L, 255L));
      }
      r = Raster(width, height);
      write_pixels(r, 0, 0, px.data(), width, height, stride, c.pool);
    }
    out.push_back(std::move(r));
    if (l.mask) {
      Mask grid = *l.mask->grid;
      mask_outside[i] = l.mask->outside;
      transform_plane(MaskPlane{l.mask->value}, grid, mask_outside[i], turn, true, Resample::Bicubic, c.pool, width,
                      height);
      masks[i] = std::make_shared<const Mask>(std::move(grid));
    }
  }
  const SelectionPtr selection = c.state.selection;
  install_rasters(c, std::move(out), std::move(masks), width, height);
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    Layer &l = c.state.layers[i];
    l.outside = pixels_are_source(l) ? outside[i] : nullptr;
    if (l.mask) {
      l.mask->outside = mask_outside[i];
    }
  }
  remap_channels(c, selection, [&](const Mask &grid, std::uint8_t value) {
    return transform_mask(grid, value, m, Resample::Bicubic, c.pool);
  });
  map_vector_data(c, [&](double x, double y, double &ox, double &oy) {
    ox = m.a * x + m.c * y + m.e;
    oy = m.b * x + m.d * y + m.f;
  });
  remap_smart(c, from_affine(m));
  for (Layer &l : c.state.layers) {
    l.text.reset();
    if (l.shape) {
      l.shape.reset();
      ++l.shape_version;
    }
  }
}

void op_image_rotate(OpContext &c, const Json &args) {
  if (get_string(args, "rotation") == "arbitrary") {
    op_image_rotate_arbitrary(c, args);
    return;
  }
  Rotation r = Rotation::R180;
  if (!parse_rotation(get_string(args, "rotation"), r)) {
    fail(StatusCode::InvalidArgument, "rotation must be \"cw90\", \"ccw90\", \"180\", \"flip_h\" or \"flip_v\"");
  }
  const int w = c.state.width;
  const int h = c.state.height;
  int width = 0;
  int height = 0;
  rotated_size(r, w, h, width, height);
  std::vector<Raster> out;
  out.reserve(c.state.layers.size());
  std::vector<MaskPtr> masks(c.state.layers.size());
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    const Layer &l = c.state.layers[i];
    out.push_back(rotate_raster(l.raster, r, c.pool));
    if (l.mask) {
      masks[i] = rotate_mask(*l.mask->grid, l.mask->value, r, c.pool);
    }
  }
  const SelectionPtr selection = c.state.selection;
  install_rasters(c, std::move(out), std::move(masks), width, height);
  rotate_outside(c, r, w, h);
  remap_channels(c, selection,
                 [&](const Mask &grid, std::uint8_t value) { return rotate_mask(grid, value, r, c.pool); });
  map_vector_data(c, [&](double x, double y, double &ox, double &oy) { rotate_point(r, w, h, x, y, ox, oy); });
  {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    rotate_point(r, w, h, 0, 0, x0, y0);
    rotate_point(r, w, h, 1, 0, x1, y1);
    rotate_point(r, w, h, 0, 1, x2, y2);
    Projective m;
    m.m[0] = x1 - x0;
    m.m[1] = x2 - x0;
    m.m[2] = x0;
    m.m[3] = y1 - y0;
    m.m[4] = y2 - y0;
    m.m[5] = y0;
    remap_smart(c, m);
  }
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    Layer &l = c.state.layers[i];
    l.text.reset();
    if (l.shape) {
      ShapeSpec s = *l.shape;
      double x0 = 0, y0 = 0, x1 = 0, y1 = 0, x2 = 0, y2 = 0;
      rotate_point(r, w, h, 0, 0, x0, y0);
      rotate_point(r, w, h, 1, 0, x1, y1);
      rotate_point(r, w, h, 0, 1, x2, y2);
      const double v[6] = {x1 - x0, y1 - y0, x2 - x0, y2 - y0, x0, y0};
      transform_spec(s, v);
      set_shape(c, i, s);
    }
  }
}

bool transform_shape(OpContext &c, std::size_t idx, const Json &args) {
  Layer &layer = c.state.layers[idx];
  if (!layer.shape || layer.mask) {
    return false;
  }
  const Json &m = args["matrix"];
  if (!m.is_array() || m.size() != 6) {
    return false;
  }
  double v[6];
  for (std::size_t i = 0; i < 6; ++i) {
    if (!m[i].is_number()) {
      return false;
    }
    v[i] = m[i].get<double>();
  }
  ShapeSpec s = *layer.shape;
  if (!transform_spec(s, v)) {
    return false;
  }
  set_shape(c, idx, s);
  return true;
}

Affine parse_matrix(const Json &args) {
  const Json &matrix = require_field(args, "matrix");
  if (!matrix.is_array() || matrix.size() != 6) {
    fail(StatusCode::InvalidArgument, "matrix must be [a, b, c, d, e, f] (or 9 numbers for layer.transform)");
  }
  double v[6];
  for (std::size_t i = 0; i < 6; ++i) {
    if (!matrix[i].is_number()) {
      fail(StatusCode::InvalidArgument, "matrix must contain numbers");
    }
    v[i] = matrix[i].get<double>();
    if (!std::isfinite(v[i]) || std::fabs(v[i]) > 1.0e7) {
      fail(StatusCode::InvalidArgument, "matrix entries must be finite and within +-1e7");
    }
  }
  Affine m{v[0], v[1], v[2], v[3], v[4], v[5]};
  if (affine_singular(m)) {
    fail(StatusCode::InvalidArgument, "matrix is singular (|det| < 1e-8)");
  }
  return m;
}

void op_selection_transform(OpContext &c, const Json &args) {
  const Affine m = parse_matrix(args);
  const Resample mode = has_field(args, "resample") ? parse_resample(args) : Resample::Bilinear;
  const Mask *current = selection_of(c.state);
  if (!current) {
    fail(StatusCode::InvalidArgument, "there is no selection to transform");
  }
  MaskPtr next = transform_mask(*current, 0, m, mode, c.pool);
  c.state.selection = next->empty() ? nullptr : next;
}

void transform_selected(OpContext &c, std::size_t idx, const Affine &m, Resample mode, const Json &args) {
  if (layer_locked(c, idx, kLockTransparent)) {
    fail(StatusCode::InvalidArgument, "the layer's transparent pixels are locked");
  }
  const bool has_fill = has_field(args, "fill") && !args["fill"].is_null();
  const Rgba8 fill = has_fill ? parse_color(args["fill"], 4, "fill") : Rgba8{};
  const SelectionPtr selection = c.state.selection;
  Layer &layer = c.state.layers[idx];
  const IRect before = intersect(selection->bounds(), canvas_of(c.state));
  Raster lifted(c.state.width, c.state.height);
  merge_onto(lifted, layer.raster, 1.0f, BlendMode::Normal, c.pool, selection.get(), 0);
  if (lifted.bounds().empty()) {
    fail(StatusCode::InvalidArgument, "the selected area is empty");
  }
  if (m.a == 1.0 && m.b == 0.0 && m.c == 0.0 && m.d == 1.0 && m.e == std::floor(m.e) && m.f == std::floor(m.f)) {
    const int dx = static_cast<int>(std::clamp<double>(m.e, -c.state.width, c.state.width));
    const int dy = static_cast<int>(std::clamp<double>(m.f, -c.state.height, c.state.height));
    add_rect(c, layer.id, move_pixels(layer.raster, *selection, dx, dy, has_fill ? &fill : nullptr, c.pool,
                                      deep_layer(c, layer) ? &layer.low : nullptr));
    c.state.selection = translate_selection(*selection, dx, dy, c.pool);
    return;
  }
  if (has_fill) {
    fill_over(layer.raster, before, fill, c.pool, selection.get());
  } else {
    clear_pixels(layer.raster, before, c.pool, selection.get());
  }
  Raster moved = transform_raster(lifted, m, mode, c.pool);
  const IRect after = moved.bounds();
  merge_onto(layer.raster, moved, 1.0f, BlendMode::Normal, c.pool);
  add_rect(c, layer.id, unite(before, after));
  MaskPtr next = transform_mask(*selection, 0, m, mode, c.pool);
  c.state.selection = next->empty() ? nullptr : SelectionPtr(next);
}

Projective parse_projective(const Json &args) {
  const Json &matrix = require_field(args, "matrix");
  Projective h;
  for (std::size_t i = 0; i < 9; ++i) {
    if (!matrix[i].is_number()) {
      fail(StatusCode::InvalidArgument, "matrix must contain numbers");
    }
    h.m[i] = matrix[i].get<double>();
    if (!std::isfinite(h.m[i]) || std::fabs(h.m[i]) > 1.0e7) {
      fail(StatusCode::InvalidArgument, "matrix entries must be finite and within +-1e7");
    }
  }
  if (projective_singular(h)) {
    fail(StatusCode::InvalidArgument, "matrix is singular (|det| < 1e-8)");
  }
  return h;
}

void op_canvas_perspective_crop(OpContext &c, const Json &args) {
  const Projective h = parse_projective(args);
  const int width = static_cast<int>(get_int_in(args, "width", 1, kMaxCanvas));
  const int height = static_cast<int>(get_int_in(args, "height", 1, kMaxCanvas));
  const Resample mode = has_field(args, "resample") ? parse_resample(args) : Resample::Bicubic;
  std::vector<Raster> out;
  out.reserve(c.state.layers.size());
  std::vector<MaskPtr> masks(c.state.layers.size());
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    const Layer &l = c.state.layers[i];
    Raster r = l.raster;
    OverflowPtr outside = pixels_are_source(l) ? l.outside : nullptr;
    transform_plane(RasterPlane{}, r, outside, h, false, mode, c.pool, width, height);
    out.push_back(std::move(r));
    if (l.mask) {
      Mask grid = *l.mask->grid;
      MaskOverflowPtr mask_outside = l.mask->outside;
      transform_plane(MaskPlane{l.mask->value}, grid, mask_outside, h, false, mode, c.pool, width, height);
      masks[i] = std::make_shared<const Mask>(std::move(grid));
    }
  }
  const SelectionPtr selection = c.state.selection;
  install_rasters(c, std::move(out), std::move(masks), width, height);
  for (Layer &l : c.state.layers) {
    l.outside = nullptr;
    if (l.mask) {
      l.mask->outside = nullptr;
    }
  }
  remap_channels(c, selection, [&](const Mask &grid, std::uint8_t value) {
    Mask moved = grid;
    MaskOverflowPtr none;
    transform_plane(MaskPlane{value}, moved, none, h, false, mode, c.pool, width, height);
    return std::make_shared<const Mask>(std::move(moved));
  });
  map_vector_data(c, [&](double x, double y, double &ox, double &oy) {
    const double w = h.m[6] * x + h.m[7] * y + h.m[8];
    const double k = std::fabs(w) > 1e-12 ? 1.0 / w : 0.0;
    ox = (h.m[0] * x + h.m[1] * y + h.m[2]) * k;
    oy = (h.m[3] * x + h.m[4] * y + h.m[5]) * k;
  });
  remap_smart(c, h);
  for (Layer &l : c.state.layers) {
    l.text.reset();
    if (l.shape) {
      l.shape.reset();
      ++l.shape_version;
    }
  }
}

void transform_projective(OpContext &c, std::size_t idx, const Json &args) {
  require_raster(c, idx);
  const Projective h = parse_projective(args);
  const Resample mode = parse_resample(args);
  if (selection_of(c.state)) {
    fail(StatusCode::Unsupported, "Distort and Perspective transform whole layers; deselect first");
  }
  Layer &layer = c.state.layers[idx];
  transform_mask_plane(c, layer, h, false, mode);
  transform_pixel_plane(c, layer, h, false, mode);
  add_rect(c, layer.id, {});
}

void op_layer_content_aware_scale(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  require_movable(c, idx);
  require_paintable(c, idx);
  if (selection_of(c.state)) {
    fail(StatusCode::InvalidArgument, "content-aware scale works on whole layers; deselect first");
  }
  const IRect canvas = canvas_of(c.state);
  const IRect box = parse_rect(require_field(args, "box"), canvas, "box");
  const Json &t = require_field(args, "target");
  const int tw = static_cast<int>(get_int_in(t, "w", 1, kMaxCanvas));
  const int th = static_cast<int>(get_int_in(t, "h", 1, kMaxCanvas));
  const int tx = static_cast<int>(get_int_in(t, "x", -kMaxCanvas, kMaxCanvas));
  const int ty = static_cast<int>(get_int_in(t, "y", -kMaxCanvas, kMaxCanvas));
  if (static_cast<std::int64_t>(tw) * th > static_cast<std::int64_t>(kMaxCanvas) * 4096) {
    fail(StatusCode::OutOfBudget, "target is too large");
  }
  if (c.state.layers[idx].mask) {
    fail(StatusCode::InvalidArgument,
         "content-aware scale cannot keep a layer mask aligned; apply or delete the mask first");
  }
  CarveOptions options;
  if (has_field(args, "amount")) {
    options.amount = get_number_in(args, "amount", 0.0, 100.0) / 100.0;
  }
  if (has_field(args, "skin")) {
    options.skin = get_bool(args, "skin");
  }
  if (has_field(args, "protect") && !args.at("protect").is_null()) {
    const Json &protect = args.at("protect");
    if (!protect.is_object()) {
      fail(StatusCode::InvalidArgument, "protect must be {channel_id}");
    }
    const std::string id = get_string(protect, "channel_id");
    const int at = find_channel(c.state, id);
    if (at < 0) {
      fail(StatusCode::NotFound, "channel " + id + " not found");
    }
    const Mask grid = channel_grid(c.state.channels[static_cast<std::size_t>(at)].mask, c.pool);
    options.protect.assign(static_cast<std::size_t>(box.w) * box.h, 0);
    for (int y = 0; y < box.h; ++y) {
      for (int x = 0; x < box.w; ++x) {
        const int gx = box.x + x;
        const int gy = box.y + y;
        if (gx >= 0 && gy >= 0 && gx < grid.width() && gy < grid.height()) {
          options.protect[static_cast<std::size_t>(y) * box.w + x] = grid.at(gx, gy);
        }
      }
    }
  }
  const IRect reach{tx, ty, tw, th};
  edit_layer_planes(c, c.state.layers[idx], reach, [&](Raster &full, const IRect &frame) {
    RgbaImage src;
    src.w = box.w;
    src.h = box.h;
    src.px.resize(static_cast<std::size_t>(box.w) * box.h * 4);
    const IRect local{box.x - frame.x, box.y - frame.y, box.w, box.h};
    read_pixels(full, local, src.px.data(), static_cast<std::size_t>(box.w) * 4, c.pool);
    const RgbaImage out = content_aware_scale(src, tw, th, options, c.pool);
    std::vector<std::uint8_t> clear(src.px.size(), 0);
    write_pixels(full, local.x, local.y, clear.data(), box.w, box.h, static_cast<std::size_t>(box.w) * 4, c.pool);
    const IRect dst = intersect({tx - frame.x, ty - frame.y, tw, th}, {0, 0, full.width(), full.height()});
    if (!dst.empty()) {
      const std::uint8_t *start = out.px.data() + (static_cast<std::size_t>(dst.y - (ty - frame.y)) * out.w +
                                                   static_cast<std::size_t>(dst.x - (tx - frame.x))) *
                                                      4;
      write_pixels(full, dst.x, dst.y, start, dst.w, dst.h, static_cast<std::size_t>(out.w) * 4, c.pool);
    }
  });
}

std::vector<double> parse_breaks(const Json &args, const char *key, int count) {
  std::vector<double> out(static_cast<std::size_t>(count) + 1);
  if (!has_field(args, key)) {
    for (int k = 0; k <= count; ++k) {
      out[static_cast<std::size_t>(k)] = static_cast<double>(k) / count;
    }
    return out;
  }
  const Json &list = args.at(key);
  if (!list.is_array() || list.size() != out.size()) {
    fail(StatusCode::InvalidArgument, std::string(key) + " must hold one more break than there are patches");
  }
  for (std::size_t k = 0; k < out.size(); ++k) {
    if (!list[k].is_number() || !std::isfinite(list[k].get<double>())) {
      fail(StatusCode::InvalidArgument, std::string(key) + " must be finite numbers");
    }
    out[k] = list[k].get<double>();
  }
  if (out.front() != 0.0 || out.back() != 1.0) {
    fail(StatusCode::InvalidArgument, std::string(key) + " must start at 0 and end at 1");
  }
  for (std::size_t k = 1; k < out.size(); ++k) {
    if (!(out[k] > out[k - 1])) {
      fail(StatusCode::InvalidArgument, std::string(key) + " must increase");
    }
  }
  return out;
}

void op_layer_warp(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  require_movable(c, idx);
  require_paintable(c, idx);
  WarpGrid grid;
  grid.cols = has_field(args, "cols") ? static_cast<int>(get_int_in(args, "cols", 1, kMaxWarpPatches)) : 1;
  grid.rows = has_field(args, "rows") ? static_cast<int>(get_int_in(args, "rows", 1, kMaxWarpPatches)) : 1;
  grid.us = parse_breaks(args, "us", grid.cols);
  grid.vs = parse_breaks(args, "vs", grid.rows);
  const std::size_t count =
      static_cast<std::size_t>(3 * grid.cols + 1) * static_cast<std::size_t>(3 * grid.rows + 1) * 2;
  const Json &points = require_field(args, "points");
  if (!points.is_array() || points.size() != count) {
    fail(StatusCode::InvalidArgument,
         grid.cols == 1 && grid.rows == 1
             ? std::string("points must hold 16 control points as 32 numbers")
             : "points must hold (3 * cols + 1) * (3 * rows + 1) control points as " + std::to_string(count) +
                   " numbers");
  }
  grid.points.resize(count);
  for (std::size_t k = 0; k < count; ++k) {
    if (!points[k].is_number() || !std::isfinite(points[k].get<double>()) ||
        std::fabs(points[k].get<double>()) > 1.0e6) {
      fail(StatusCode::InvalidArgument, "points must be finite numbers within +-1e6");
    }
    grid.points[k] = points[k].get<double>();
  }
  const IRect box = parse_rect(require_field(args, "box"), canvas_of(c.state), "box");
  double x0 = box.x, y0 = box.y, x1 = box.right(), y1 = box.bottom();
  for (std::size_t k = 0; k < count; k += 2) {
    x0 = std::min(x0, grid.points[k]);
    x1 = std::max(x1, grid.points[k]);
    y0 = std::min(y0, grid.points[k + 1]);
    y1 = std::max(y1, grid.points[k + 1]);
  }
  const IRect reach{static_cast<int>(std::floor(x0)) - 1, static_cast<int>(std::floor(y0)) - 1,
                    static_cast<int>(std::ceil(x1) - std::floor(x0)) + 2,
                    static_cast<int>(std::ceil(y1) - std::floor(y0)) + 2};
  edit_layer_planes(c, c.state.layers[idx], reach, [&](Raster &full, const IRect &frame) {
    WarpGrid local = grid;
    for (std::size_t k = 0; k < count; k += 2) {
      local.points[k] -= frame.x;
      local.points[k + 1] -= frame.y;
    }
    full = warp_grid_raster(full, local, {box.x - frame.x, box.y - frame.y, box.w, box.h}, c.pool);
  });
}

std::array<double, 8> parse_quad(const Json &plane, const char *key) {
  const Json &q = require_field(plane, key);
  if (!q.is_array() || q.size() != 8) {
    fail(StatusCode::InvalidArgument, std::string("planes[].") + key + " must hold 4 corners as 8 numbers");
  }
  std::array<double, 8> out{};
  for (std::size_t k = 0; k < 8; ++k) {
    if (!q[k].is_number() || !std::isfinite(q[k].get<double>()) || std::fabs(q[k].get<double>()) > 1.0e6) {
      fail(StatusCode::InvalidArgument, "quad corners must be finite numbers within +-1e6");
    }
    out[k] = q[k].get<double>();
  }
  return out;
}

void op_layer_perspective_warp(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = target_index(c, op);
  require_movable(c, idx);
  require_paintable(c, idx);
  const Json &planes = require_field(args, "planes");
  if (!planes.is_array() || planes.empty() || planes.size() > 16) {
    fail(StatusCode::InvalidArgument, "planes must hold 1 to 16 {src, dst} quads");
  }
  std::vector<WarpPlane> list;
  double x0 = 0, y0 = 0, x1 = c.state.width, y1 = c.state.height;
  for (const Json &p : planes) {
    WarpPlane plane{parse_quad(p, "src"), parse_quad(p, "dst")};
    if (!quad_homography(plane.dst, plane.src)) {
      fail(StatusCode::InvalidArgument, "a plane's corners are degenerate (three in a line or two equal)");
    }
    for (std::size_t k = 0; k < 8; k += 2) {
      x0 = std::min(x0, plane.dst[k]);
      x1 = std::max(x1, plane.dst[k]);
      y0 = std::min(y0, plane.dst[k + 1]);
      y1 = std::max(y1, plane.dst[k + 1]);
    }
    list.push_back(plane);
  }
  const IRect reach{static_cast<int>(std::floor(x0)) - 1, static_cast<int>(std::floor(y0)) - 1,
                    static_cast<int>(std::ceil(x1) - std::floor(x0)) + 2, static_cast<int>(std::ceil(y1) - std::floor(y0)) + 2};
  edit_layer_planes(c, c.state.layers[idx], reach, [&](Raster &full, const IRect &frame) {
    full = perspective_warp_raster(full, list, frame.x, frame.y, c.pool);
  });
}

void op_layer_transform(OpContext &c, const Json &op, const Json &args) {
  std::size_t idx = target_index(c, op);
  require_movable(c, idx);
  if (transform_smart(c, idx, args)) {
    return;
  }
  const Json &matrix = require_field(args, "matrix");
  if (matrix.is_array() && matrix.size() == 9) {
    transform_projective(c, idx, args);
    return;
  }
  if (transform_shape(c, idx, args)) {
    return;
  }
  require_raster(c, idx);
  const Affine m = parse_matrix(args);
  Resample mode = parse_resample(args);
  if (selection_of(c.state)) {
    transform_selected(c, idx, m, mode, args);
    return;
  }
  if (m.a == 1.0 && m.b == 0.0 && m.c == 0.0 && m.d == 1.0 && m.e == std::floor(m.e) && m.f == std::floor(m.f)) {
    translate_layer(c, idx, static_cast<std::int64_t>(m.e), static_cast<std::int64_t>(m.f));
    return;
  }
  Layer &layer = c.state.layers[idx];
  transform_mask_plane(c, layer, from_affine(m), true, mode);
  transform_pixel_plane(c, layer, from_affine(m), true, mode);
  add_rect(c, layer.id, {});
}

void op_image_place(OpContext &c, const Json &args) {
  const BinarySlice &slice = request_binary(c, args);
  int w = 0;
  int h = 0;
  if (!image_dimensions(slice.data, slice.size, w, h)) {
    fail(StatusCode::InvalidArgument, "binary is not a readable PNG or JPEG");
  }
  check_canvas(w, h, "image");
  std::int64_t x = get_int_or(args, "x", 0);
  std::int64_t y = get_int_or(args, "y", 0);
  const std::int64_t lim = std::int64_t{1} << 30;
  if (std::llabs(x) > lim || std::llabs(y) > lim) {
    fail(StatusCode::InvalidArgument, "x/y out of range");
  }
  Layer layer;
  layer.id = new_layer_id(c);
  layer.name = get_string_or(args, "name", "Image");
  layer.raster = Raster(c.state.width, c.state.height);
  std::size_t index = insert_index(c, args);
  layer.parent = parent_for_insert(c.state, index);
  const IRect canvas = canvas_of(c.state);
  const int orientation = image_orientation(slice.data, slice.size);
  const int ow = orientation_swaps(orientation) ? h : w;
  const int oh = orientation_swaps(orientation) ? w : h;
  IRect target = clip_rect64(x, y, ow, oh, canvas);
  std::string error;
  bool ok = true;
  if (orientation != 1) {
    Raster stored(w, h);
    ok = decode_image(
        slice.data, slice.size,
        [&](int row, int rows, const std::uint8_t *rgba, std::size_t stride) {
          write_pixels(stored, 0, row, rgba, w, rows, stride, c.pool);
        },
        error);
    if (ok && !target.empty()) {
      const Raster upright = orient_raster(std::move(stored), orientation, c.pool);
      const std::size_t pitch = static_cast<std::size_t>(target.w) * 4;
      std::vector<std::uint8_t> rgba(pitch * static_cast<std::size_t>(target.h));
      read_pixels(upright, IRect{static_cast<int>(target.x - x), static_cast<int>(target.y - y), target.w, target.h},
                  rgba.data(), pitch, c.pool);
      write_pixels(layer.raster, target.x, target.y, rgba.data(), target.w, target.h, pitch, c.pool);
    }
  } else {
    ok = decode_image(
        slice.data, slice.size,
        [&](int row, int rows, const std::uint8_t *rgba, std::size_t stride) {
          IRect strip = clip_rect64(x, y + row, w, rows, canvas);
          if (strip.empty()) {
            return;
          }
          const std::uint8_t *src = rgba + static_cast<std::size_t>(strip.y - (y + row)) * stride +
                                    static_cast<std::size_t>(strip.x - x) * 4;
          write_pixels(layer.raster, strip.x, strip.y, src, strip.w, strip.h, stride, c.pool);
        },
        error);
  }
  if (!ok) {
    fail(StatusCode::InvalidArgument, error);
  }
  if (target.empty()) {
    c.warnings.push_back(c.prefix + "image lies outside the canvas");
  }
  const std::vector<std::uint8_t> icc = embedded_icc(slice.data, slice.size);
  if (!icc.empty()) {
    std::string reason;
    ProfilePtr source = profile_from_icc(icc.data(), icc.size(), reason);
    if (!source) {
      c.warnings.push_back(c.prefix + "embedded profile ignored: " + reason);
    } else {
      const ColorProfile &doc_profile = c.state.profile ? *c.state.profile : *srgb_profile();
      convert_raster(layer.raster, ColorTransform(*source, doc_profile), c.pool);
    }
  }
  c.touched.insert(layer.id);
  c.state.layers.insert(c.state.layers.begin() + static_cast<std::ptrdiff_t>(index), std::move(layer));
}

}

void add_geometry_ops(OpTable &table) {
  table.insert(table.end(), {
      {"image.place", adapt<&op_image_place>(), {"asset_id", "asset_sha256", "asset_size", "binary_index", "index", "name", "x", "y"}, one_binary},
      {"canvas.crop", adapt<&op_canvas_crop>(), {"delete_cropped", "h", "w", "x", "y"}, no_binary},
      {"canvas.trim", adapt<&op_canvas_trim>(), {"based_on", "bottom", "left", "right", "top"}, no_binary},
      {"canvas.resize", adapt<&op_canvas_resize>(), {"anchor", "fill", "height", "width"}, no_binary},
      {"canvas.reveal_all", adapt<&op_canvas_reveal_all>(), {"fill"}, no_binary},
      {"image.resize", adapt<&op_image_resize>(), {"height", "resample", "width"}, no_binary},
      {"image.rotate", adapt<&op_image_rotate>(), {"angle", "fill", "rotation"}, no_binary},
      {"canvas.perspective_crop", adapt<&op_canvas_perspective_crop>(), {"height", "matrix", "resample",
          "width"}, no_binary},
      {"layer.transform", op_layer_transform, {"fill", "matrix", "resample"}, no_binary},
      {"layer.warp", op_layer_warp, {"box", "cols", "points", "rows", "us", "vs"}, no_binary},
      {"layer.perspective_warp", op_layer_perspective_warp, {"planes"}, no_binary},
      {"layer.content_aware_scale", op_layer_content_aware_scale, {"amount", "box", "protect", "skin", "target"},
       no_binary},
      {"selection.transform", adapt<&op_selection_transform>(), {"matrix", "resample"}, no_binary},
  });
}

}

}
