#include "editor/worker/service.hpp"

#include "editor/base/fault.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/scratch.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/kernel/kernel.hpp"
#include "editor/document/precision.hpp"
#include "editor/model/blend_mode.hpp"
#include "editor/scheduler/interrupt.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/worker/methods.hpp"
#include "editor/worker/request_digest.hpp"

#include <cmath>
#include <cstdio>
#include <exception>
#include <map>
#include <new>

#ifndef EDITOR_WORKER_VERSION
#define EDITOR_WORKER_VERSION "0.0.0"
#endif

namespace editor {

namespace {

const char *simd_name() {
#if defined(__ARM_NEON)
  return "neon";
#elif defined(__AVX2__)
  return "avx2";
#elif defined(__SSE2__)
  return "sse2";
#else
  return "none";
#endif
}

Json error_body(StatusCode code, const std::string &message) {
  return Json{{"code", status_name(code)}, {"message", message}, {"retryable", status_retryable(code)}};
}

constexpr std::size_t kSlackBeforeRelief = std::size_t{32} << 20;
constexpr double kHeavyRequestMs = 50.0;

enum MethodFlag : unsigned { kPlain = 0, kHeavy = 1, kSideEffecting = 2, kRead = 4, kJob = 8, kDurable = 16 };

using MethodFn = Reply (*)(Kernel &kernel, const Json &payload, const InFrame &in);

using JobFn = JobWork (*)(Kernel &kernel, const Json &payload, const InFrame &in);

struct MethodSpec {
  MethodFn fn;
  unsigned flags;
  JobFn job = nullptr;
};

using MethodTable = std::map<std::string, MethodSpec>;

const MethodTable &method_table();

Reply handshake(Kernel &kernel, const Json &payload, const InFrame &) {
  if (has_field(payload, "protocol_versions")) {
    const Json &versions = payload["protocol_versions"];
    bool supported = false;
    if (versions.is_array()) {
      for (const Json &v : versions) {
        if (v.is_string() && v.get<std::string>() == "1.0") {
          supported = true;
        }
      }
    }
    if (!supported) {
      fail(StatusCode::Unsupported, "worker speaks protocol 1.0 only");
    }
  }
  Json result{{"protocol_version", "1.0"},
              {"worker_version", EDITOR_WORKER_VERSION},
              {"capabilities",
               {"transactions", "undo", "journal", "idempotency", "png", "jpeg", "assets", "composite", "thumbnail",
                "tiles-256", "selection", "layer-mask"}},
              {"limits",
               {{"max_json", kMaxJsonBytes},
                {"max_bin", kMaxBinBytes},
                {"tile_size", kTileSize},
                {"max_canvas", kMaxCanvas},
                {"chunk_bytes", kDefaultChunkBytes},
                {"max_chunk", kMaxChunkBytes},
                {"max_asset", kMaxAssetBytes}}},
              {"memory", {{"physical_bytes", physical_memory()}}},
              {"endianness", "little"},
              {"simd", simd_name()},
              {"threads", kernel.pool().threads()}};
  return {std::move(result), {}};
}

Reply capabilities(Kernel &, const Json &, const InFrame &) {
  Json names = Json::array();
  for (const auto &m : method_table()) {
    names.push_back(m.first);
  }
  return {Json{{"methods", std::move(names)}, {"ops", supported_ops()}, {"blend_modes", blend_mode_names()}}, {}};
}

Reply precision_report(Kernel &, const Json &, const InFrame &) { return {Json{{"ops", op_precision_json()}}, {}}; }

Reply memory_report(Kernel &, const Json &, const InFrame &) {
  const std::uint64_t physical = physical_memory();
  const std::uint64_t footprint = process_footprint();
  const HeapState heap = heap_state();
  return {Json{{"physical_bytes", physical},
               {"footprint_bytes", footprint},
               {"heap_in_use_bytes", heap.in_use},
               {"heap_reserved_bytes", heap.reserved}},
          {}};
}

Reply not_direct(Kernel &, const Json &, const InFrame &) { fail(StatusCode::InternalError, "method runs as a job"); }

const MethodTable &method_table() {
  static const MethodTable table{
      {"session.handshake", {handshake, kRead}},
      {"capabilities.list", {capabilities, kRead}},
      {"capabilities.precision", {precision_report, kRead}},
      {"system.memory", {memory_report, kRead}},
      {"job.cancel", {not_direct, kRead}},
      {"job.progress", {not_direct, kRead}},
      {"request.status", {not_direct, kRead}},
      {"document.create", {methods::document_create, kSideEffecting | kDurable}},
      {"document.duplicate", {methods::document_duplicate, kSideEffecting | kDurable}},
      {"document.open_png", {not_direct, kHeavy | kSideEffecting | kDurable | kJob, methods::document_open_png}},
      {"document.open", {not_direct, kHeavy | kSideEffecting | kDurable | kJob, methods::document_open}},
      {"document.export", {not_direct, kHeavy | kSideEffecting | kJob, methods::document_export}},
      {"asset.begin", {methods::asset_begin, kSideEffecting}},
      {"asset.chunk", {methods::asset_chunk, kPlain}},
      {"asset.commit", {methods::asset_commit, kHeavy | kSideEffecting}},
      {"asset.read", {methods::asset_read, kPlain}},
      {"asset.release", {methods::asset_release, kHeavy}},
      {"asset.profile", {methods::asset_profile, kPlain}},
      {"asset.abort", {methods::asset_release, kPlain}},
      {"document.snapshot", {methods::document_snapshot, kRead}},
      {"document.close", {methods::document_close, kHeavy}},
      {"journal.list", {methods::journal_list, kPlain}},
      {"journal.discard", {methods::journal_discard, kSideEffecting | kDurable}},
      {"journal.cleanup", {methods::journal_cleanup, kPlain}},
      {"document.recover", {methods::document_recover, kHeavy | kSideEffecting | kDurable}},
      {"document.export_png", {not_direct, kHeavy | kJob, methods::document_export_png}},
      {"layer.read", {methods::layer_read, kRead}},
      {"composite.read", {methods::composite_read, kRead}},
      {"edges.read", {methods::edges_read, kRead}},
      {"image.find_photos", {methods::find_photos, kRead}},
      {"proof.profiles", {methods::proof_profiles, kPlain}},
      {"proof.lut", {methods::proof_lut, kRead}},
      {"composite.histogram", {methods::composite_histogram, kRead}},
      {"layer.thumbnail", {methods::layer_thumbnail, kRead}},
      {"selection.read", {methods::selection_read, kRead}},
      {"mask.read", {methods::mask_read, kRead}},
      {"text.layout", {methods::text_layout, kPlain}},
      {"text.fonts", {methods::text_fonts, kPlain}},
      {"path.trace", {methods::path_trace, kRead}},
      {"channel.read", {methods::channel_read, kRead}},
      {"edit.validate", {methods::edit_validate, kPlain}},
      {"edit.commit", {not_direct, kSideEffecting | kDurable | kJob, methods::edit_commit}},
      {"edit.undo", {methods::edit_undo, kSideEffecting | kDurable}},
      {"edit.redo", {methods::edit_redo, kSideEffecting | kDurable}},
      {"edit.preview.drop", {methods::edit_preview_drop, kSideEffecting | kDurable}},
      {"edit.preview.keep", {methods::edit_preview_keep, kSideEffecting}},
      {"history.list", {methods::history_list, kRead}},
      {"history.configure", {methods::history_configure, kSideEffecting}},
      {"history.purge", {methods::history_purge, kSideEffecting}},
      {"history.snapshot", {methods::history_snapshot, kPlain}},
  };
  return table;
}

unsigned method_flags(const std::string &method) {
  auto it = method_table().find(method);
  return it == method_table().end() ? kPlain : it->second.flags;
}


double elapsed_ms(std::chrono::steady_clock::time_point since) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

const Json &payload_of(const Json &request) {
  static const Json kEmpty = Json::object();
  const Json &payload = has_field(request, "payload") ? request["payload"] : kEmpty;
  if (!payload.is_object()) {
    fail(StatusCode::InvalidArgument, "payload must be an object");
  }
  return payload;
}

const MethodSpec &lookup(const std::string &method) {
  auto handler = method_table().find(method);
  if (handler == method_table().end()) {
    fail(StatusCode::Unsupported, "unknown method " + method);
  }
  return handler->second;
}

std::string transaction_of(const Json &request) {
  if (!request.is_object() || !has_field(request, "payload") || !request["payload"].is_object()) {
    return {};
  }
  const Json &payload = request["payload"];
  if (!has_field(payload, "transaction") || !payload["transaction"].is_object()) {
    return {};
  }
  const Json &tx = payload["transaction"];
  return has_field(tx, "transaction_id") && tx["transaction_id"].is_string() ? tx["transaction_id"].get<std::string>()
                                                                             : std::string();
}

}

struct RequestEnvelope {
  std::string nested;
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
  Json request_id = nullptr;
  Json trace_id;
  bool has_trace = false;
  std::string method;
  std::string key;
  std::string digest;
  std::string document;
  // What the request names: payload.document_id, else payload.transaction.document_id, else payload.journal_id;
  // "" for none. A receipt keeps it apart from the document the request made or changed.
  std::string scope;
  bool durable = false;

