#include "editor/worker/service.hpp"

#include "editor/base/memory.hpp"
#include "editor/document/args.hpp"
#include "editor/document/asset_args.hpp"
#include "editor/document/kernel.hpp"
#include "editor/operators/blend.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cmath>
#include <cstdio>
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

enum MethodFlag : unsigned { kPlain = 0, kHeavy = 1, kSideEffecting = 2 };

using MethodFn = Reply (*)(Kernel &kernel, const Json &payload, const InFrame &in);

struct MethodSpec {
  MethodFn fn;
  unsigned flags;
};

using MethodTable = std::map<std::string, MethodSpec>;

const MethodTable &methods();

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
              {"endianness", "little"},
              {"simd", simd_name()},
              {"threads", kernel.pool().threads()}};
  return {std::move(result), {}};
}

Reply capabilities(Kernel &, const Json &, const InFrame &) {
  Json names = Json::array();
  for (const auto &m : methods()) {
    names.push_back(m.first);
  }
  return {Json{{"methods", std::move(names)}, {"ops", supported_ops()}, {"blend_modes", blend_mode_names()}}, {}};
}

Reply release_asset(Kernel &k, const Json &p, const InFrame &) {
  k.assets().release(get_string(p, "asset_id"));
  return Reply{Json::object(), {}};
}

const MethodTable &methods() {
  static const MethodTable table{
      {"session.handshake", {handshake, kPlain}},
      {"capabilities.list", {capabilities, kPlain}},
      {"job.cancel",
       {[](Kernel &, const Json &, const InFrame &) { return Reply{Json{{"cancelled", false}}, {}}; }, kPlain}},
      {"document.create",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.create_document(p); }, kSideEffecting}},
      {"document.duplicate",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.duplicate_document(p); }, kSideEffecting}},
      {"document.open_png",
       {[](Kernel &k, const Json &p, const InFrame &in) { return k.open_png(p, in.binary); }, kHeavy | kSideEffecting}},
      {"document.open",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.open_asset(p); }, kHeavy | kSideEffecting}},
      {"document.export",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.export_asset(p); }, kHeavy | kSideEffecting}},
      {"asset.begin",
       {[](Kernel &k, const Json &p, const InFrame &) { return Reply{asset_begin(k.assets(), p), {}}; },
        kSideEffecting}},
      {"asset.chunk",
       {[](Kernel &k, const Json &p, const InFrame &in) {
          return Reply{asset_chunk(k.assets(), p, in.binary.data(), in.binary.size()), {}};
        },
        kPlain}},
      {"asset.commit",
       {[](Kernel &k, const Json &p, const InFrame &) { return Reply{asset_commit(k.assets(), p), {}}; },
        kHeavy | kSideEffecting}},
      {"asset.read",
       {[](Kernel &k, const Json &p, const InFrame &) {
          Json result;
          Blob blob = asset_read(k.assets(), p, result);
          return Reply{std::move(result), std::move(blob)};
        },
        kPlain}},
      {"asset.release", {release_asset, kHeavy}},
      {"asset.profile", {[](Kernel &k, const Json &p, const InFrame &) { return k.asset_profile(p); }, kPlain}},
      {"asset.abort", {release_asset, kPlain}},
      {"document.snapshot", {[](Kernel &k, const Json &p, const InFrame &) { return k.snapshot(p); }, kPlain}},
      {"document.close", {[](Kernel &k, const Json &p, const InFrame &) { return k.close_document(p); }, kHeavy}},
      {"journal.list", {[](Kernel &k, const Json &p, const InFrame &) { return k.journal_list(p); }, kPlain}},
      {"journal.discard",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.journal_discard(p); }, kSideEffecting}},
      {"document.recover",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.recover(p); }, kHeavy | kSideEffecting}},
      {"document.export_png", {[](Kernel &k, const Json &p, const InFrame &) { return k.export_png(p); }, kHeavy}},
      {"layer.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.layer_read(p); }, kPlain}},
      {"composite.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.composite_read(p); }, kPlain}},
      {"image.find_photos", {[](Kernel &k, const Json &p, const InFrame &) { return k.find_photos(p); }, kPlain}},
      {"composite.histogram",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.composite_histogram(p); }, kPlain}},
      {"layer.thumbnail", {[](Kernel &k, const Json &p, const InFrame &) { return k.layer_thumbnail(p); }, kPlain}},
      {"selection.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.selection_read(p); }, kPlain}},
      {"mask.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.mask_read(p); }, kPlain}},
      {"path.trace", {[](Kernel &k, const Json &p, const InFrame &in) { return k.trace_bitmap(p, in.binary); }, kPlain}},
      {"channel.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.channel_read(p); }, kPlain}},
      {"edit.validate", {[](Kernel &k, const Json &p, const InFrame &in) { return k.validate(p, in.binary); }, kPlain}},
      {"edit.commit",
       {[](Kernel &k, const Json &p, const InFrame &in) { return k.commit(p, in.binary); }, kSideEffecting}},
      {"edit.undo", {[](Kernel &k, const Json &p, const InFrame &) { return k.undo(p); }, kSideEffecting}},
      {"edit.redo", {[](Kernel &k, const Json &p, const InFrame &) { return k.redo(p); }, kSideEffecting}},
      {"edit.preview.drop",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.drop_preview(p); }, kSideEffecting}},
      {"edit.preview.keep",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.keep_preview(p); }, kSideEffecting}},
      {"history.list", {[](Kernel &k, const Json &p, const InFrame &) { return k.history(p); }, kPlain}},
      {"history.configure",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.history_configure(p); }, kSideEffecting}},
      {"history.purge",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.history_purge(p); }, kSideEffecting}},
      {"history.snapshot", {[](Kernel &k, const Json &p, const InFrame &) { return k.history_snapshot(p); }, kPlain}},
  };
  return table;
}

