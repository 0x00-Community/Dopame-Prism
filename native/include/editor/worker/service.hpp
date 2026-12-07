#pragma once

#include "editor/base/blob.hpp"
#include "editor/base/json_types.hpp"
#include "editor/base/status.hpp"
#include "editor/host/frame.hpp"

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace editor {

class Kernel;
class ThreadPool;
struct RequestEnvelope;
struct ServiceJob;
struct Outcome;

struct OutFrame {
  std::string json;
  Blob binary;
};

constexpr std::size_t kIdempotencyCapacity = 256;

enum class Route { Read, Write, Job };

class Service {
public:
  explicit Service(Kernel &kernel, bool verbose = false);
  Service(const Service &) = delete;
  Service &operator=(const Service &) = delete;

  OutFrame handle(const InFrame &in, ReadStatus status = ReadStatus::Ok) noexcept;
  Route route(const InFrame &in, ReadStatus status, std::string *key = nullptr) const noexcept;
  std::unique_ptr<ServiceJob> begin(InFrame &&in, ReadStatus status, OutFrame &now) noexcept;
  OutFrame finish(ServiceJob &job) noexcept;
  OutFrame refuse(const InFrame &in, StatusCode code, const std::string &message) noexcept;
  void set_cancel(std::function<Json(const Json &payload)> cancel) { cancel_ = std::move(cancel); }
  void set_progress(std::function<Json()> progress) { progress_ = std::move(progress); }
  void set_inflight(std::function<bool(const std::string &)> inflight) { inflight_ = std::move(inflight); }
  Json request_status(const std::string &key) const;
  std::size_t cached_keys() const { return cache_.size(); }
  std::size_t open_slots() const { return slots_.size(); }

private:
  struct Cached {
    bool ok = false;
    Json body;
    Blob binary;
    std::string digest;
    std::string method;
    std::string scope;
  };
  // A keyed request from the moment it is claimed (before any I/O) until its outcome is settled. One whose journal
  // write could not be settled stays, uncertain, until a restart reads the journal.
  struct Slot {
    std::string method;
    std::string digest;
    std::string scope;
    bool uncertain = false;
  };
  OutFrame respond(const InFrame &in, ReadStatus status);
  Json open(const InFrame &in, ReadStatus status, RequestEnvelope &env);
  bool replay(const RequestEnvelope &env, Outcome &out) const;
  void claim(const RequestEnvelope &env);
  void settle(const RequestEnvelope &env, Outcome &out) noexcept;
  OutFrame seal_committed(const RequestEnvelope &env, Outcome &out);
  OutFrame seal(const RequestEnvelope &env, Outcome &out);
  OutFrame fallback() noexcept;
  void remember(const std::string &key, const Cached &entry);

  Kernel &kernel_;
  bool verbose_ = false;
  std::unordered_map<std::string, Cached> cache_;
  std::deque<std::string> cache_order_;
  std::unordered_map<std::string, Slot> slots_;
  std::string spare_fallback_;
  std::function<Json(const Json &)> cancel_;
  std::function<Json()> progress_;
  std::function<bool(const std::string &)> inflight_;
};

class Dispatcher {
public:
  using Emit = std::function<void(OutFrame &&)>;
  using Wake = std::function<void()>;

  Dispatcher(Service &service, ThreadPool *read_pool, Emit emit, Wake wake);
  ~Dispatcher();
  Dispatcher(const Dispatcher &) = delete;
  Dispatcher &operator=(const Dispatcher &) = delete;

  void submit(InFrame &&in, ReadStatus status = ReadStatus::Ok);
  void poll();
  void drain();
  bool running() const { return active_ != nullptr; }
  std::size_t waiting() const { return waiting_.size(); }

private:
  struct Waiting {
    InFrame frame;
    ReadStatus status = ReadStatus::Ok;
    std::string key;
  };
  void start(InFrame &&in, ReadStatus status);
  Json cancel(const Json &payload);
  Json progress() const;
  bool inflight(const std::string &key) const;
  void job_loop();
  void stop_thread() noexcept;

  Service &service_;
  ThreadPool *read_pool_;
  Emit emit_;
  Wake wake_;
  std::unique_ptr<ServiceJob> active_;
  std::deque<Waiting> waiting_;
  std::mutex mutex_;
  std::condition_variable changed_;
  ServiceJob *queued_ = nullptr;
  bool done_ = false;
  bool stop_ = false;
  std::thread thread_;
};

extern const char kFallbackFrame[];

bool side_effecting_method(const std::string &method);

}
