#include "editor/document/kernel/receipts.hpp"

#include <utility>

namespace editor {

namespace {

std::size_t text_bytes(const std::string &s) { return sizeof(std::string) + (s.capacity() > 15 ? s.capacity() + 1 : 0); }

}

const char *outcome_name(ReceiptOutcome outcome) {
  switch (outcome) {
  case ReceiptOutcome::Committed:
    return "committed";
  case ReceiptOutcome::Rejected:
    return "rejected";
  case ReceiptOutcome::Discarded:
    return "discarded";
  }
  return "committed";
}

Json request_json(const RequestStamp &stamp) {
  return Json{{"idempotency_key", stamp.key},
              {"method", stamp.method},
              {"payload_sha256", stamp.digest},
              {"key_epoch", kKeyEpoch}};
}

Json receipt_json(const ReceiptRecord &r) {
  Json out{{"idempotency_key", r.key},   {"method", r.method},     {"payload_sha256", r.digest},
           {"outcome", outcome_name(r.outcome)}, {"revision", r.revision}, {"time_ms", r.time_ms}};
  if (!r.transaction_id.empty()) {
    out["transaction_id"] = r.transaction_id;
  }
  if (!r.document.empty()) {
    out["document_id"] = r.document;
  }
  if (!r.from.empty()) {
    out["from"] = r.from;
  }
  if (!r.error.empty()) {
    out["error_code"] = r.error;
  }
  if (!r.fingerprint.empty()) {
    out["journal_sha256"] = r.fingerprint;
  }
  if (!r.journal.empty()) {
    out["journal"] = r.journal;
  }
  if (r.key_epoch > 0) {
    out["key_epoch"] = r.key_epoch;
  }
  return out;
}

namespace {

bool outcome_from_json(const Json &j, ReceiptOutcome &out) {
  if (!j.contains("outcome")) {
    out = ReceiptOutcome::Committed;
    return true;
  }
  const Json &v = j["outcome"];
  if (!v.is_string()) {
    return false;
  }
  const std::string name = v.get<std::string>();
  for (ReceiptOutcome o : {ReceiptOutcome::Committed, ReceiptOutcome::Rejected, ReceiptOutcome::Discarded}) {
    if (name == outcome_name(o)) {
      out = o;
      return true;
    }
  }
  return false;
}

}

bool receipt_from_json(const Json &j, ReceiptRecord &out) {
  if (!j.is_object() || !j.contains("idempotency_key") || !j["idempotency_key"].is_string() || !j.contains("method") ||
      !j["method"].is_string() || !j.contains("payload_sha256") || !j["payload_sha256"].is_string()) {
    return false;
  }
  out.key = j["idempotency_key"].get<std::string>();
  out.method = j["method"].get<std::string>();
  out.digest = j["payload_sha256"].get<std::string>();
  if (!outcome_from_json(j, out.outcome)) {
    return false;
  }
  if (j.contains("revision") &&
      !(j["revision"].is_number_unsigned() || (j["revision"].is_number_integer() && j["revision"].get<std::int64_t>() >= 0))) {
    return false;
  }
  out.revision = j.contains("revision") ? j["revision"].get<std::uint64_t>() : 0;
  if (j.contains("time_ms") &&
      (!j["time_ms"].is_number_integer() ||
       (j["time_ms"].is_number_unsigned() && j["time_ms"].get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())))) {
    return false;
  }
  out.time_ms = j.contains("time_ms") ? j["time_ms"].get<std::int64_t>() : 0;
  out.transaction_id = j.contains("transaction_id") && j["transaction_id"].is_string() ? j["transaction_id"].get<std::string>() : "";
  out.document = j.contains("document_id") && j["document_id"].is_string() ? j["document_id"].get<std::string>() : "";
  out.from = j.contains("from") && j["from"].is_string() ? j["from"].get<std::string>() : "";
  out.error = j.contains("error_code") && j["error_code"].is_string() ? j["error_code"].get<std::string>() : "";
  out.fingerprint = j.contains("journal_sha256") && j["journal_sha256"].is_string() ? j["journal_sha256"].get<std::string>() : "";
  out.journal = j.contains("journal") && j["journal"].is_string() ? j["journal"].get<std::string>() : "";
  out.key_epoch = 0;
  if (j.contains("key_epoch")) {
    const Json &e = j["key_epoch"];
    if (!e.is_number_integer() || e.get<std::int64_t>() < 0 || e.get<std::int64_t>() > 1000000) {
      return false;
    }
    out.key_epoch = static_cast<int>(e.get<std::int64_t>());
  }
  return !out.key.empty();
}

