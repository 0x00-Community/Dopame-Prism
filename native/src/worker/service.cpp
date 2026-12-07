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


constexpr std::size_t kDigestChunk = std::size_t{1} << 20;

std::string binary_digest(ThreadPool &pool, const std::vector<std::uint8_t> &binary) {
  if (binary.empty()) {
    return "";
  }
  const std::size_t chunks = (binary.size() + kDigestChunk - 1) / kDigestChunk;
  std::vector<Sha256Digest> parts(chunks);
  pool.parallel_for(chunks, [&](std::size_t i) {
    const std::size_t at = i * kDigestChunk;
    parts[i] = sha256(binary.data() + at, std::min(kDigestChunk, binary.size() - at));
  });
  Sha256 h;
  const std::string size = std::to_string(binary.size());
  h.update(size.data(), size.size());
  for (const Sha256Digest &d : parts) {
    h.update(d.data(), d.size());
  }
  return to_hex(h.finish());
}

std::string asset_digest(Kernel &kernel, const Json &id) {
  if (!id.is_string()) {
    return id.dump();
  }
  (void)EDITOR_FAULT("digest.asset");
  try {
    const std::string &sha = kernel.assets().info(id.get<std::string>()).sha256;
    if (!sha.empty()) {
      return "sha256:" + sha;
    }
  } catch (const std::exception &) {
  }
  return "lease:" + id.get<std::string>();
}

std::string payload_digest(Kernel &kernel, const std::string &method, const Json &payload,
                           const std::vector<std::uint8_t> &binary) {
  Sha256 h;
  auto put = [&h](const std::string &text) {
    h.update(text.data(), text.size());
    h.update("\n", 1);
  };
  put(method);
  if (payload.is_object()) {
    for (auto it = payload.begin(); it != payload.end(); ++it) {
      if (it.key() == "document_id") {
        continue;
      }
      put(it.key());
      if (it.key() == "transaction" && it->is_object()) {
        for (auto t = it->begin(); t != it->end(); ++t) {
          if (t.key() != "document_id") {
            put(t.key());
            put(t->dump(-1, ' ', false, Json::error_handler_t::replace));
          }
        }
      } else if (it.key() == "asset_id") {
        put(asset_digest(kernel, *it));
      } else {
        put(it->dump(-1, ' ', false, Json::error_handler_t::replace));
      }
    }
  }
  put(binary_digest(kernel.pool(), binary));
  return to_hex(h.finish());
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
  bool durable = false;

  RequestStamp stamp() const { return durable && !key.empty() ? RequestStamp{key, method, digest} : RequestStamp{}; }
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
  if (cache_.count(key)) {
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

Route Service::route(const InFrame &in, ReadStatus status) const noexcept {
  if (status != ReadStatus::Ok) {
    return Route::Read;
  }
  try {
    const Json request = Json::parse(in.json, nullptr, false);
    if (!request.is_object() || !has_field(request, "method") || !request["method"].is_string()) {
      return Route::Read;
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
    env.digest = payload_digest(kernel_, env.method, payload, in.binary);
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
  }
  return request;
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
  const ReceiptIndex &index = kernel_.persistence().receipts();
  auto elsewhere = [&](const std::string &first) {
    if (first.empty()) {
      return false;
    }
    const std::string owner = index.alias(first);
    return (!env.document.empty() && index.alias(env.document) != owner) ||
           (!env.nested.empty() && index.alias(env.nested) != owner);
  };
  auto hit = cache_.find(env.key);
  if (hit != cache_.end()) {
    if (hit->second.digest != env.digest || elsewhere(hit->second.document)) {
      return conflict(hit->second.method);
    }
    out.ok = hit->second.ok;
    out.body = hit->second.body;
    out.binary = hit->second.binary;
    out.replayed = true;
    return true;
  }
  if (!env.durable) {
    return false;
  }
  const ReceiptRecord *r = index.find(env.key);
  if (!r) {
    return false;
  }
  if (r->digest != env.digest || r->method != env.method || elsewhere(r->document)) {
    return conflict(r->method);
  }
  if (r->method == "document.recover") {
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

void Service::keep(const RequestEnvelope &env, const Outcome &out) noexcept {
  if (env.key.empty()) {
    return;
  }
  try {
    (void)EDITOR_FAULT("reply.keep");
    const bool journal = !out.ok && out.body.contains("details") && out.body["details"].value("reason", "") == "journal";
    const bool conflict = !out.ok && out.body["code"] == status_name(StatusCode::IdempotencyConflict);
    if (out.ok || (!journal && !conflict && !out.body["retryable"].get<bool>() &&
                   out.body["code"] != status_name(StatusCode::Cancelled))) {
      remember(env.key, Cached{out.ok, out.body, out.binary, env.digest, env.method, env.document});
      if (!out.ok && env.durable && out.body["code"] != status_name(StatusCode::NotFound)) {
        kernel_.persistence().reject(env.stamp(), out.body["code"].get<std::string>());
      }
    }
  } catch (...) {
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
      keep(env, out);
    }
  } catch (...) {
    absorb(out, std::current_exception());
  }
  return seal_committed(env, out);
}

Json Service::request_status(const std::string &key) const {
  if (key.empty()) {
    fail(StatusCode::InvalidArgument, "idempotency_key must not be empty");
  }
  if (inflight_ && inflight_(key)) {
    return Json{{"status", "in_progress"}};
  }
  auto hit = cache_.find(key);
  if (hit != cache_.end()) {
    Json out{{"status", hit->second.ok ? "committed" : "rejected"}, {"method", hit->second.method}};
    const Json &body = hit->second.body;
    if (hit->second.ok) {
      for (const char *field : {"document_id", "revision", "transaction_id"}) {
        if (body.is_object() && body.contains(field)) {
          out[field] = body[field];
        }
      }
    } else {
      out["error"] = Json{{"code", body.value("code", "")}};
    }
    return out;
  }
  const ReceiptRecord *r = kernel_.persistence().receipts().find(key);
  if (!r) {
    return Json{{"status", "unknown"}};
  }
  Json out{{"status", r->outcome == ReceiptOutcome::Rejected ? "rejected" : "committed"},
           {"method", r->method},
           {"restored", true}};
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
        keep(job->env, out);
      }
    } catch (...) {
      absorb(out, std::current_exception());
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
      keep(job.env, out);
    } catch (...) {
      absorb(out, std::current_exception());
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
  if (service_.route(in, status) == Route::Read) {
    ThreadPool::Redirect redirect(read_pool_);
    emit_(service_.handle(in, status));
    return;
  }
  Waiting next{std::move(in), status};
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
    const Json request = Json::parse(w.frame.json, nullptr, false);
    if (request.is_object() && request.value("idempotency_key", Json()) == key) {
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
