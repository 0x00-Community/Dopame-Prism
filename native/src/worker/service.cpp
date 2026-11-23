#include "editor/service.hpp"

#include "editor/args.hpp"
#include "editor/blend.hpp"
#include "editor/memory.hpp"
#include "editor/thread_pool.hpp"

#include <cmath>
#include <cstdio>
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

bool heavy_method(const std::string &method) {
  return method == "document.open" || method == "document.open_png" || method == "document.close" ||
         method == "document.export" || method == "document.export_png" || method == "asset.commit" ||
         method == "asset.release" || method == "document.recover";
}

double elapsed_ms(std::chrono::steady_clock::time_point since) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

}

const char kFallbackFrame[] =
    "{\"protocol_version\":\"1.0\",\"request_id\":null,\"ok\":false,\"error\":{\"code\":\"INTERNAL_ERROR\","
    "\"message\":\"worker could not build the response\",\"retryable\":false},\"worker_ms\":0}";

bool side_effecting_method(const std::string &method) {
  return method == "document.create" || method == "document.open_png" || method == "document.open" ||
         method == "document.export" || method == "asset.begin" || method == "asset.commit" ||
         method == "edit.commit" || method == "edit.undo" || method == "edit.redo" || method == "document.recover" ||
         method == "journal.discard";
}

Service::Service(Kernel &kernel, bool verbose) : kernel_(kernel), verbose_(verbose), spare_fallback_(kFallbackFrame) {
  handlers_["session.handshake"] = [this](const Json &p, const InFrame &) { return handshake(p); };
  handlers_["capabilities.list"] = [this](const Json &, const InFrame &) { return capabilities(); };
  handlers_["job.cancel"] = [](const Json &, const InFrame &) { return Reply{Json{{"cancelled", false}}, {}}; };
  handlers_["document.create"] = [this](const Json &p, const InFrame &) { return kernel_.create_document(p); };
  handlers_["document.duplicate"] = [this](const Json &p, const InFrame &) { return kernel_.duplicate_document(p); };
  handlers_["document.open_png"] = [this](const Json &p, const InFrame &in) { return kernel_.open_png(p, in.binary); };
  handlers_["document.open"] = [this](const Json &p, const InFrame &) { return kernel_.open_asset(p); };
  handlers_["document.export"] = [this](const Json &p, const InFrame &) { return kernel_.export_asset(p); };
  handlers_["asset.begin"] = [this](const Json &p, const InFrame &) { return Reply{kernel_.assets().begin(p), {}}; };
  handlers_["asset.chunk"] = [this](const Json &p, const InFrame &in) {
    return Reply{kernel_.assets().chunk(p, in.binary.data(), in.binary.size()), {}};
  };
  handlers_["asset.commit"] = [this](const Json &p, const InFrame &) { return Reply{kernel_.assets().commit(p), {}}; };
  handlers_["asset.read"] = [this](const Json &p, const InFrame &) {
    Json result;
    Blob blob = kernel_.assets().read(p, result);
    return Reply{std::move(result), std::move(blob)};
  };
  handlers_["asset.release"] = [this](const Json &p, const InFrame &) {
    kernel_.assets().release(get_string(p, "asset_id"));
    return Reply{Json::object(), {}};
  };
  handlers_["asset.abort"] = handlers_["asset.release"];
  handlers_["document.snapshot"] = [this](const Json &p, const InFrame &) { return kernel_.snapshot(p); };
  handlers_["document.close"] = [this](const Json &p, const InFrame &) { return kernel_.close_document(p); };
  handlers_["journal.list"] = [this](const Json &p, const InFrame &) { return kernel_.journal_list(p); };
  handlers_["journal.discard"] = [this](const Json &p, const InFrame &) { return kernel_.journal_discard(p); };
  handlers_["document.recover"] = [this](const Json &p, const InFrame &) { return kernel_.recover(p); };
  handlers_["document.export_png"] = [this](const Json &p, const InFrame &) { return kernel_.export_png(p); };
  handlers_["layer.read"] = [this](const Json &p, const InFrame &) { return kernel_.layer_read(p); };
  handlers_["composite.read"] = [this](const Json &p, const InFrame &) { return kernel_.composite_read(p); };
  handlers_["layer.thumbnail"] = [this](const Json &p, const InFrame &) { return kernel_.layer_thumbnail(p); };
  handlers_["selection.read"] = [this](const Json &p, const InFrame &) { return kernel_.selection_read(p); };
  handlers_["mask.read"] = [this](const Json &p, const InFrame &) { return kernel_.mask_read(p); };
  handlers_["channel.read"] = [this](const Json &p, const InFrame &) { return kernel_.channel_read(p); };
  handlers_["edit.validate"] = [this](const Json &p, const InFrame &in) { return kernel_.validate(p, in.binary); };
  handlers_["edit.commit"] = [this](const Json &p, const InFrame &in) { return kernel_.commit(p, in.binary); };
  handlers_["edit.undo"] = [this](const Json &p, const InFrame &) { return kernel_.undo(p); };
  handlers_["edit.redo"] = [this](const Json &p, const InFrame &) { return kernel_.redo(p); };
  handlers_["history.list"] = [this](const Json &p, const InFrame &) { return kernel_.history(p); };
}

Reply Service::handshake(const Json &payload) {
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
              {"threads", kernel_.pool().threads()}};
  return {std::move(result), {}};
}

Reply Service::capabilities() {
  Json methods = Json::array();
  for (const auto &h : handlers_) {
    methods.push_back(h.first);
  }
  return {Json{{"methods", std::move(methods)}, {"ops", supported_ops()}, {"blend_modes", blend_mode_names()}}, {}};
}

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
      auto handler = handlers_.find(method);
      if (handler == handlers_.end()) {
        fail(StatusCode::Unsupported, "unknown method " + method);
      }
      static const Json kEmpty = Json::object();
      const Json &payload = has_field(request, "payload") ? request["payload"] : kEmpty;
      if (!payload.is_object()) {
        fail(StatusCode::InvalidArgument, "payload must be an object");
      }
      try {
        Reply reply = handler->second(payload, in);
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
  if (heavy_method(method) || ms >= kHeavyRequestMs) {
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