void ReceiptIndex::forget(const std::string &key, const std::string &owner) {
  auto it = by_key_.find(key);
  if (it != by_key_.end() && it->second.document == owner) {
    by_key_.erase(it);
  }
}

void ReceiptIndex::add(const std::string &journal, ReceiptRecord record) {
  record.document = journal;
  if (!record.from.empty() && record.from != journal) {
    aliases_[record.from] = journal;
  }
  std::deque<std::string> &window = windows_[journal];
  const std::string key = record.key;
  auto it = by_key_.find(key);
  if (it == by_key_.end() || it->second.document != journal) {
    window.push_back(key);
  }
  by_key_[key] = std::move(record);
  while (window.size() > kReceiptWindow) {
    forget(window.front(), journal);
    window.pop_front();
  }
}

void ReceiptIndex::log(ReceiptRecord record) {
  auto it = by_key_.find(record.key);
  if (it != by_key_.end() && it->second.outcome == ReceiptOutcome::Committed) {
    return;
  }
  record.document.clear();
  if (it == by_key_.end()) {
    logged_.push_back(record.key);
  }
  const std::string key = record.key;
  by_key_[key] = std::move(record);
  while (logged_.size() > kReceiptWindow) {
    forget(logged_.front(), "");
    logged_.pop_front();
  }
}

const ReceiptRecord *ReceiptIndex::find(const std::string &key) const {
  auto it = by_key_.find(key);
  return it == by_key_.end() ? nullptr : &it->second;
}

Json ReceiptIndex::window_json(const std::string &journal) const {
  Json out = Json::array();
  auto it = windows_.find(journal);
  if (it == windows_.end()) {
    return out;
  }
  for (const std::string &key : it->second) {
    const ReceiptRecord *r = find(key);
    if (r && r->document == journal) {
      Json j = receipt_json(*r);
      j.erase("document_id");
      out.push_back(std::move(j));
    }
  }
  return out;
}

void ReceiptIndex::rename(const std::string &from, const std::string &to) {
  auto it = windows_.find(from);
  if (it == windows_.end()) {
    aliases_[from] = to;
    flatten(from, to);
    return;
  }
  std::deque<std::string> keys = std::move(it->second);
  windows_.erase(it);
  for (const std::string &key : keys) {
    auto r = by_key_.find(key);
    if (r != by_key_.end() && r->second.document == from) {
      r->second.document = to;
    }
  }
  std::deque<std::string> &into = windows_[to];
  into.insert(into.begin(), keys.begin(), keys.end());
  aliases_[from] = to;
  flatten(from, to);
}

void ReceiptIndex::flatten(const std::string &from, const std::string &to) {
  // Every earlier name points straight at the newest one, so a document recovered many times still resolves in one
  // step however long its history of names is.
  for (auto &kv : aliases_) {
    if (kv.second == from) {
      kv.second = to;
    }
  }
  auto self = aliases_.find(to);
  if (self != aliases_.end() && self->second == to) {
    aliases_.erase(self);
  }
}

void ReceiptIndex::drop(const std::string &journal) {
  auto it = windows_.find(journal);
  if (it == windows_.end()) {
    return;
  }
  for (const std::string &key : it->second) {
    forget(key, journal);
  }
  windows_.erase(it);
}

std::string ReceiptIndex::alias(const std::string &journal) const {
  std::string at = journal;
  for (std::size_t hops = 0; hops < 64; ++hops) {
    auto it = aliases_.find(at);
    if (it == aliases_.end()) {
      return at;
    }
    at = it->second;
  }
  return at;
}

std::size_t ReceiptIndex::bytes() const {
  std::size_t total = 0;
  for (const auto &kv : by_key_) {
    const ReceiptRecord &r = kv.second;
    total += text_bytes(kv.first) + sizeof(ReceiptRecord) + text_bytes(r.key) + text_bytes(r.method) + text_bytes(r.digest) +
             text_bytes(r.document) + text_bytes(r.from) + text_bytes(r.transaction_id) + text_bytes(r.error) + text_bytes(r.fingerprint) + text_bytes(r.journal) +
             2 * sizeof(void *);
  }
  for (const auto &kv : windows_) {
    total += text_bytes(kv.first);
    for (const std::string &key : kv.second) {
      total += text_bytes(key);
    }
  }
  for (const std::string &key : logged_) {
    total += text_bytes(key);
  }
  return total;
}

}
