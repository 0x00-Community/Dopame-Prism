#pragma once

#include "editor/base/json_types.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace editor {

struct RequestStamp {
  std::string key;
  std::string method;
  std::string digest;
  bool empty() const { return key.empty(); }
};

enum class ReceiptOutcome : std::uint8_t { Committed, Rejected, Discarded };

struct ReceiptRecord {
  std::string key;
  std::string method;
  std::string digest;
  ReceiptOutcome outcome = ReceiptOutcome::Committed;
  std::string document;
  std::string from;
  std::uint64_t revision = 0;
  std::string transaction_id;
  std::string error;
  std::string fingerprint;
  std::string journal;
  std::int64_t time_ms = 0;
  int key_epoch = 0;
};

constexpr std::size_t kReceiptWindow = 4096;
constexpr int kKeyEpoch = 1;

Json receipt_json(const ReceiptRecord &r);
bool receipt_from_json(const Json &j, ReceiptRecord &out);
Json request_json(const RequestStamp &stamp);
const char *outcome_name(ReceiptOutcome outcome);

class ReceiptIndex {
public:
  void add(const std::string &journal, ReceiptRecord record);
  void log(ReceiptRecord record);
  const ReceiptRecord *find(const std::string &key) const;
  Json window_json(const std::string &journal) const;
  void rename(const std::string &from, const std::string &to);
  void drop(const std::string &journal);
  std::string alias(const std::string &journal) const;
  std::size_t size() const { return by_key_.size(); }
  std::size_t bytes() const;

private:
  void forget(const std::string &key, const std::string &owner);
  void flatten(const std::string &from, const std::string &to);

  std::unordered_map<std::string, ReceiptRecord> by_key_;
  std::unordered_map<std::string, std::deque<std::string>> windows_;
  std::deque<std::string> logged_;
  std::unordered_map<std::string, std::string> aliases_;
};

}
