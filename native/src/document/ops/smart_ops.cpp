#include "op_context_internal.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/args/filter_args.hpp"
#include "editor/document/smart_filter.hpp"
#include "editor/operators/composite/overflow.hpp"
#include "editor/operators/composite/plane.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/filter.hpp"
#include "editor/operators/geometry/transform.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/mask_transform.hpp"
#include "editor/operators/style/smart_object.hpp"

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
  const BinarySlice &slice = request_binary(c, args);
  if (slice.size != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4) {
    fail(StatusCode::InvalidArgument, "binary must hold w * h RGBA pixels");
  }
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  Raster source(w, h);
  write_pixels(source, 0, 0, slice.data, w, h, static_cast<std::size_t>(w) * 4, c.pool);
  next->source = std::move(source);
  next->file.reset();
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
    FilterParams parsed = parse_filter_params(replace);
    Json stored = replace;
    stored.erase("channel");
    SmartFilter &filter = next->filters[static_cast<std::size_t>(index)];
    SmartFilter replaced = make_smart_filter(std::move(parsed), std::move(stored), filter.enabled);
    replaced.blend = filter.blend;
    replaced.opacity = filter.opacity;
    filter = std::move(replaced);
  }
  if (has_field(args, "blend") || has_field(args, "opacity")) {
    if (index < 0) {
      fail(StatusCode::InvalidArgument, "blend and opacity need the index of one smart filter");
    }
    SmartFilter &filter = next->filters[static_cast<std::size_t>(index)];
    if (has_field(args, "blend")) {
      BlendMode mode = BlendMode::Normal;
      if (!parse_blend_mode(get_string(args, "blend"), mode)) {
        fail(StatusCode::InvalidArgument, "blend must be a layer blend mode such as \"normal\" or \"multiply\"");
      }
      filter.blend = mode;
    }
    if (has_field(args, "opacity")) {
      filter.opacity = get_number_in(args, "opacity", 0.0, 1.0);
    }
  }
  if (has_field(args, "enabled")) {
    const bool enabled = get_bool(args, "enabled");
    for (std::size_t k = 0; k < next->filters.size(); ++k) {
      SmartFilter &filter = next->filters[k];
      if (index >= 0 && static_cast<std::int64_t>(k) != index) {
        continue;
      }
      if (enabled && kept_smart_filter(filter)) {
        if (index >= 0) {
          fail(StatusCode::InvalidArgument, "this Photoshop smart filter is kept from the file and cannot be applied");
        }
        continue;
      }
      filter.enabled = enabled;
    }
  }
  render_smart_layer(c, idx, std::move(next));
}

void op_smart_mask_add(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = smart_target(c, op);
  MaskSource source = MaskSource::RevealAll;
  if (has_field(args, "from") && !parse_mask_source(get_string(args, "from"), source)) {
    fail(StatusCode::InvalidArgument,
         "from must be \"reveal_all\", \"hide_all\", \"selection\" or \"selection_inverse\"");
  }
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  if (next->mask) {
    fail(StatusCode::InvalidArgument, "the smart object already has a filter mask");
  }
  if (next->filters.empty()) {
    fail(StatusCode::InvalidArgument, "a filter mask needs at least one smart filter");
  }
  MaskPtr selection = selection_of(c.state) ? c.state.selection : nullptr;
  next->mask = make_layer_mask(source, selection, c.state.width, c.state.height, c.pool);
  next->mask->linked = get_bool_or(args, "linked", false);
  c.mask_rects[filter_mask_key(c.state.layers[idx].id)] = canvas_of(c.state);
  render_smart_layer(c, idx, std::move(next));
}

void op_smart_mask_delete(OpContext &c, const Json &op) {
  const std::size_t idx = smart_target(c, op);
  filter_mask_for(c, idx);
  c.smart_edits[c.state.layers[idx].id]->mask.reset();
  c.mask_rects[filter_mask_key(c.state.layers[idx].id)] = canvas_of(c.state);
}

