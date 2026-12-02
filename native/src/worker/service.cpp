#include "editor/worker/service.hpp"

#include "editor/base/memory.hpp"
#include "editor/base/scratch.hpp"
#include "editor/document/args.hpp"
#include "editor/document/asset_args.hpp"
#include "editor/document/kernel.hpp"
#include "editor/model/blend_mode.hpp"
#include "editor/scheduler/interrupt.hpp"
#include "editor/scheduler/thread_pool.hpp"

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

enum MethodFlag : unsigned { kPlain = 0, kHeavy = 1, kSideEffecting = 2, kRead = 4, kJob = 8 };

using MethodFn = Reply (*)(Kernel &kernel, const Json &payload, const InFrame &in);

struct JobWork {
  std::function<void(Interrupt *)> run;
  std::function<Reply()> finish;
};

using JobFn = JobWork (*)(Kernel &kernel, const Json &payload, const InFrame &in);

struct MethodSpec {
  MethodFn fn;
  unsigned flags;
  JobFn job = nullptr;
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
              {"memory", {{"physical_bytes", physical_memory()}}},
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

Reply release_asset(Kernel &k, const Json &p, const InFrame &) {
  k.assets().release(get_string(p, "asset_id"));
  return Reply{Json::object(), {}};
}

JobWork commit_job(Kernel &k, const Json &p, const InFrame &in) {
  auto job = std::make_shared<CommitJob>(k.begin_commit(p, in.binary));
  return {[&k, job](Interrupt *interrupt) { k.run_commit(*job, interrupt); },
          [&k, job] { return k.finish_commit(*job); }};
}

JobWork export_job(Reply (Kernel::*method)(const Json &), Kernel &k, const Json &p) {
  auto reply = std::make_shared<Reply>();
  return {[&k, &p, reply, method](Interrupt *interrupt) {
            InterruptScope scope(interrupt);
            *reply = (k.*method)(p);
          },
          [reply] { return std::move(*reply); }};
}

JobWork open_job(Kernel &k, const Json &p, const InFrame &in, bool png) {
  auto staged = std::make_shared<StagedOpen>();
  return {[&k, &p, &in, staged, png](Interrupt *interrupt) {
            {
              InterruptScope scope(interrupt);
              *staged = png ? k.stage_open_png(p, in.binary) : k.stage_open_asset(p);
              Interrupt::check();
            }
            k.journal_document(*staged->doc, staged->kind);
          },
          [&k, staged] { return k.adopt(*staged); }};
}

Reply not_direct(Kernel &, const Json &, const InFrame &) { fail(StatusCode::InternalError, "method runs as a job"); }

const MethodTable &methods() {
  static const MethodTable table{
      {"session.handshake", {handshake, kRead}},
      {"capabilities.list", {capabilities, kRead}},
      {"system.memory", {memory_report, kRead}},
      {"job.cancel", {not_direct, kRead}},
      {"document.create",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.create_document(p); }, kSideEffecting}},
      {"document.duplicate",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.duplicate_document(p); }, kSideEffecting}},
      {"document.open_png",
       {not_direct, kHeavy | kSideEffecting | kJob,
        [](Kernel &k, const Json &p, const InFrame &in) { return open_job(k, p, in, true); }}},
      {"document.open",
       {not_direct, kHeavy | kSideEffecting | kJob,
        [](Kernel &k, const Json &p, const InFrame &in) { return open_job(k, p, in, false); }}},
      {"document.export",
       {not_direct, kHeavy | kSideEffecting | kJob,
        [](Kernel &k, const Json &p, const InFrame &) { return export_job(&Kernel::export_asset, k, p); }}},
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
      {"document.snapshot", {[](Kernel &k, const Json &p, const InFrame &) { return k.snapshot(p); }, kRead}},
      {"document.close", {[](Kernel &k, const Json &p, const InFrame &) { return k.close_document(p); }, kHeavy}},
      {"journal.list", {[](Kernel &k, const Json &p, const InFrame &) { return k.journal_list(p); }, kPlain}},
      {"journal.discard",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.journal_discard(p); }, kSideEffecting}},
      {"document.recover",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.recover(p); }, kHeavy | kSideEffecting}},
      {"document.export_png",
       {not_direct, kHeavy | kJob,
        [](Kernel &k, const Json &p, const InFrame &) { return export_job(&Kernel::export_png, k, p); }}},
      {"layer.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.layer_read(p); }, kRead}},
      {"composite.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.composite_read(p); }, kRead}},
      {"edges.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.edges_read(p); }, kRead}},
      {"image.find_photos", {[](Kernel &k, const Json &p, const InFrame &) { return k.find_photos(p); }, kRead}},
      {"proof.profiles", {[](Kernel &k, const Json &p, const InFrame &) { return k.proof_profiles(p); }, kPlain}},
      {"proof.lut", {[](Kernel &k, const Json &p, const InFrame &) { return k.proof_lut(p); }, kRead}},
      {"composite.histogram",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.composite_histogram(p); }, kRead}},
      {"layer.thumbnail", {[](Kernel &k, const Json &p, const InFrame &) { return k.layer_thumbnail(p); }, kRead}},
      {"selection.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.selection_read(p); }, kRead}},
      {"mask.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.mask_read(p); }, kRead}},
      {"text.layout",
       {[](Kernel &k, const Json &p, const InFrame &) { return text_layout_reply(k.typeset(), p); }, kPlain}},
      {"path.trace", {[](Kernel &k, const Json &p, const InFrame &in) { return k.trace_bitmap(p, in.binary); }, kRead}},
      {"channel.read", {[](Kernel &k, const Json &p, const InFrame &) { return k.channel_read(p); }, kRead}},
      {"edit.validate", {[](Kernel &k, const Json &p, const InFrame &in) { return k.validate(p, in.binary); }, kPlain}},
      {"edit.commit", {not_direct, kSideEffecting | kJob, commit_job}},
      {"edit.undo", {[](Kernel &k, const Json &p, const InFrame &) { return k.undo(p); }, kSideEffecting}},
      {"edit.redo", {[](Kernel &k, const Json &p, const InFrame &) { return k.redo(p); }, kSideEffecting}},
      {"edit.preview.drop",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.drop_preview(p); }, kSideEffecting}},
      {"edit.preview.keep",
       {[](Kernel &k, const Json &p, const InFrame &) { return k.keep_preview(p); }, kSideEffecting}},
      {"history.list", {[](Kernel &k, const Json &p, const InFrame &) { return k.history(p); }, kRead}},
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

const Json &payload_of(const Json &request) {
  static const Json kEmpty = Json::object();
  const Json &payload = has_field(request, "payload") ? request["payload"] : kEmpty;
  if (!payload.is_object()) {
    fail(StatusCode::InvalidArgument, "payload must be an object");
  }
  return payload;
}

const MethodSpec &lookup(const std::string &method) {
  auto handler = methods().find(method);
  if (handler == methods().end()) {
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
  std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
  Json request_id = nullptr;
  Json trace_id;
  bool has_trace = false;
  std::string method;
  std::string key;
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
    auto it = methods().find(request["method"].get<std::string>());
    if (it == methods().end()) {
      return Route::Read;
    }
    const unsigned flags = it->second.flags;
    return (flags & kRead) != 0 ? Route::Read : (flags & kJob) != 0 ? Route::Job : Route::Write;
  } catch (...) {
    return Route::Write;
  }
}

Json Service::open(const InFrame &in, ReadStatus status, RequestEnvelope &env) {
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
  }
  return request;
}

