#include "op_context.hpp"

#include "editor/document/args.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/selection.hpp"

#include <algorithm>
#include <string>

namespace editor {

namespace ops {

namespace {

SelectMode parse_channel_mode(const Json &args) {
  const SelectMode mode = get_enum_or(args, "mode", kSelectModeNames, SelectMode::Replace, true);
  return mode;
}

void refuse_in_quick_mask(const OpContext &c) {
  if (find_channel(c.state, kQuickMaskId) >= 0) {
    fail(StatusCode::InvalidArgument, "leave Quick Mask mode first");
  }
}

std::size_t channel_index(OpContext &c, const Json &args) {
  const std::string id = get_string(args, "channel_id");
  const int idx = find_channel(c.state, id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "channel " + id + " not found");
  }
  if (id == kQuickMaskId) {
    fail(StatusCode::InvalidArgument, "the Quick Mask channel ends with quickmask.exit");
  }
  return static_cast<std::size_t>(idx);
}

LayerMask invert_channel(const LayerMask &mask, int width, int height, ThreadPool &pool) {
  const Mask grid = channel_grid(mask, pool);
  SelectionPtr inverted = invert_selection(&grid, width, height, pool);
  LayerMask out;
  out.grid = inverted ? inverted : std::make_shared<const Mask>(width, height);
  out.value = 0;
  return out;
}

LayerMask channel_from(const SelectionPtr &selection, int width, int height) {
  LayerMask mask;
  mask.grid = selection ? selection : std::make_shared<const Mask>(width, height);
  mask.value = 0;
  return mask;
}

void op_channel_save(OpContext &c, const Json &args) {
  refuse_in_quick_mask(c);
  const Mask *selection = selection_of(c.state);
  if (!selection) {
    fail(StatusCode::InvalidArgument, "there is no selection to save");
  }
  const SelectMode mode = parse_channel_mode(args);
  if (!has_field(args, "channel_id")) {
    if (mode != SelectMode::Replace) {
      fail(StatusCode::InvalidArgument, "mode needs channel_id (a new channel has nothing to combine with)");
    }
    AlphaChannel ch;
    ch.id = new_channel_id(c.state);
    ch.name = has_field(args, "name") ? get_string(args, "name") : default_channel_name(c.state);
    ch.mask = channel_from(c.state.selection, c.state.width, c.state.height);
    add_channel_rect(c, ch.id, canvas_of(c.state));
    c.state.channels.push_back(std::move(ch));
    return;
  }
  AlphaChannel &ch = c.state.channels[channel_index(c, args)];
  SelectionPtr combined = c.state.selection;
  if (mode != SelectMode::Replace) {
    const Mask existing = channel_grid(ch.mask, c.pool);
    combined = apply_coverage(&existing, Coverage{*selection, 255}, 0.0, mode, c.pool);
  }
  ch.mask = channel_from(combined, c.state.width, c.state.height);
  add_channel_rect(c, ch.id, canvas_of(c.state));
}

void op_channel_create(OpContext &c, const Json &args) {
  const std::string fill = get_string_or(args, "fill", "black");
  if (fill != "black" && fill != "white") {
    fail(StatusCode::InvalidArgument, "fill must be black or white");
  }
  AlphaChannel ch;
  ch.id = new_channel_id(c.state);
  ch.name = has_field(args, "name") ? get_string(args, "name") : default_channel_name(c.state);
  ch.mask = LayerMask(std::make_shared<const Mask>(c.state.width, c.state.height), fill == "white" ? 255 : 0, true, 0);
  add_channel_rect(c, ch.id, canvas_of(c.state));
  c.state.channels.push_back(std::move(ch));
}

void op_channel_duplicate(OpContext &c, const Json &args) {
  const std::size_t idx = channel_index(c, args);
  AlphaChannel ch = c.state.channels[idx];
  ch.id = new_channel_id(c.state);
  ch.name = has_field(args, "name") ? get_string(args, "name") : c.state.channels[idx].name + " copy";
  add_channel_rect(c, ch.id, canvas_of(c.state));
  c.state.channels.insert(c.state.channels.begin() + static_cast<std::ptrdiff_t>(idx) + 1, std::move(ch));
}

void op_selection_load(OpContext &c, const Json &args) {
  refuse_in_quick_mask(c);
  const AlphaChannel &ch = c.state.channels[channel_index(c, args)];
  const SelectMode mode = parse_channel_mode(args);
  Coverage coverage{channel_grid(ch.mask, c.pool), 255};
  if (has_field(args, "invert") && get_bool(args, "invert")) {
    SelectionPtr inverted = invert_selection(&coverage.grid, c.state.width, c.state.height, c.pool);
    coverage.grid = inverted ? *inverted : Mask(c.state.width, c.state.height);
  }
  c.state.selection = apply_coverage(selection_of(c.state), coverage, 0.0, mode, c.pool);
  if (!c.state.selection) {
    c.warnings.push_back(c.prefix + "no pixels are selected");
  }
}

void op_channel_delete(OpContext &c, const Json &args) {
  const std::size_t idx = channel_index(c, args);
  c.state.channels.erase(c.state.channels.begin() + static_cast<std::ptrdiff_t>(idx));
}

void op_channel_rename(OpContext &c, const Json &args) {
  const std::size_t idx = channel_index(c, args);
  const std::string name = get_string(args, "name");
  if (name.empty()) {
    fail(StatusCode::InvalidArgument, "name must not be empty");
  }
  c.state.channels[idx].name = name;
}

void read_channel_options(const Json &args, AlphaChannel &ch) {
  if (has_field(args, "color")) {
    const Rgba8 color = parse_color(args.at("color"), 3, "color");
    ch.color = {color[0], color[1], color[2]};
  }
  if (has_field(args, "opacity")) {
    ch.opacity = get_number_in(args, "opacity", 0.0, 1.0);
  }
  if (has_field(args, "selected_areas")) {
    ch.selected_areas = get_bool(args, "selected_areas");
  }
}

void op_channel_options(OpContext &c, const Json &args) {
  const std::string id = get_string(args, "channel_id");
  const int at = find_channel(c.state, id);
  if (at < 0) {
    fail(StatusCode::NotFound, "channel " + id + " not found");
  }
  AlphaChannel &ch = c.state.channels[static_cast<std::size_t>(at)];
  if (has_field(args, "name")) {
    if (id == kQuickMaskId) {
      fail(StatusCode::InvalidArgument, "the Quick Mask channel cannot be renamed");
    }
    const std::string name = get_string(args, "name");
    if (name.empty()) {
      fail(StatusCode::InvalidArgument, "name must not be empty");
    }
    ch.name = name;
  }
  const bool was_selected = ch.selected_areas;
  read_channel_options(args, ch);
  if (was_selected != ch.selected_areas) {
    ch.mask = invert_channel(ch.mask, c.state.width, c.state.height, c.pool);
    add_channel_rect(c, ch.id, canvas_of(c.state));
  }
}

void op_quickmask_enter(OpContext &c, const Json &args) {
  refuse_in_quick_mask(c);
  AlphaChannel ch;
  ch.id = kQuickMaskId;
  ch.name = "Quick Mask";
  read_channel_options(args, ch);
  if (c.state.selection) {
    ch.mask = channel_from(c.state.selection, c.state.width, c.state.height);
  } else {
    ch.mask.grid = std::make_shared<const Mask>(c.state.width, c.state.height);
    ch.mask.value = 255;
  }
  if (ch.selected_areas) {
    ch.mask = invert_channel(ch.mask, c.state.width, c.state.height, c.pool);
  }
  c.state.selection = nullptr;
  add_channel_rect(c, ch.id, canvas_of(c.state));
  c.state.channels.push_back(std::move(ch));
}

void op_quickmask_exit(OpContext &c) {
  const int idx = find_channel(c.state, kQuickMaskId);
  if (idx < 0) {
    fail(StatusCode::InvalidArgument, "not in Quick Mask mode");
  }
  const AlphaChannel &quick = c.state.channels[static_cast<std::size_t>(idx)];
  Mask grid = channel_grid(quick.selected_areas ? invert_channel(quick.mask, c.state.width, c.state.height, c.pool)
                                                : quick.mask,
                           c.pool);
  if (grid.empty()) {
    c.state.selection = nullptr;
    c.warnings.push_back(c.prefix + "no pixels are selected");
  } else {
    c.state.selection = std::make_shared<const Mask>(std::move(grid));
  }
  c.state.channels.erase(c.state.channels.begin() + idx);
}

}

std::string new_channel_id(const DocState &state) {
  std::uint64_t top = 0;
  for (const AlphaChannel &ch : state.channels) {
    if (ch.id.size() > 1 && ch.id[0] == 'C' && ch.id.find_first_not_of("0123456789", 1) == std::string::npos) {
      top = std::max<std::uint64_t>(top, std::stoull(ch.id.substr(1)));
    }
  }
  return "C" + std::to_string(top + 1);
}

std::string default_channel_name(const DocState &state) {
  for (int n = 1;; ++n) {
    const std::string name = "Alpha " + std::to_string(n);
    bool taken = false;
    for (const AlphaChannel &ch : state.channels) {
      taken = taken || ch.name == name;
    }
    if (!taken) {
      return name;
    }
  }
}

void add_channel_ops(OpTable &table) {
  table.insert(
      table.end(),
      {
          {"channel.save", [](OpContext &c, const Json &, const Json &args) { op_channel_save(c, args); }, false},
          {"channel.create", [](OpContext &c, const Json &, const Json &args) { op_channel_create(c, args); }, false},
          {"channel.duplicate", [](OpContext &c, const Json &, const Json &args) { op_channel_duplicate(c, args); },
           false},
          {"channel.delete", [](OpContext &c, const Json &, const Json &args) { op_channel_delete(c, args); }, false},
          {"channel.rename", [](OpContext &c, const Json &, const Json &args) { op_channel_rename(c, args); }, false},
          {"selection.load", [](OpContext &c, const Json &, const Json &args) { op_selection_load(c, args); }, false},
          {"quickmask.enter", [](OpContext &c, const Json &, const Json &args) { op_quickmask_enter(c, args); }, false},
          {"channel.options", [](OpContext &c, const Json &, const Json &args) { op_channel_options(c, args); }, false},
          {"quickmask.exit", [](OpContext &c, const Json &, const Json &) { op_quickmask_exit(c); }, false},
      });
}

}

}
