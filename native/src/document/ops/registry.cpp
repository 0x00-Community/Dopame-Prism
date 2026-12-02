#include "op_context.hpp"

#include "editor/document/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/style_args.hpp"
#include "editor/document/transaction.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace editor {

namespace {

using ops::OpContext;
using ops::OpSpec;

struct Registry {
  ops::OpTable table;
  std::vector<std::string> names;
  std::unordered_map<std::string, const OpSpec *> by_name;

  Registry() {
    ops::add_layer_ops(table);
    ops::add_layer_tree_ops(table);
    ops::add_layer_merge_ops(table);
    ops::add_paint_ops(table);
    ops::add_geometry_ops(table);
    ops::add_selection_ops(table);
    ops::add_mask_ops(table);
    ops::add_text_ops(table);
    ops::add_shape_ops(table);
    ops::add_channel_ops(table);
    ops::add_calc_ops(table);
    ops::add_path_ops(table);
    ops::add_color_ops(table);
    ops::add_smart_ops(table);
    ops::add_deep_ops(table);
    ops::add_object_ops(table);
    for (const OpSpec &spec : table) {
      names.emplace_back(spec.name);
      by_name.emplace(spec.name, &spec);
    }
  }
};

const Registry &registry() {
  static const Registry r;
  return r;
}

void apply_one(OpContext &c, const Json &op) {
  if (!op.is_object()) {
    fail(StatusCode::InvalidArgument, "operation must be an object");
  }
  std::string name = get_string(op, "op");
  static const Json kEmpty = Json::object();
  const Json &args = has_field(op, "args") ? op["args"] : kEmpty;
  if (!args.is_object()) {
    fail(StatusCode::InvalidArgument, "args must be an object");
  }
  const auto &by_name = registry().by_name;
  auto it = by_name.find(name);
  if (it == by_name.end()) {
    fail(StatusCode::Unsupported, "unknown op " + name);
  }
  expect_only(op, {"op", "target_id", "args"}, "operation");
  if (const std::vector<const char *> *keys = op_arg_keys(name)) {
    expect_only(args, *keys);
  }
  it->second->apply(c, op, args);
}

}

bool is_binary_op(const std::string &name) {
  const auto &by_name = registry().by_name;
  auto it = by_name.find(name);
  return it != by_name.end() && it->second->binary;
}

bool op_takes_binary(const Json &op) {
  if (!op.is_object() || !op.contains("op") || !op["op"].is_string()) {
    return false;
  }
  const std::string name = op["op"].get<std::string>();
  if (is_binary_op(name)) {
    return true;
  }
  if (name == "fill.content_aware") {
    return op.contains("args") && op["args"].is_object() && op["args"].contains("sample");
  }
  return name == "stroke.apply" && op.contains("args") && op["args"].is_object() &&
         (op["args"].contains("tip") || op["args"].contains("texture") ||
          (op["args"].contains("dual") && op["args"]["dual"].is_object() && op["args"]["dual"].contains("tip")));
}

std::size_t op_binary_slots(const Json &op) {
  if (op.is_object() && op.contains("op") && op["op"] == "layer.style.set" && op.contains("args") &&
      op["args"].is_object() && op["args"].contains("style") && op["args"]["style"].is_object()) {
    const Json &style = op["args"]["style"];
    std::size_t n = 0;
    if (style.contains("pattern_overlay") && style["pattern_overlay"].is_object() &&
        style["pattern_overlay"].contains("binary_index")) {
      ++n;
    }
    if (style.contains("stroke") && style["stroke"].is_object() && style["stroke"].contains("pattern") &&
        style["stroke"]["pattern"].is_object() && style["stroke"]["pattern"].contains("binary_index")) {
      ++n;
    }
    if (style.contains("bevel_emboss") && style["bevel_emboss"].is_object() && style["bevel_emboss"].contains("texture") &&
        style["bevel_emboss"]["texture"].is_object() && style["bevel_emboss"]["texture"].contains("binary_index")) {
      ++n;
    }
    return std::max<std::size_t>(n, 1);
  }
  return 1;
}

const std::vector<std::string> &supported_ops() { return registry().names; }

TxOutcome apply_operations(const Document &doc, const Json &operations, const std::vector<BinarySlice> &binaries,
                           std::uint64_t &next_layer_id, ThreadPool &pool, int channel) {
  TxOutcome out;
  out.state = doc.state;
  OpContext c{doc, out.state, out.rects, out.mask_rects, out.touched, out.warnings, binaries, next_layer_id, pool, ""};
  for (std::size_t i = 0; i < operations.size(); ++i) {
    const Json &op = operations[i];
    std::string label = "operations[" + std::to_string(i) + "]";
    if (op.is_object() && op.contains("op") && op["op"].is_string()) {
      label += " (" + op["op"].get<std::string>() + ")";
    }
    c.prefix = label + ": ";
    try {
      const bool deep = out.state.depth == 16;
      DocState before = deep ? out.state : DocState{};
      ops::LowTwin twin = deep && ops::low_twin_op(op) ? ops::run_low_twin(c, op, apply_one) : ops::LowTwin{};
      apply_one(c, op);
      if (deep && out.state.depth == 16) {
        ops::install_low_twin(out.state, twin);
        ops::reconcile_low(before, out.state);
      }
    } catch (const Error &e) {
      throw Error(e.code(), c.prefix + e.what());
    } catch (const Json::exception &e) {
      throw Error(StatusCode::InvalidArgument, c.prefix + e.what());
    }
  }
  if (channel >= 0 && !out.state.gray) {
    ops::keep_components(doc.state, out.state, out.rects, channel, pool);
  }
  if (out.state.gray) {
    ops::keep_gray(out.state, out.rects, pool);
  }
  if (out.state.bitmap && doc.state.bitmap) {
    ops::keep_bitmap(out.state, out.rects, pool);
  }
  if (!out.state.palette.empty() && !doc.state.palette.empty()) {
    ops::keep_indexed_layers(out.state, out.rects, pool);
  }
  refresh_effects(out.state, pool);
  const std::string broken = check_tree(out.state);
  if (!broken.empty()) {
    fail(StatusCode::InternalError, "layer tree is inconsistent after the transaction: " + broken);
  }
  return out;
}

}