  RequestStamp stamp() const {
    return durable && !key.empty() ? RequestStamp{key, method, digest, scope, {}} : RequestStamp{};
  }
};

struct Outcome {
  bool ok = false;
  bool replayed = false;
  Json body;
  Blob binary;
};

struct ServiceJob {
  InFrame frame;
  Json request;
  RequestEnvelope env;
  std::string transaction_id;
  Interrupt interrupt;
  std::function<void(Interrupt *)> run;
  std::function<Reply()> finish;
  std::exception_ptr error;
};

namespace {

void fail_with(Outcome &out, StatusCode code, const std::string &message) {
  out.ok = false;
  out.body = error_body(code, message);
  out.binary = {};
}

void absorb(Outcome &out, std::exception_ptr error) {
  try {
    std::rethrow_exception(error);
  } catch (const JournalFailure &e) {
    fail_with(out, e.code(), e.what());
    out.body["details"] = Json{{"reason", "journal"}, {"outcome", e.settled() ? "not_committed" : "unknown"}};
  } catch (const JournalReadOnly &e) {
    fail_with(out, e.code(), e.what());
    out.body["details"] = Json{{"reason", "journal"}, {"outcome", "not_committed"}, {"read_only", true}};
  } catch (const JournalCorrupt &e) {
    fail_with(out, e.code(), e.what());
    out.body["details"] = Json{{"reason", "corrupt"}, {"file", e.file}, {"offset", e.offset}, {"last_good_revision", e.revision}};
  } catch (const MemoryRefusal &e) {
    fail_with(out, e.code(), e.what());
    out.body["details"] = Json{{"reason", "memory"},
                               {"estimate_bytes", e.estimate},
                               {"available_bytes", e.available},
                               {"budget_bytes", e.budget},
                               {"estimate", e.partial ? "canvas_only" : "complete"}};
  } catch (const Error &e) {
    fail_with(out, e.code(), e.what());
  } catch (const Json::exception &e) {
    fail_with(out, StatusCode::InvalidArgument, e.what());
  } catch (const std::bad_alloc &) {
    fail_with(out, StatusCode::OutOfBudget, "out of memory");
  } catch (const std::exception &e) {
    fail_with(out, StatusCode::InternalError, e.what());
  } catch (...) {
    fail_with(out, StatusCode::InternalError, "unknown failure");
  }
}

bool request_error(std::exception_ptr error) {
  try {
    std::rethrow_exception(error);
  } catch (const Error &) {
    return true;
  } catch (const Json::exception &) {
    return true;
  } catch (...) {
    return false;
  }
}

template <typename Fn> void attempt(Outcome &out, Fn &&fn) {
  try {
    Reply reply = fn();
    out.ok = true;
    out.body = std::move(reply.result);
    out.binary = std::move(reply.binary);
  } catch (...) {
    std::exception_ptr error = std::current_exception();
    if (!request_error(error)) {
      throw;
    }
    absorb(out, error);
  }
}

}

const char kFallbackFrame[] =
    "{\"protocol_version\":\"1.0\",\"request_id\":null,\"ok\":false,\"error\":{\"code\":\"INTERNAL_ERROR\","
    "\"message\":\"worker could not build the response\",\"retryable\":false},\"worker_ms\":0}";

Json restored_receipt(const ReceiptRecord &r) {
  Json out{{"restored", true}, {"committed", true}, {"partial", true}, {"method", r.method}};
  if (r.outcome == ReceiptOutcome::Discarded) {
    out["discarded"] = r.from;
    return out;
  }
  out["document_id"] = r.document;
  out["revision"] = r.revision;
  out["journal_id"] = "j-" + std::to_string(r.revision);
  if (!r.transaction_id.empty()) {
    out["transaction_id"] = r.transaction_id;
  }
  return out;
}

Json receipt_fields(const Json &body) {
  if (body.is_object() && !body.contains("transaction_id") && body.contains("document_id") && body.contains("revision")) {
    // A create, open, duplicate or recover: the document it made.
    return Json{{"document_id", body["document_id"]}, {"revision", body["revision"]}, {"committed", true}, {"partial", true}};
  }
  if (body.is_object() && body.contains("removed") && body["removed"].is_boolean()) {
    // A discard: its retirement is on disk whatever became of the files.
    return Json{{"removed", body["removed"]}, {"committed", true}, {"partial", true}};
  }
  if (!body.is_object() || !body.contains("transaction_id") || !body.contains("revision")) {
    return Json();
  }
  Json out{{"transaction_id", body["transaction_id"]}, {"revision", body["revision"]}, {"committed", true}, {"partial", true}};
  if (body.contains("journal_id")) {
    out["journal_id"] = body["journal_id"];
  }
  return out;
}

bool side_effecting_method(const std::string &method) { return (method_flags(method) & kSideEffecting) != 0; }

Service::Service(Kernel &kernel, bool verbose) : kernel_(kernel), verbose_(verbose), spare_fallback_(kFallbackFrame) {}

void Service::remember(const std::string &key, const Cached &entry) {
  auto it = cache_.find(key);
  if (it != cache_.end()) {
    // A discard retried with its key only removes the files left over; its newer answer replaces the older one.
    if (entry.method == "journal.discard" && it->second.method == entry.method && it->second.digest == entry.digest) {
      it->second = entry;
    }
    return;
  }
  cache_[key] = entry;
  cache_order_.push_back(key);
  while (cache_order_.size() > kIdempotencyCapacity) {
    cache_.erase(cache_order_.front());
    cache_order_.pop_front();
  }
}

OutFrame Service::fallback() noexcept {
  OutFrame out;
  try {
    out.json = kFallbackFrame;
  } catch (...) {
    out.json.swap(spare_fallback_);
  }
  return out;
}

OutFrame Service::handle(const InFrame &in, ReadStatus status) noexcept {
  try {
    return respond(in, status);
  } catch (...) {
  }
  return fallback();
}

Route Service::route(const InFrame &in, ReadStatus status, std::string *key) const noexcept {
  if (status != ReadStatus::Ok) {
    return Route::Read;
  }
  try {
    const Json request = Json::parse(in.json, nullptr, false);
    if (!request.is_object() || !has_field(request, "method") || !request["method"].is_string()) {
      return Route::Read;
    }
    if (key && has_field(request, "idempotency_key") && request["idempotency_key"].is_string()) {
      *key = request["idempotency_key"].get<std::string>();
    }
    auto it = method_table().find(request["method"].get<std::string>());
    if (it == method_table().end()) {
      return Route::Read;
    }
    const unsigned flags = it->second.flags;
    return (flags & kRead) != 0 ? Route::Read : (flags & kJob) != 0 ? Route::Job : Route::Write;
  } catch (...) {
    return Route::Write;
  }
}

namespace {

Json read_envelope(const InFrame &in, ReadStatus status, RequestEnvelope &env) {
  Json request;
  if (status != ReadStatus::TooLarge || !in.json.empty()) {
    request = Json::parse(in.json, nullptr, false);
  }
  if (request.is_object()) {
    auto rid = request.find("request_id");
    if (rid != request.end()) {
      env.request_id = *rid;
    }
    auto tid = request.find("trace_id");
    if (tid != request.end()) {
      env.trace_id = *tid;
      env.has_trace = true;
    }
    auto method = request.find("method");
    if (method != request.end() && method->is_string()) {
      env.method = method->get<std::string>();
    }
  }
  return request;
}

}

Json Service::open(const InFrame &in, ReadStatus status, RequestEnvelope &env) {
  Json request = read_envelope(in, status, env);
  if (status == ReadStatus::TooLarge) {
    fail(StatusCode::OutOfBudget, "frame exceeds max_json (16 MiB) or max_bin (256 MiB)");
  }
  if (request.is_discarded() || !request.is_object()) {
    fail(StatusCode::InvalidArgument, "control message is not a JSON object");
  }
  if (!has_field(request, "protocol_version") || !request["protocol_version"].is_string() ||
      request["protocol_version"].get<std::string>() != "1.0") {
    fail(StatusCode::Unsupported, "unsupported protocol_version; this worker speaks 1.0");
  }
  if (!env.request_id.is_string() || env.request_id.get<std::string>().empty()) {
    fail(StatusCode::InvalidArgument, "request_id must be a non-empty string");
  }
  env.method = get_string(request, "method");
  if (has_field(request, "deadline_ms")) {
    double deadline = as_number(request["deadline_ms"], "deadline_ms");
    if (deadline < 0.0) {
      fail(StatusCode::InvalidArgument, "deadline_ms must be >= 0");
    }
    double waited = std::chrono::duration<double, std::milli>(env.start - in.received).count();
    if (waited >= deadline) {
      fail(StatusCode::DeadlineExceeded, "deadline of " + std::to_string(deadline) + " ms passed before start");
    }
  }
  if (side_effecting_method(env.method) && has_field(request, "idempotency_key")) {
    env.key = get_string(request, "idempotency_key");
    if (env.key.empty()) {
      fail(StatusCode::InvalidArgument, "idempotency_key must not be empty");
    }
    env.durable = (method_flags(env.method) & kDurable) != 0;
    const Json &payload = payload_of(request);
    const AssetLookup assets = [this](const std::string &lease, AssetIdentity &id) {
      (void)EDITOR_FAULT("digest.asset");
      try {
        const AssetInfo &info = kernel_.assets().info(lease);
        if (info.sha256.empty()) {
          return false;
        }
        id.sha256 = info.sha256;
        id.size = info.size;
        return true;
      } catch (const Error &) {
        return false;
      }
    };
    const CanonicalRequest canonical = canonical_request(in.json, env.method, assets);
    if (!canonical.ok()) {
      fail(canonical.missing_asset ? StatusCode::NotFound : StatusCode::InvalidArgument, canonical.error);
    }
    env.digest =
        request_digest(env.method, canonical.payload, in.binary.size(), binary_identity(kernel_.pool(), in.binary));
    // A target that is present but not a string names no document, so it can never match the one a receipt
    // belongs to: the placeholder below is not a valid id and makes such a replay a conflict.
    constexpr const char *kMalformed = "\x01malformed";
    if (payload.contains("document_id")) {
      env.document = payload["document_id"].is_string() ? payload["document_id"].get<std::string>() : kMalformed;
    }
    if (payload.contains("transaction") && payload["transaction"].is_object() &&
        payload["transaction"].contains("document_id")) {
      const Json &nested = payload["transaction"]["document_id"];
      env.nested = nested.is_string() ? nested.get<std::string>() : kMalformed;
    }
    env.scope = !env.document.empty() ? env.document : env.nested;
    if (env.scope.empty() && payload.contains("journal_id")) {
      env.scope = payload["journal_id"].is_string() ? payload["journal_id"].get<std::string>() : kMalformed;
    }
  }
  return request;
}

namespace {

Json stamp_receipt(const KeyStamp &s) {
  Json out{{"restored", true}, {"committed", true}, {"partial", true}, {"method", s.method}};
  if (s.method == "journal.discard") {
    out["discarded"] = s.result;
    return out;
  }
  out["document_id"] = s.result;
  out["revision"] = s.revision;
  out["journal_id"] = "j-" + std::to_string(s.revision);
  return out;
}

void uncertain(Outcome &out) {
  fail_with(out, StatusCode::InternalError,
            "the first request with this idempotency_key may or may not have been applied: a journal write failed "
            "and could not be rolled back. Its outcome is known after the editor restarts");
  out.body["details"] = Json{{"reason", "journal"}, {"outcome", "unknown"}};
}

// Errors that say what the request is, not what happened to it: replaying them under the same key gives the same
// answer, so they are kept. The rest left nothing behind and a retry with the same key runs again: memory,
// deadline, cancel, an internal or journal failure, and NOT_FOUND (the document may be recovered, the asset
// uploaded again).
bool terminal(const Outcome &out) {
  if (out.ok) {
    return true;
  }
  const Json &details = out.body.contains("details") ? out.body["details"] : Json();
  if (details.is_object() && details.value("reason", "") == "journal") {
    return false;
  }
  const std::string code = out.body.value("code", "");
  for (StatusCode c : {StatusCode::InvalidArgument, StatusCode::RevisionConflict, StatusCode::PermissionDenied,
                       StatusCode::Unsupported}) {
    if (code == status_name(c)) {
      return true;
    }
  }
  return false;
}

}

bool Service::replay(const RequestEnvelope &env, Outcome &out) const {
  if (env.key.empty()) {
    return false;
  }
  auto conflict = [&](const std::string &first) {
    fail_with(out, StatusCode::IdempotencyConflict,
              "idempotency_key " + env.key + " was already used for a different " + first +
                  " request; nothing was applied. Use a new key for a new request");
    out.body["details"] = Json{{"reason", "idempotency"}, {"method", first}};
    return true;
  };
  Persistence &persistence = kernel_.persistence();
  const ReceiptIndex &index = persistence.receipts();
  // The target is compared through the recover aliases, so a request naming a document by its old id still
  // matches; the result owner (a duplicate's copy, a recovered document) is never compared with it.
  auto elsewhere = [&](const std::string &scope) {
    if (scope.empty() && env.scope.empty()) {
      return false;
    }
    if (scope.empty() || env.scope.empty()) {
      return true;
    }
    const std::string owner = index.alias(scope);
    return index.alias(env.scope) != owner || (!env.nested.empty() && index.alias(env.nested) != owner);
  };
  auto differs = [&](const std::string &method, const std::string &digest, const std::string &scope) {
    return method != env.method || digest != env.digest || elsewhere(scope);
  };
  auto slot = slots_.find(env.key);
  if (slot != slots_.end()) {
    if (differs(slot->second.method, slot->second.digest, slot->second.scope)) {
      return conflict(slot->second.method);
    }
    out.replayed = true;
    if (slot->second.uncertain) {
      uncertain(out);
    } else {
      fail_with(out, StatusCode::Interrupted, "the first request with this idempotency_key is still running");
      out.body["details"] = Json{{"reason", "in_progress"}};
    }
    return true;
  }
  auto hit = cache_.find(env.key);
  if (hit != cache_.end()) {
    if (differs(hit->second.method, hit->second.digest, hit->second.scope)) {
      return conflict(hit->second.method);
    }
    if (hit->second.method == "journal.discard" && persistence.retiring(hit->second.scope)) {
      return false;
    }
    out.ok = hit->second.ok;
    out.body = hit->second.body;
    out.binary = hit->second.binary;
    out.replayed = true;
    return true;
  }
  // Every keyed request is checked against the durable records, so a key once used by a durable request is never
  // reused by another method, durable or not.
  if (const ReceiptRecord *r = index.find(env.key)) {
    if (r->key_epoch < kKeyEpoch || differs(r->method, r->digest, r->scope)) {
      return conflict(r->method);
    }
    // A committed recover runs again (it only re-attaches the document); a rejected one stays rejected.
    if ((r->method == "document.recover" && r->outcome != ReceiptOutcome::Rejected) ||
        (r->outcome == ReceiptOutcome::Discarded && persistence.retiring(r->from))) {
      return false;
    }
    out.replayed = true;
    if (r->outcome == ReceiptOutcome::Rejected) {
      fail_with(out, StatusCode::InvalidArgument, "the first request with this idempotency_key was rejected");
      out.body["code"] = r->error;
      out.body["details"] = Json{{"restored", true}};
      return true;
    }
    out.ok = true;
    out.body = restored_receipt(*r);
    return true;
  }
  const KeyStamp *s = persistence.stamp(env.key);
  if (!s) {
    return false;
  }
  if (s->salvaged) {
    // Only the key survived a damaged request-log line: whatever request it named may be on disk, and a restart
    // will not tell.
    out.replayed = true;
    fail_with(out, StatusCode::InternalError,
              "the first request with this idempotency_key may or may not have been applied: the record that would "
              "tell is damaged. Check Recover Documents before sending it again under a new key");
    out.body["details"] = Json{{"reason", "damaged"}, {"outcome", "unknown"}};
    return true;
  }
  if (differs(s->method, s->digest, s->scope)) {
    return conflict(s->method);
  }
  switch (s->state) {
  case StampState::Committed:
    if (s->method == "document.recover" || (s->method == "journal.discard" && persistence.retiring(s->result))) {
      return false;
    }
    out.replayed = true;
    out.ok = true;
    out.body = stamp_receipt(*s);
    return true;
  case StampState::Rejected:
    out.replayed = true;
    fail_with(out, StatusCode::InvalidArgument, "the first request with this idempotency_key was rejected");
    out.body["code"] = s->error;
    out.body["details"] = Json{{"restored", true}};
    return true;
  case StampState::Uncertain:
  case StampState::Reserved:
    // A reservation nobody settled (its request failed in a way that left no answer) is not proof of absence: the
    // key stays taken until a restart reads the journal.
    out.replayed = true;
    uncertain(out);
    return true;
  case StampState::Absent:
    break;
  }
  return false;
}

void Service::claim(const RequestEnvelope &env) {
  if (env.key.empty()) {
    return;
  }
  slots_[env.key] = Slot{env.method, env.digest, env.scope, false};
}

void Service::settle(const RequestEnvelope &env, Outcome &out) noexcept {
  // Only the request that claimed the key settles it; a request refused before it ran leaves no trace.
  auto slot = env.key.empty() ? slots_.end() : slots_.find(env.key);
  if (slot == slots_.end() || slot->second.uncertain || slot->second.digest != env.digest) {
    return;
  }
  try {
    Persistence &persistence = kernel_.persistence();
    if (!out.ok && env.durable) {
      // A failure after the commit record is on disk does not undo the commit: the reply is the receipt, marked
      // degraded.
      const ReceiptRecord *r = persistence.receipts().find(env.key);
      const KeyStamp *s = persistence.stamp(env.key);
      if (r && r->outcome != ReceiptOutcome::Rejected && r->digest == env.digest && r->method == env.method) {
        out = Outcome{};
        out.ok = true;
        out.body = restored_receipt(*r);
        out.body["degraded"] = true;
      } else if (s && s->state == StampState::Committed && s->digest == env.digest && s->method == env.method) {
        out = Outcome{};
        out.ok = true;
        out.body = stamp_receipt(*s);
        out.body["degraded"] = true;
      }
    }
    (void)EDITOR_FAULT("reply.keep");
    const Json &details = !out.ok && out.body.contains("details") ? out.body["details"] : Json();
    if (details.is_object() && details.value("reason", "") == "journal" && details.value("outcome", "") == "unknown") {
      // Neither applied nor refused for certain: the key stays taken until a restart reads the journal.
      slot->second.uncertain = true;
      persistence.settle_stamp(env.key, StampState::Uncertain, "");
      return;
    }
    if (terminal(out)) {
      remember(env.key, Cached{out.ok, out.body, out.binary, env.digest, env.method, env.scope});
      if (!out.ok && env.durable) {
        const std::string code = out.body["code"].get<std::string>();
        persistence.reject(env.stamp(), code);
        persistence.settle_stamp(env.key, StampState::Rejected, code);
      }
    } else if (!out.ok) {
      persistence.settle_stamp(env.key, StampState::Absent, "");
    }
  } catch (...) {
    // Settling failed part way. A reservation that is still open was neither published nor proven absent, so the
    // key stays taken as uncertain rather than being freed for a second run.
    const KeyStamp *s = kernel_.persistence().stamp(env.key);
    if (s && s->state == StampState::Reserved) {
      slot->second.uncertain = true;
    }
  }
  if (!slot->second.uncertain) {
    slots_.erase(slot);
  }
}

OutFrame Service::respond(const InFrame &in, ReadStatus status) {
  RequestEnvelope env;
  Outcome out;
  try {
    Json request = open(in, status, env);
    if (!replay(env, out)) {
      const MethodSpec &spec = lookup(env.method);
      const Json &payload = payload_of(request);
      Kernel::RequestScope scope(kernel_, env.stamp());
      claim(env);
      attempt(out, [&] {
        if (env.method == "job.cancel") {
          return Reply{cancel_ ? cancel_(payload) : Json{{"cancelled", false}}, {}};
        }
        if (env.method == "job.progress") {
          return Reply{progress_ ? progress_() : Json{{"running", false}}, {}};
        }
        if (env.method == "request.status") {
          return Reply{request_status(get_string(payload, "idempotency_key")), {}};
        }
        if (spec.job) {
          JobWork work = spec.job(kernel_, payload, in);
          work.run(nullptr);
          return work.finish();
        }
        return spec.fn(kernel_, payload, in);
      });
      settle(env, out);
    }
  } catch (...) {
    absorb(out, std::current_exception());
    settle(env, out);
  }
  return seal_committed(env, out);
}

Json Service::request_status(const std::string &key) const {
  if (key.empty()) {
    fail(StatusCode::InvalidArgument, "idempotency_key must not be empty");
  }
  auto slot = slots_.find(key);
  if (slot != slots_.end() && slot->second.uncertain) {
    // Not "unknown": that would invite a re-run, and the first attempt may be on disk.
    return Json{{"status", "uncertain"}, {"method", slot->second.method}};
  }
  if (slot != slots_.end() || (inflight_ && inflight_(key))) {
    return Json{{"status", "in_progress"}};
  }
  auto hit = cache_.find(key);
  if (hit != cache_.end()) {
    Json out{{"status", hit->second.ok ? "committed" : "rejected"}, {"method", hit->second.method}};
    const Json &body = hit->second.body;
    if (hit->second.ok) {
      for (const char *field : {"document_id", "revision", "transaction_id", "time_ms"}) {
        if (body.is_object() && body.contains(field)) {
          out[field] = body[field];
        }
      }
    } else {
      out["error"] = Json{{"code", body.value("code", "")}};
    }
    return out;
  }
  Persistence &persistence = kernel_.persistence();
  if (const ReceiptRecord *r = persistence.receipts().find(key)) {
    Json out{{"status", r->outcome == ReceiptOutcome::Rejected ? "rejected" : "committed"},
             {"method", r->method},
             {"restored", true},
             {"time_ms", r->time_ms}};
    if (r->outcome == ReceiptOutcome::Rejected) {
      out["error"] = Json{{"code", r->error}};
    } else if (r->outcome == ReceiptOutcome::Discarded) {
      out["discarded"] = r->from;
    } else {
      out["document_id"] = r->document;
      out["revision"] = r->revision;
      if (!r->transaction_id.empty()) {
        out["transaction_id"] = r->transaction_id;
      }
    }
    return out;
  }
  const KeyStamp *st = persistence.stamp(key);
  if ((!st || st->state == StampState::Absent) && persistence.absence_unproven()) {
    // The recovery folder or part of the request log could not be read, so no record is not proof of absence.
    return Json{{"status", "uncertain"}, {"reason", "unreadable"}};
  }
  if (!st || st->state == StampState::Absent) {
    // Absence is proven: nothing this key names is on disk, so the request can be sent again.
    return Json{{"status", "unknown"}};
  }
  Json out{{"method", st->method}, {"restored", true}, {"time_ms", st->time_ms}};
  if (st->state == StampState::Uncertain || st->state == StampState::Reserved) {
    out["status"] = "uncertain";
    if (st->salvaged) {
      out["reason"] = "damaged";
    }
  } else if (st->state == StampState::Rejected) {
    out["status"] = "rejected";
    out["error"] = Json{{"code", st->error}};
  } else {
    out["status"] = "committed";
    if (st->method == "journal.discard") {
      out["discarded"] = st->result;
    } else {
      out["document_id"] = st->result;
      out["revision"] = st->revision;
    }
  }
  return out;
}

OutFrame Service::seal_committed(const RequestEnvelope &env, Outcome &out) {
  Json receipt = out.ok ? receipt_fields(out.body) : Json();
  try {
    return seal(env, out);
  } catch (...) {
    if (receipt.is_null()) {
      throw;
    }
  }
  out.body = std::move(receipt);
  out.binary = {};
  return seal(env, out);
}

std::unique_ptr<ServiceJob> Service::begin(InFrame &&in, ReadStatus status, OutFrame &now) noexcept {
  try {
    auto job = std::make_unique<ServiceJob>();
    job->frame = std::move(in);
    Outcome out;
    try {
      job->request = open(job->frame, status, job->env);
      if (!replay(job->env, out)) {
        const MethodSpec &spec = lookup(job->env.method);
        const Json &payload = payload_of(job->request);
        if (!spec.job) {
          fail(StatusCode::InternalError, job->env.method + " is not a job");
        }
        Kernel::RequestScope scope(kernel_, job->env.stamp());
        claim(job->env);
        attempt(out, [&] {
          JobWork work = spec.job(kernel_, payload, job->frame);
          job->run = std::move(work.run);
          job->finish = std::move(work.finish);
          return Reply{};
        });
        if (out.ok) {
          job->transaction_id = transaction_of(job->request);
          return job;
        }
        settle(job->env, out);
      }
    } catch (...) {
      absorb(out, std::current_exception());
      settle(job->env, out);
    }
    now = seal(job->env, out);
    return nullptr;
  } catch (...) {
  }
  now = fallback();
  return nullptr;
}

OutFrame Service::finish(ServiceJob &job) noexcept {
  try {
    Outcome out;
    try {
      attempt(out, [&] {
        if (job.error) {
          std::rethrow_exception(job.error);
        }
        return job.finish();
      });
      settle(job.env, out);
    } catch (...) {
      absorb(out, std::current_exception());
      settle(job.env, out);
    }
    return seal_committed(job.env, out);
  } catch (...) {
  }
  return fallback();
}

OutFrame Service::refuse(const InFrame &in, StatusCode code, const std::string &message) noexcept {
  try {
    RequestEnvelope env;
    Outcome out;
    (void)read_envelope(in, ReadStatus::Ok, env);
    fail_with(out, code, message);
    return seal(env, out);
  } catch (...) {
  }
  return fallback();
}

OutFrame Service::seal(const RequestEnvelope &env, Outcome &out) {
  (void)EDITOR_FAULT("reply.before");
  if (!out.ok) {
    out.binary = {};
  }
  Json response{{"protocol_version", "1.0"}, {"request_id", env.request_id}};
  if (env.has_trace) {
    response["trace_id"] = env.trace_id;
  }
  response["ok"] = out.ok;
  response[out.ok ? "result" : "error"] = std::move(out.body);
  if (out.replayed) {
    response["replayed"] = true;
  }
  double ms = elapsed_ms(env.start);
  response["worker_ms"] = std::round(ms * 1000.0) / 1000.0;
  if ((method_flags(env.method) & kHeavy) != 0 || ms >= kHeavyRequestMs) {
    std::size_t trimmed = trim_scratch(0);
    if (verbose_ && trimmed > 0) {
      std::fprintf(stderr, "[editor-worker] scratch trim after %s: %zu bytes\n", env.method.c_str(), trimmed);
    }
    HeapState heap = heap_state();
    if (heap.reserved > heap.in_use + kSlackBeforeRelief) {
      std::size_t released = release_free_heap();
      if (verbose_) {
        std::fprintf(stderr, "[editor-worker] heap relief after %s: %zu bytes returned\n", env.method.c_str(),
                     released);
      }
    }
  }
  OutFrame frame;
  frame.json = response.dump(-1, ' ', false, Json::error_handler_t::replace);
  frame.binary = std::move(out.binary);
  if (verbose_) {
    std::fprintf(stderr, "[editor-worker] %s %s %.3f ms json=%zu bin=%zu\n",
                 env.method.empty() ? "?" : env.method.c_str(),
                 out.ok ? "ok" : response["error"]["code"].get<std::string>().c_str(), ms, frame.json.size(),
                 frame.binary.size);
  }
  return frame;
}

Dispatcher::Dispatcher(Service &service, ThreadPool *read_pool, Emit emit, Wake wake)
    : service_(service), read_pool_(read_pool), emit_(std::move(emit)), wake_(std::move(wake)) {
  thread_ = std::thread([this] { job_loop(); });
  try {
    service_.set_cancel([this](const Json &payload) { return cancel(payload); });
    service_.set_progress([this] { return progress(); });
    service_.set_inflight([this](const std::string &key) { return inflight(key); });
  } catch (...) {
    service_.set_cancel(nullptr);
    stop_thread();
    throw;
  }
}

Dispatcher::~Dispatcher() {
  service_.set_cancel(nullptr);
  service_.set_progress(nullptr);
  service_.set_inflight(nullptr);
  stop_thread();
}

void Dispatcher::stop_thread() noexcept {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (active_) {
      active_->interrupt.request();
    }
    stop_ = true;
  }
  changed_.notify_all();
  thread_.join();
}

