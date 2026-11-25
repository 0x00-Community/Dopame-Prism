#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace editor {

class Interrupt;

class ThreadPool {
public:
  explicit ThreadPool(unsigned threads = 0);
  ~ThreadPool();
  ThreadPool(const ThreadPool &) = delete;
  ThreadPool &operator=(const ThreadPool &) = delete;

  unsigned threads() const { return static_cast<unsigned>(workers_.size()) + 1; }
  void parallel_for(std::size_t count, const std::function<void(std::size_t)> &fn);

  class Redirect {
  public:
    explicit Redirect(ThreadPool *to) noexcept;
    ~Redirect();
    Redirect(const Redirect &) = delete;
    Redirect &operator=(const Redirect &) = delete;

  private:
    ThreadPool *saved_;
    bool saved_active_;
  };

private:
  struct Job {
    const std::function<void(std::size_t)> *fn = nullptr;
    Interrupt *interrupt = nullptr;
    std::size_t count = 0;
    std::atomic<std::size_t> next{0};
    std::exception_ptr error;
  };

  void worker_loop();
  void stop_workers();
  void run_items(Job &job);

  std::vector<std::thread> workers_;
  std::mutex call_mutex_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::condition_variable done_;
  Job *job_ = nullptr;
  unsigned busy_ = 0;
  std::uint64_t epoch_ = 0;
  bool stop_ = false;
};

}
