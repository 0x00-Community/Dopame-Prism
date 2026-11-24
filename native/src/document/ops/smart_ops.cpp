#include "op_context.hpp"

#include "editor/args.hpp"
#include "editor/filter.hpp"
#include "editor/filter_args.hpp"
#include "editor/layer_mask.hpp"
#include "editor/mask_transform.hpp"
#include "editor/smart_object.hpp"

#include <cmath>

namespace editor {

namespace ops {

namespace {

Projective parse_any_matrix(const Json &args) {
  const Json &matrix = require_field(args, "matrix");
  if (!matrix.is_array() || (matrix.size() != 6 && matrix.size() != 9)) {
    fail(StatusCode::InvalidArgument, "matrix must be [a, b, c, d, e, f] or 9 numbers");
  }
  Projective h;
  double v[9];
  for (std::size_t i = 0; i < matrix.size(); ++i) {
    if (!matrix[i].is_number()) {
      fail(StatusCode::InvalidArgument, "matrix must contain numbers");
    }
    v[i] = matrix[i].get<double>();
    if (!std::isfinite(v[i]) || std::fabs(v[i]) > 1.0e7) {
      fail(StatusCode::InvalidArgument, "matrix entries must be finite and within +-1e7");
    }
  }
  if (matrix.size() == 6) {
    Affine a;
    a.a = v[0];
    a.b = v[1];
    a.c = v[2];
    a.d = v[3];
    a.e = v[4];
    a.f = v[5];
    h = from_affine(a);
  } else {
    for (int i = 0; i < 9; ++i) {
      h.m[i] = v[i];
    }
  }
  if (projective_singular(h)) {
    fail(StatusCode::InvalidArgument, "matrix is singular (|det| < 1e-8)");
  }
  return h;
}

void op_smart_convert(OpContext &c, const Json &op) {
  const std::size_t idx = target_index(c, op);
  Layer &layer = c.state.layers[idx];
  if (layer.smart) {
    c.warnings.push_back(c.prefix + "the layer is already a smart object");
    return;
  }
  if (layer.group || layer.adjust) {
    fail(StatusCode::InvalidArgument, "groups and adjustment layers cannot become smart objects");
  }
  require_unlocked(c, idx);
  auto smart = std::make_shared<SmartObject>();
  if (layer.outside) {
    const IRect frame = content_bounds(layer.raster, layer.outside);
    smart->source = gather_content(layer.raster, layer.outside, frame, c.pool);
    smart->matrix.m[2] = frame.x;
    smart->matrix.m[5] = frame.y;
    layer.outside = nullptr;
  } else {
    smart->source = layer.raster;
  }
  if (layer.shape) {
    layer.shape.reset();
    ++layer.shape_version;
  }
  if (layer.text) {
    layer.text.reset();
    ++layer.text_version;
  }
  if (layer.fill_layer) {
    layer.fill_layer.reset();
    ++layer.fill_layer_version;
  }
  layer.smart = std::move(smart);
  ++layer.smart_version;
}

std::size_t smart_target(OpContext &c, const Json &op) {
  const std::size_t idx = target_index(c, op);
  if (!c.state.layers[idx].smart) {
    fail(StatusCode::InvalidArgument, "the target layer is not a smart object");
  }
  require_unlocked(c, idx);
  return idx;
}

std::int64_t filter_index(const OpContext &c, std::size_t idx, const Json &args) {
  const std::int64_t count = static_cast<std::int64_t>(c.state.layers[idx].smart->filters.size());
  const std::int64_t index = get_int_in(args, "index", -1, 1000);
  if (index >= count) {
    fail(StatusCode::InvalidArgument, "index " + std::to_string(index) + " is past the last smart filter");
  }
  return index;
}

void op_smart_replace(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = smart_target(c, op);
  const int w = static_cast<int>(get_int_in(args, "w", 1, kMaxCanvas));
  const int h = static_cast<int>(get_int_in(args, "h", 1, kMaxCanvas));
  const std::int64_t bi = get_int_or(args, "binary_index", 0);
  if (bi < 0 || static_cast<std::size_t>(bi) >= c.binaries.size()) {
    fail(StatusCode::InvalidArgument, "binary_index " + std::to_string(bi) + " has no binary in the request");
  }
  const BinarySlice &slice = c.binaries[static_cast<std::size_t>(bi)];
  if (slice.size != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) {
    fail(StatusCode::InvalidArgument, "binary must hold w * h RGBA pixels");
  }
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  Raster source(w, h);
  write_pixels(source, 0, 0, slice.data, w, h, static_cast<std::size_t>(w) * 4, c.pool);
  next->source = std::move(source);
  render_smart_layer(c, idx, std::move(next));
}

void op_smart_filter_set(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = smart_target(c, op);
  const std::int64_t index = filter_index(c, idx, args);
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  if (has_field(args, "args")) {
    if (index < 0) {
      fail(StatusCode::InvalidArgument, "args needs the index of one smart filter");
    }
    const Json &replace = args.at("args");
    if (!replace.is_object()) {
      fail(StatusCode::InvalidArgument, "args must be an object");
    }
    parse_filter(replace, canvas_of(c.state), nullptr);
    Json stored = replace;
    stored.erase("channel");
    next->filters[static_cast<std::size_t>(index)].args = std::move(stored);
  }
  if (has_field(args, "enabled")) {
    const bool enabled = get_bool(args, "enabled");
    for (std::size_t k = 0; k < next->filters.size(); ++k) {
      if (index < 0 || static_cast<std::int64_t>(k) == index) {
        next->filters[k].enabled = enabled;
      }
    }
  }
  render_smart_layer(c, idx, std::move(next));
}

void op_smart_filter_delete(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = smart_target(c, op);
  const std::int64_t index = filter_index(c, idx, args);
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  if (index < 0) {
    next->filters.clear();
  } else {
    next->filters.erase(next->filters.begin() + index);
  }
  render_smart_layer(c, idx, std::move(next));
}

}

IRect smart_bounds(const SmartObject &smart) {
  const double w = smart.source.width();
  const double h = smart.source.height();
  const double xs[4] = {0, w, 0, w};
  const double ys[4] = {0, 0, h, h};
  double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
  const double *m = smart.matrix.m;
  for (int i = 0; i < 4; ++i) {
    const double d = m[6] * xs[i] + m[7] * ys[i] + m[8];
    if (std::fabs(d) < 1e-9) {
      return {};
    }
    const double x = (m[0] * xs[i] + m[1] * ys[i] + m[2]) / d;
    const double y = (m[3] * xs[i] + m[4] * ys[i] + m[5]) / d;
    x0 = std::min(x0, x);
    y0 = std::min(y0, y);
    x1 = std::max(x1, x);
    y1 = std::max(y1, y);
  }
  return {static_cast<int>(std::floor(x0)) - 2, static_cast<int>(std::floor(y0)) - 2,
          static_cast<int>(std::ceil(x1) - std::floor(x0)) + 4, static_cast<int>(std::ceil(y1) - std::floor(y0)) + 4};
}

void render_smart_layer(OpContext &c, std::size_t idx, std::shared_ptr<SmartObject> next) {
  Layer &layer = c.state.layers[idx];
  const IRect before = layer.raster.bounds();
  install_render(c, layer, smart_bounds(*next), [&](const IRect &frame) {
    SmartObject local = *next;
    Projective shift;
    shift.m[2] = -frame.x;
    shift.m[5] = -frame.y;
    local.matrix = compose(shift, next->matrix);
    Raster out = render_smart(local, frame.w, frame.h, c.pool);
    for (const SmartFilter &f : next->filters) {
      if (f.enabled) {
        apply_filter(out, parse_filter(f.args, {0, 0, frame.w, frame.h}, nullptr), c.pool, nullptr);
      }
    }
    return out;
  });
  layer.smart = std::move(next);
  ++layer.smart_version;
  c.touched.insert(layer.id);
  const IRect rect = unite(before, layer.raster.bounds());
  if (!rect.empty()) {
    add_rect(c, layer.id, rect);
  }
}

void set_smart(OpContext &c, std::size_t idx, const Projective &matrix) {
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  next->matrix = matrix;
  render_smart_layer(c, idx, std::move(next));
}

void add_smart_filter(OpContext &c, std::size_t idx, const Json &args) {
  require_unlocked(c, idx);
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  Json stored = args;
  stored.erase("channel");
  next->filters.push_back({std::move(stored), true});
  render_smart_layer(c, idx, std::move(next));
}

void remap_smart(OpContext &c, const Projective &h) {
  for (std::size_t i = 0; i < c.state.layers.size(); ++i) {
    if (c.state.layers[i].smart) {
      set_smart(c, i, compose(h, c.state.layers[i].smart->matrix));
    }
  }
}

bool transform_smart(OpContext &c, std::size_t idx, const Json &args) {
  Layer &layer = c.state.layers[idx];
  if (!layer.smart) {
    return false;
  }
  const Projective h = parse_any_matrix(args);
  transform_mask_plane(c, layer, h, is_affine(h), Resample::Bicubic);
  set_smart(c, idx, compose(h, layer.smart->matrix));
  return true;
}

void add_smart_ops(OpTable &table) {
  table.insert(table.end(), {
                                {"layer.smart.replace", op_smart_replace, true},
                                {"layer.smart.convert",
                                 [](OpContext &c, const Json &op, const Json &) { op_smart_convert(c, op); }, false},
                                {"layer.smart.filter.set", op_smart_filter_set, false},
                                {"layer.smart.filter.delete", op_smart_filter_delete, false},
                            });
}

}

}