void Dispatcher::job_loop() {
  for (;;) {
    ServiceJob *job = nullptr;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      changed_.wait(lock, [&] { return stop_ || queued_ != nullptr; });
      if (queued_ == nullptr) {
        return;
      }
      job = queued_;
      queued_ = nullptr;
    }
    try {
      job->run(&job->interrupt);
    } catch (...) {
      job->error = std::current_exception();
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      done_ = true;
    }
    changed_.notify_all();
    if (wake_) {
      wake_();
    }
  }
}

void Dispatcher::submit(InFrame &&in, ReadStatus status) {
  if (!active_) {
    start(std::move(in), status);
    return;
  }
  std::string key;
  if (service_.route(in, status, &key) == Route::Read) {
    ThreadPool::Redirect redirect(read_pool_);
    emit_(service_.handle(in, status));
    return;
  }
  Waiting next{std::move(in), status, std::move(key)};
  try {
    waiting_.push_back(std::move(next));
  } catch (const std::bad_alloc &) {
    emit_(service_.refuse(next.frame, StatusCode::OutOfBudget, "out of memory while queueing the request"));
  }
}

void Dispatcher::start(InFrame &&in, ReadStatus status) {
  if (service_.route(in, status) != Route::Job) {
    emit_(service_.handle(in, status));
    return;
  }
  OutFrame now;
  std::unique_ptr<ServiceJob> job = service_.begin(std::move(in), status, now);
  if (!job) {
    emit_(std::move(now));
    return;
  }
  {
    std::lock_guard<std::mutex> lock(mutex_);
    active_ = std::move(job);
    queued_ = active_.get();
    done_ = false;
  }
  changed_.notify_all();
}