bool Service::replay(const RequestEnvelope &env, Outcome &out) const {
  if (env.key.empty()) {
    return false;
  }
  auto hit = cache_.find(env.key);
  if (hit == cache_.end()) {
    return false;
  }
  out.ok = hit->second.ok;
  out.body = hit->second.body;
  out.binary = hit->second.binary;
  out.replayed = true;
  return true;
}

void Service::keep(const RequestEnvelope &env, const Outcome &out) {
  if (env.key.empty()) {
    return;
  }
  if (out.ok || (!out.body["retryable"].get<bool>() && out.body["code"] != status_name(StatusCode::Cancelled))) {
    remember(env.key, Cached{out.ok, out.body, out.binary});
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
      attempt(out, [&] {
        if (env.method == "job.cancel") {
          return Reply{cancel_ ? cancel_(payload) : Json{{"cancelled", false}}, {}};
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
    return seal(job.env, out);
  } catch (...) {
  }
  return fallback();
}

OutFrame Service::refuse(const InFrame &in, StatusCode code, const std::string &message) noexcept {
  try {
    RequestEnvelope env;
    Outcome out;
    try {
      open(in, ReadStatus::Ok, env);
    } catch (...) {
    }
    fail_with(out, code, message);
    return seal(env, out);
  } catch (...) {
  }
  return fallback();
}

OutFrame Service::seal(const RequestEnvelope &env, Outcome &out) {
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
  } catch (...) {
    stop_thread();
    throw;
  }
}

Dispatcher::~Dispatcher() {
  service_.set_cancel(nullptr);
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
