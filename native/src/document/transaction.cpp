#include "editor/document/transaction.hpp"

#include "editor/base/endian.hpp"
#include "editor/document/args.hpp"

#include <string>
#include <vector>

namespace editor {

void check_canvas(std::int64_t width, std::int64_t height, const std::string &what) {
  if (width < 1 || height < 1) {
    fail(StatusCode::InvalidArgument, what + " width and height must be >= 1");
  }
  if (width > kMaxCanvas || height > kMaxCanvas) {
    fail(StatusCode::OutOfBudget, what + " larger than max_canvas " + std::to_string(kMaxCanvas));
  }
}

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

int parse_tx_channel(const Json &tx) {
  if (!has_field(tx, "channel")) {
    return -1;
  }
  const std::string name = get_string(tx, "channel");
  if (name == "red") {
    return 0;
  }
  if (name == "green") {
    return 1;
  }
  if (name == "blue") {
    return 2;
  }
  fail(StatusCode::InvalidArgument, "transaction.channel must be \"red\", \"green\" or \"blue\"");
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
    if (op_takes_binary(op)) {
      binary_ops += op_binary_slots(op);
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
  std::uint32_t count = load_le32(binary.data());
  std::size_t pos = 4;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (binary.size() - pos < 4) {
      fail(StatusCode::InvalidArgument, "binary container: truncated length");
    }
    std::uint32_t len = load_le32(binary.data() + pos);
    pos += 4;
    if (binary.size() - pos < len) {
      fail(StatusCode::InvalidArgument, "binary container: truncated entry");
    }
    out.push_back({binary.data() + pos, len});
    pos += len;
  }
  return out;
}

}
