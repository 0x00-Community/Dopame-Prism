#include "editor/document/kernel/persistence.hpp"

#include "editor/assets/store/journal.hpp"
#include "editor/document/kernel/journal_layout.hpp"
#include "kernel_internal.hpp"
#include "request_stamps.hpp"

#include <cstdint>
#include <cstdio>

namespace editor {

using namespace kernel_internal;

namespace request_stamps {

const char *state_name(StampState s) {
  switch (s) {
  case StampState::Reserved:
    return "reserved";
  case StampState::Committed:
    return "committed";
  case StampState::Rejected:
    return "rejected";
  case StampState::Absent:
    return "absent";
  case StampState::Uncertain:
    return "uncertain";
  }
  return "reserved";
}

Json reserve_json(const KeyStamp &s) {
  return Json{{"kind", "reserve"},       {"idempotency_key", s.key}, {"method", s.method},  {"payload_sha256", s.digest},
              {"scope", s.scope},        {"journal", s.journal},     {"result", s.result},  {"time_ms", s.time_ms},
              {"key_epoch", kKeyEpoch}};
}

Json stamp_json(const KeyStamp &s) {
  Json out{{"kind", "stamp"},        {"idempotency_key", s.key}, {"method", s.method}, {"payload_sha256", s.digest},
           {"scope", s.scope},       {"journal", s.journal},     {"result", s.result}, {"state", state_name(s.state)},
           {"revision", s.revision}, {"time_ms", s.time_ms},     {"key_epoch", kKeyEpoch}};
  if (!s.error.empty()) {
    out["error_code"] = s.error;
  }
  return out;
}

namespace {

bool text(const Json &j, const char *name, std::string &out, bool required) {
  if (!j.contains(name)) {
    return !required;
  }
  if (!j[name].is_string()) {
    return false;
  }
  out = j[name].get<std::string>();
  return true;
}

}

bool stamp_from_json(const Json &j, KeyStamp &out) {
  if (!j.is_object()) {
    return false;
  }
  const std::string kind = j.value("kind", "");
  if (!text(j, "idempotency_key", out.key, true) || out.key.empty() || !text(j, "method", out.method, true) ||
      !text(j, "payload_sha256", out.digest, true) || !text(j, "scope", out.scope, true) ||
      !text(j, "journal", out.journal, true) || !text(j, "result", out.result, false) ||
      !text(j, "error_code", out.error, false)) {
    return false;
  }
  if (j.contains("time_ms")) {
    const Json &t = j["time_ms"];
    if (!t.is_number_integer() || (t.is_number_unsigned() && t.get<std::uint64_t>() > static_cast<std::uint64_t>(INT64_MAX))) {
      return false;
    }
    out.time_ms = t.get<std::int64_t>();
  }
  if (kind == "reserve") {
    out.state = StampState::Reserved;
    return true;
  }
  if (kind != "stamp") {
    return false;
  }
  if (j.contains("revision")) {
    const Json &r = j["revision"];
    if (!(r.is_number_unsigned() || (r.is_number_integer() && r.get<std::int64_t>() >= 0))) {
      return false;
    }
    out.revision = r.get<std::uint64_t>();
  }
  std::string state;
  if (!text(j, "state", state, true)) {
    return false;
  }
  for (StampState s : {StampState::Committed, StampState::Rejected, StampState::Uncertain}) {
    if (state == state_name(s)) {
      out.state = s;
      return true;
    }
  }
  return false;
}

}

using namespace request_stamps;

KeyStamp &Persistence::stamp_slot(const RequestStamp &request, const std::string &journal, const std::string &result) {
  KeyStamp s;
  s.key = request.key;
  s.method = request.method;
  s.digest = request.digest;
  s.scope = request.scope;
  s.journal = journal;
  s.result = result;
  s.time_ms = now_ms();
  KeyStamp &slot = stamps_[request.key];
  slot = std::move(s);
  return slot;
}

void Persistence::reserve(RequestStamp &request, const std::string &result) {
  if (request.empty()) {
    return;
  }
  if (request.journal.empty()) {
    request.journal = new_journal_uuid();
  }
  KeyStamp planned;
  planned.key = request.key;
  planned.method = request.method;
  planned.digest = request.digest;
  planned.scope = request.scope;
  planned.journal = request.journal;
  planned.result = result;
  planned.time_ms = now_ms();
  const std::string line = dump_line(reserve_json(planned));
  auto [it, fresh] = stamps_.try_emplace(request.key);
  try {
    ensure_epoch();
    // The fence is on disk before anything the request creates: after a crash, either the journal it names holds
    // the commit record, or the request is known not to have happened.
    journal_.append_request(line, true, "reserve.synced");
  } catch (const JournalFailure &e) {
    if (fresh) {
      stamps_.erase(it);
    }
    // Nothing the request makes exists yet, so whatever became of the fence line the request was not applied.
    throw JournalFailure(std::string(e.what()) + "; the request was not applied", true);
  } catch (...) {
    if (fresh) {
      stamps_.erase(it);
    }
    throw;
  }
  it->second = std::move(planned);
}

const KeyStamp *Persistence::stamp(const std::string &key) const {
  auto it = stamps_.find(key);
  return it == stamps_.end() ? nullptr : &it->second;
}

void Persistence::settle_stamp(const std::string &key, StampState state, const std::string &error) noexcept {
  auto it = stamps_.find(key);
  if (it == stamps_.end() || it->second.state == StampState::Committed) {
    return;
  }
  try {
    it->second.state = state;
    it->second.error = error;
    if (state == StampState::Rejected) {
      // Best effort: losing it leaves the reservation without a commit, which a restart reads as not applied, and
      // the same request is refused again.
      journal_.append_request(dump_line(stamp_json(it->second)), false, nullptr);
    }
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] the outcome of request %s was not logged: %s\n", key.c_str(), e.what());
  } catch (...) {
  }
}

std::vector<std::string> Persistence::committed_stamps(const std::string &journal) const {
  std::vector<std::string> out;
  for (const auto &kv : stamps_) {
    if (kv.second.journal == journal && kv.second.state == StampState::Committed) {
      out.push_back(kv.first);
    }
  }
  return out;
}

}