void Dispatcher::poll() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!active_ || !done_) {
      return;
    }
    done_ = false;
  }
  OutFrame out = service_.finish(*active_);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    active_.reset();
  }
  emit_(std::move(out));
  while (!active_ && !waiting_.empty()) {
    Waiting next = std::move(waiting_.front());
    waiting_.pop_front();
    start(std::move(next.frame), next.status);
  }
}

void Dispatcher::drain() {
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(mutex_);
      changed_.wait(lock, [&] { return !active_ || done_; });
      if (!active_) {
        return;
      }
    }
    poll();
  }
}

bool Dispatcher::inflight(const std::string &key) const {
  if (active_ && active_->env.key == key) {
    return true;
  }
  for (const Waiting &w : waiting_) {
    if (w.key == key) {
      return true;
    }
  }
  return false;
}

Json Dispatcher::progress() const {
  if (!active_) {
    return Json{{"running", false}};
  }
  const char *stage = active_->interrupt.stage();
  Json out{{"running", true},
           {"job_id", active_->env.request_id},
           {"progress", active_->interrupt.fraction()},
           {"stage", stage ? stage : ""}};
  if (!active_->transaction_id.empty()) {
    out["transaction_id"] = active_->transaction_id;
  }
  return out;
}

Json Dispatcher::cancel(const Json &payload) {
  const std::string job_id = get_string_or(payload, "job_id", "");
  const std::string tx = get_string_or(payload, "transaction_id", "");
  if (job_id.empty() && tx.empty()) {
    fail(StatusCode::InvalidArgument, "job.cancel needs job_id or transaction_id");
  }
  auto matches = [&](const Json &request_id, const std::string &transaction_id) {
    return (!job_id.empty() && request_id.is_string() && request_id.get<std::string>() == job_id) ||
           (!tx.empty() && transaction_id == tx);
  };
  if (active_ && matches(active_->env.request_id, active_->transaction_id)) {
    active_->interrupt.request();
    return Json{{"cancelled", true}, {"state", "running"}, {"job_id", active_->env.request_id}};
  }
  for (auto it = waiting_.begin(); it != waiting_.end(); ++it) {
    const Json request = Json::parse(it->frame.json, nullptr, false);
    if (!request.is_object() || service_.route(it->frame, it->status) == Route::Read) {
      continue;
    }
    const Json request_id = request.value("request_id", Json());
    if (matches(request_id, transaction_of(request))) {
      OutFrame refused = service_.refuse(it->frame, StatusCode::Cancelled, "cancelled before it started");
      waiting_.erase(it);
      emit_(std::move(refused));
      return Json{{"cancelled", true}, {"state", "waiting"}, {"job_id", request_id}};
    }
  }
  return Json{{"cancelled", false}};
}

}