unsigned method_flags(const std::string &method) {
  auto it = methods().find(method);
  return it == methods().end() ? kPlain : it->second.flags;
}

double elapsed_ms(std::chrono::steady_clock::time_point since) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

}

const char kFallbackFrame[] =
    "{\"protocol_version\":\"1.0\",\"request_id\":null,\"ok\":false,\"error\":{\"code\":\"INTERNAL_ERROR\","
    "\"message\":\"worker could not build the response\",\"retryable\":false},\"worker_ms\":0}";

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

OutFrame Service::handle(const InFrame &in, ReadStatus status) noexcept {
  try {
    return respond(in, status);
  } catch (...) {
  }
  OutFrame out;
  try {
    out.json = kFallbackFrame;
  } catch (...) {
    out.json.swap(spare_fallback_);
  }
  return out;
}

OutFrame Service::respond(const InFrame &in, ReadStatus status) {
  auto start = std::chrono::steady_clock::now();
  Json request_id = nullptr;
  Json trace_id;
  bool has_trace = false;
  std::string method;
  bool ok = false;
  bool replayed = false;
  Json body;
  Blob binary;
  try {
    Json request;
    if (status != ReadStatus::TooLarge || !in.json.empty()) {
      request = Json::parse(in.json, nullptr, false);
    }
    if (request.is_object()) {
      auto rid = request.find("request_id");
      if (rid != request.end()) {
        request_id = *rid;
      }
      auto tid = request.find("trace_id");
      if (tid != request.end()) {
        trace_id = *tid;
        has_trace = true;
      }
    }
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
    if (!request_id.is_string() || request_id.get<std::string>().empty()) {
      fail(StatusCode::InvalidArgument, "request_id must be a non-empty string");
    }
    method = get_string(request, "method");
    if (has_field(request, "deadline_ms")) {
      double deadline = as_number(request["deadline_ms"], "deadline_ms");
      if (deadline < 0.0) {
        fail(StatusCode::InvalidArgument, "deadline_ms must be >= 0");
      }
      double waited = std::chrono::duration<double, std::milli>(start - in.received).count();
      if (waited >= deadline) {
        fail(StatusCode::DeadlineExceeded, "deadline of " + std::to_string(deadline) + " ms passed before start");
      }
    }
    std::string key;
    if (side_effecting_method(method) && has_field(request, "idempotency_key")) {
      key = get_string(request, "idempotency_key");
      auto hit = cache_.find(key);
      if (hit != cache_.end()) {
        ok = hit->second.ok;
        body = hit->second.body;
        binary = hit->second.binary;
        replayed = true;
      }
    }
    if (!replayed) {
      auto handler = methods().find(method);
      if (handler == methods().end()) {
        fail(StatusCode::Unsupported, "unknown method " + method);
      }
      static const Json kEmpty = Json::object();
      const Json &payload = has_field(request, "payload") ? request["payload"] : kEmpty;
      if (!payload.is_object()) {
        fail(StatusCode::InvalidArgument, "payload must be an object");
      }
      try {
        Reply reply = handler->second.fn(kernel_, payload, in);
        ok = true;
        body = std::move(reply.result);
        binary = std::move(reply.binary);
      } catch (const Error &e) {
        ok = false;
        body = error_body(e.code(), e.what());
      } catch (const Json::exception &e) {
        ok = false;
        body = error_body(StatusCode::InvalidArgument, e.what());
      }
      if (!key.empty() && (ok || !body["retryable"].get<bool>())) {
        remember(key, Cached{ok, body, binary});
      }
    }
  } catch (const Error &e) {
    ok = false;
    body = error_body(e.code(), e.what());
    binary = {};
  } catch (const Json::exception &e) {
    ok = false;
    body = error_body(StatusCode::InvalidArgument, e.what());
    binary = {};
  } catch (const std::bad_alloc &) {
    ok = false;
    body = error_body(StatusCode::OutOfBudget, "out of memory");
    binary = {};
  } catch (const std::exception &e) {
    ok = false;
    body = error_body(StatusCode::InternalError, e.what());
    binary = {};
  } catch (...) {
    ok = false;
    body = error_body(StatusCode::InternalError, "unknown failure");
    binary = {};
  }
  if (!ok) {
    binary = {};
  }
  Json response{{"protocol_version", "1.0"}, {"request_id", request_id}};
  if (has_trace) {
    response["trace_id"] = trace_id;
  }
  response["ok"] = ok;
  response[ok ? "result" : "error"] = std::move(body);
  if (replayed) {
    response["replayed"] = true;
  }
  double ms = elapsed_ms(start);
  response["worker_ms"] = std::round(ms * 1000.0) / 1000.0;
  if ((method_flags(method) & kHeavy) != 0 || ms >= kHeavyRequestMs) {
    HeapState heap = heap_state();
    if (heap.reserved > heap.in_use + kSlackBeforeRelief) {
      std::size_t released = release_free_heap();
      if (verbose_) {
        std::fprintf(stderr, "[editor-worker] heap relief after %s: %zu bytes returned\n", method.c_str(), released);
      }
    }
  }
  OutFrame out;
  out.json = response.dump(-1, ' ', false, Json::error_handler_t::replace);
  out.binary = std::move(binary);
  if (verbose_) {
    std::fprintf(stderr, "[editor-worker] %s %s %.3f ms json=%zu bin=%zu\n", method.empty() ? "?" : method.c_str(),
                 ok ? "ok" : response["error"]["code"].get<std::string>().c_str(), ms, out.json.size(),
                 out.binary.size);
  }
  return out;
}

}
