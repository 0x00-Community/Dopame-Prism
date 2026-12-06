#include "op_context_internal.hpp"

#include "editor/document/args/args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/precision.hpp"

#include <algorithm>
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

const OpSpec *find_op(const std::string &name) {
  const auto &by_name = registry().by_name;
  auto it = by_name.find(name);
  return it == by_name.end() ? nullptr : it->second;
}

const Json &empty_args() {
  static const Json kEmpty = Json::object();
  return kEmpty;
}

std::size_t binary_slots(const Json &op) {
  if (!op.is_object() || !op.contains("op") || !op["op"].is_string()) {
    return 0;
  }
  const OpSpec *spec = find_op(op["op"].get<std::string>());
  if (!spec) {
    return 0;
  }
  const bool object_args = op.contains("args") && op["args"].is_object();
  return spec->binary_slots(object_args ? op["args"] : empty_args());
}

void apply_one(OpContext &c, const Json &op) {
  if (!op.is_object()) {
    fail(StatusCode::InvalidArgument, "operation must be an object");
  }
  std::string name = get_string(op, "op");
  const Json &args = has_field(op, "args") ? op["args"] : empty_args();
  if (!args.is_object()) {
    fail(StatusCode::InvalidArgument, "args must be an object");
  }
  const OpSpec *spec = find_op(name);
  if (!spec) {
    fail(StatusCode::Unsupported, "unknown op " + name);
  }
  expect_only(op, {"op", "target_id", "args"}, "operation");
  expect_only(args, spec->keys);
  spec->apply(c, op, args);
}

void add_note(std::vector<PrecisionNote> &notes, const std::string &op, const char *when, const char *loss) {
  for (const PrecisionNote &n : notes) {
    if (n.op == op && n.loss == loss) {
      return;
    }
  }
  notes.push_back(PrecisionNote{op, when, loss});
}

void note_precision(std::vector<PrecisionNote> &notes, const Json &op, bool eight_bit_write) {
  if (!op.is_object() || !op.contains("op") || !op["op"].is_string()) {
    return;
  }
  const std::string name = op["op"].get<std::string>();
  const OpPrecision *decl = find_op_precision(name);
  if (!decl || decl->writes != Writes::Pixels) {
    return;
  }
  const Json &args = op.contains("args") && op["args"].is_object() ? op["args"] : empty_args();
  const PrecisionPath *p = select_precision_path(*decl, args, 16);
  if (p && p->loss[0] != '\0' && (eight_bit_write || !low_from_high(p->low))) {
    add_note(notes, name, p->when, p->loss);
  } else if (eight_bit_write) {
    const PrecisionPath *f = fallback_precision_path(*decl);
    add_note(notes, name, f ? f->when : "undeclared", f ? f->loss : "computed at 8 bits per channel");
  }
}

}

bool is_binary_op(const std::string &name) {
  const OpSpec *spec = find_op(name);
  return spec && spec->binary_slots(empty_args()) > 0;
}

bool op_takes_binary(const Json &op) { return binary_slots(op) > 0; }

std::size_t op_binary_slots(const Json &op) { return std::max<std::size_t>(binary_slots(op), 1); }

const std::vector<std::string> &supported_ops() { return registry().names; }

const std::vector<const char *> *op_arg_keys(const std::string &op) {
  const OpSpec *spec = find_op(op);
  return spec ? &spec->keys : nullptr;
}

const std::vector<std::string> &incomplete_arg_ops() {
  static const std::vector<std::string> kIncomplete = {};
  return kIncomplete;
}

TxOutcome apply_operations(const Document &doc, const Json &operations, const std::vector<BinarySlice> &binaries,
                           std::uint64_t &next_layer_id, ThreadPool &pool, TextEngine &typeset, int channel) {
  check_operations(operations, doc.state.depth);
  TxOutcome out;
  out.state = doc.state;
  OpContext c{doc, out.state, out.rects, out.mask_rects, out.touched, out.warnings, binaries, next_layer_id, pool,
              typeset, ""};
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
      ops::finish_smart_edits(c);
      if (deep && out.state.depth == 16) {
        ops::install_low_twin(out.state, twin);
        note_precision(out.precision, op, ops::reconcile_low(before, out.state, pool) > 0);
      }
    } catch (const Error &e) {
      throw Error(e.code(), c.prefix + e.what());
    } catch (const Json::exception &e) {
      throw Error(StatusCode::InvalidArgument, c.prefix + e.what());
    }
  }
  ops::settle_shapes_in_pixels(c, doc.state);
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