void op_smart_mask_set(OpContext &c, const Json &op, const Json &args) {
  const std::size_t idx = smart_target(c, op);
  LayerMask &mask = filter_mask_for(c, idx);
  if (has_field(args, "enabled")) {
    mask.enabled = get_bool(args, "enabled");
  }
  if (has_field(args, "linked")) {
    mask.linked = get_bool(args, "linked");
  }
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
  if (next->filters.empty() && next->mask) {
    next->mask.reset();
    c.mask_rects[filter_mask_key(c.state.layers[idx].id)] = canvas_of(c.state);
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
    const Raster base = out;
    bool filtered = false;
    for (const SmartFilter &f : next->filters) {
      if (f.enabled) {
        filtered = true;
        FilterParams params = f.params.get();
        scope_filter(params, {0, 0, frame.w, frame.h}, nullptr);
        const Raster input = out;
        apply_filter(out, params, c.pool, nullptr);
        if (f.blend != BlendMode::Normal || f.opacity < 1.0) {
          const Raster result = out;
          fade_raster(out, input, result, {0, 0, frame.w, frame.h}, static_cast<float>(f.opacity), f.blend, c.pool);
        }
      }
    }
    if (filtered && next->mask && next->mask->enabled) {
      mix_filter_mask(out, base, *next->mask, frame.x, frame.y, c.pool);
    }
    return out;
  });
  if (next->mask) {
    next->mask->generation = layer.smart_version + 1;
  }
  layer.smart = std::move(next);
  ++layer.smart_version;
  c.touched.insert(layer.id);
  const IRect rect = unite(before, layer.raster.bounds());
  if (!rect.empty()) {
    add_rect(c, layer.id, rect);
  }
}

void set_smart(OpContext &c, std::size_t idx, const Projective &matrix, const Projective *mask_move) {
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  next->matrix = matrix;
  if (mask_move && next->mask && next->mask->linked) {
    LayerMask &m = *next->mask;
    Mask grid = *m.grid;
    transform_plane(MaskPlane{m.value}, grid, m.outside, *mask_move, is_affine(*mask_move), Resample::Bicubic, c.pool);
    m.grid = std::make_shared<const Mask>(std::move(grid));
    c.mask_rects[filter_mask_key(c.state.layers[idx].id)] = canvas_of(c.state);
  }
  render_smart_layer(c, idx, std::move(next));
}

LayerMask &filter_mask_for(OpContext &c, std::size_t idx) {
  Layer &layer = c.state.layers[idx];
  if (!layer.smart || !layer.smart->mask) {
    fail(StatusCode::NotFound, "layer " + layer.id + " has no smart filter mask");
  }
  require_unlocked(c, idx);
  std::shared_ptr<SmartObject> &slot = c.smart_edits[layer.id];
  if (!slot) {
    slot = std::make_shared<SmartObject>(*layer.smart);
  }
  return *slot->mask;
}

void finish_smart_edits(OpContext &c) {
  std::map<std::string, std::shared_ptr<SmartObject>> edits;
  edits.swap(c.smart_edits);
  for (auto &entry : edits) {
    const int idx = find_layer(c.state, entry.first);
    if (idx < 0 || !c.state.layers[static_cast<std::size_t>(idx)].smart) {
      continue;
    }
    auto moved = c.mask_rects.find(entry.first);
    if (moved != c.mask_rects.end()) {
      IRect &slot = c.mask_rects[filter_mask_key(entry.first)];
      slot = unite(slot, moved->second);
      c.mask_rects.erase(entry.first);
    }
    render_smart_layer(c, static_cast<std::size_t>(idx), std::move(entry.second));
  }
}

void add_smart_filter(OpContext &c, std::size_t idx, const Json &args, FilterParams params) {
  require_unlocked(c, idx);
  auto next = std::make_shared<SmartObject>(*c.state.layers[idx].smart);
  Json stored = args;
  stored.erase("channel");
  next->filters.push_back(make_smart_filter(std::move(params), std::move(stored), true));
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
  set_smart(c, idx, compose(h, layer.smart->matrix), &h);
  return true;
}

void add_smart_ops(OpTable &table) {
  table.insert(table.end(), {
      {"layer.smart.replace", op_smart_replace, {"binary_index", "h", "w"}, one_binary},
      {"layer.smart.convert", adapt_op<&op_smart_convert>(), {}, no_binary},
      {"layer.smart.filter.set", op_smart_filter_set, {"args", "blend", "enabled", "index", "opacity"}, no_binary},
      {"layer.smart.filter.delete", op_smart_filter_delete, {"index"}, no_binary},
      {"layer.smart.mask.add", op_smart_mask_add, {"from", "linked"}, no_binary},
      {"layer.smart.mask.delete", adapt_op<&op_smart_mask_delete>(), {}, no_binary},
      {"layer.smart.mask.set", op_smart_mask_set, {"enabled", "linked"}, no_binary},
  });
}

}

}
