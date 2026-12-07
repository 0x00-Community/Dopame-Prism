#pragma once

#include "editor/base/json_types.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace editor {

// The identity of a keyed durable request: its key, method, payload digest and target (`scope`, the document it
// names, "" for none). `journal` is the journal UUID its reservation proposed for the result (create, open,
// duplicate, recover); the commit uses exactly that journal.
struct RequestStamp {
  std::string key;
  std::string method;
  std::string digest;
  std::string scope;
  std::string journal;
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
  std::string scope;
};

constexpr std::size_t kReceiptWindow = 4096;
// 2: payload_sha256 is the canonical digest (request_digest.hpp) and every stamp carries its `scope`.
constexpr int kKeyEpoch = 2;

class ReceiptIndex;

// A receipt prepared before the commit record is written: every allocation the index needs is made here, so that
// publishing it once the record is on disk cannot fail. Dropped unpublished, it leaves the index as it was.
class StagedReceipt {
public:
  StagedReceipt() = default;
  StagedReceipt(StagedReceipt &&other) noexcept;
  StagedReceipt &operator=(StagedReceipt &&other) noexcept;
  StagedReceipt(const StagedReceipt &) = delete;
  StagedReceipt &operator=(const StagedReceipt &) = delete;
  ~StagedReceipt();
  bool live() const { return index_ != nullptr; }
  ReceiptRecord &record() { return node_.mapped(); }

private:
  friend class ReceiptIndex;
  ReceiptIndex *index_ = nullptr;
  std::string journal_;
  std::unordered_map<std::string, ReceiptRecord>::node_type node_;
  bool pushed_ = false;
};

Json receipt_json(const ReceiptRecord &r);
bool receipt_from_json(const Json &j, ReceiptRecord &out);
Json request_json(const RequestStamp &stamp);
const char *outcome_name(ReceiptOutcome outcome);

class ReceiptIndex {
public:
  void add(const std::string &journal, ReceiptRecord record);
  StagedReceipt stage(const std::string &journal, ReceiptRecord record);
  void publish(StagedReceipt &staged) noexcept;
  void unstage(StagedReceipt &staged) noexcept;
  void log(ReceiptRecord record);
  const ReceiptRecord *find(const std::string &key) const;
  Json window_json(const std::string &journal) const;
  void rename(const std::string &from, const std::string &to);
  void drop(const std::string &journal);
  std::string alias(const std::string &journal) const;
  std::size_t size() const { return by_key_.size(); }
  std::size_t bytes() const;

private:
  friend class StagedReceipt;
  void forget(const std::string &key, const std::string &owner) noexcept;
  void trim(std::deque<std::string> &window, const std::string &journal) noexcept;
  void flatten(const std::string &from, const std::string &to);

  std::unordered_map<std::string, ReceiptRecord> by_key_;
  std::unordered_map<std::string, std::deque<std::string>> windows_;
  std::deque<std::string> logged_;
  std::unordered_map<std::string, std::string> aliases_;
};

}
