#include "editor/transaction.hpp"

#include "editor/style_args.hpp"

#include "ops/op_context.hpp"

#include "editor/args.hpp"
#include "editor/layer_tree.hpp"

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
    ops::add_paint_ops(table);
    ops::add_geometry_ops(table);
    ops::add_selection_ops(table);
    ops::add_mask_ops(table);
    ops::add_text_ops(table);
    ops::add_shape_ops(table);
    ops::add_channel_ops(table);
    ops::add_path_ops(table);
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
  it->second->apply(c, op, args);
}

std::uint32_t read_u32(const std::uint8_t *p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

}

bool is_binary_op(const std::string &name) {
  const auto &by_name = registry().by_name;
  auto it = by_name.find(name);
  return it != by_name.end() && it->second->binary;
}

const std::vector<std::string> &supported_ops() { return registry().names; }

TxHeader parse_transaction(const Json &tx, const std::string &document_id) {
  if (!tx.is_object()) {
    fail(StatusCode::InvalidArgument, "transaction must be an object");
  }
  if (has_field(tx, "schema_version") && get_string(tx, "schema_version") != "1.0") {
    fail(StatusCode::InvalidArgument, "transaction.schema_version must be \"1.0\"");
  }
  TxHeader h;
  h.transaction_id = get_string(tx, "transaction_id");
  if (h.transaction_id.empty()) {
    fail(StatusCode::InvalidArgument, "transaction_id must not be empty");
  }
  if (has_field(tx, "document_id") && get_string(tx, "document_id") != document_id) {
    fail(StatusCode::InvalidArgument, "transaction.document_id does not match payload.document_id");
  }
  std::int64_t rev = get_int(tx, "expected_revision");
  if (rev < 0) {
    fail(StatusCode::InvalidArgument, "expected_revision must be >= 0");
  }
  h.expected_revision = static_cast<std::uint64_t>(rev);
  h.origin = get_string(tx, "origin");
  if (h.origin != "human" && h.origin != "agent" && h.origin != "automation" && h.origin != "plugin") {
    fail(StatusCode::InvalidArgument, "origin must be human, agent, automation or plugin");
  }
  h.label = get_string_or(tx, "label", "");
  const Json &ops = require_field(tx, "operations");
  if (!ops.is_array() || ops.empty()) {
    fail(StatusCode::InvalidArgument, "operations must be a non-empty array");
  }
  return h;
}

void check_policy(const Json &tx, const TxHeader &header) {
  if (!has_field(tx, "policy")) {
    fail(StatusCode::PermissionDenied, "transaction has no policy");
  }
  const Json &policy = tx["policy"];
  if (!policy.is_object()) {
    fail(StatusCode::InvalidArgument, "policy must be an object");
  }
  bool write = false;
  if (has_field(policy, "scopes")) {
    const Json &scopes = policy["scopes"];
    if (!scopes.is_array()) {
      fail(StatusCode::InvalidArgument, "policy.scopes must be an array");
    }
    for (const Json &s : scopes) {
      if (s.is_string() && s.get<std::string>() == "document:write") {
        write = true;
      }
    }
  }
  if (!write) {
    fail(StatusCode::PermissionDenied, "principal lacks scope document:write");
  }
  bool approved = has_field(policy, "approved") && policy["approved"].is_boolean() && policy["approved"].get<bool>();
  if (header.origin == "agent" && !approved) {
    fail(StatusCode::PermissionDenied, "agent transactions require approved: true");
  }
}

std::vector<BinarySlice> split_binaries(const Json &operations, const std::vector<std::uint8_t> &binary) {
  std::size_t binary_ops = 0;
  for (const Json &op : operations) {
    if (op.is_object() && op.contains("op") && op["op"].is_string() && is_binary_op(op["op"].get<std::string>())) {
      ++binary_ops;
    }
  }
  std::vector<BinarySlice> out;
  if (binary_ops == 0) {
    return out;
  }
  if (binary_ops == 1) {
    out.push_back({binary.data(), binary.size()});
    return out;
  }
  if (binary.size() < 4) {
    fail(StatusCode::InvalidArgument, "binary container: missing count");
  }
  std::uint32_t count = read_u32(binary.data());
  std::size_t pos = 4;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (binary.size() - pos < 4) {
      fail(StatusCode::InvalidArgument, "binary container: truncated length");
    }
    std::uint32_t len = read_u32(binary.data() + pos);
    pos += 4;
    if (binary.size() - pos < len) {
      fail(StatusCode::InvalidArgument, "binary container: truncated entry");
    }
    out.push_back({binary.data() + pos, len});
    pos += len;
  }
  return out;
}

TxOutcome apply_operations(const Document &doc, const Json &operations, const std::vector<BinarySlice> &binaries,
                           std::uint64_t &next_layer_id, ThreadPool &pool) {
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
      apply_one(c, op);
    } catch (const Error &e) {
      throw Error(e.code(), c.prefix + e.what());
    } catch (const Json::exception &e) {
      throw Error(StatusCode::InvalidArgument, c.prefix + e.what());
    }
  }
  refresh_effects(out.state, pool);
  const std::string broken = check_tree(out.state);
  if (!broken.empty()) {
    fail(StatusCode::InternalError, "layer tree is inconsistent after the transaction: " + broken);
  }
  return out;
}

}
