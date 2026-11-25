#include "editor/scheduler/thread_pool.hpp"

namespace editor {

namespace {

thread_local bool tl_inside_pool = false;

class InsidePool {
public:
  InsidePool() : saved_(tl_inside_pool) { tl_inside_pool = true; }
  ~InsidePool() { tl_inside_pool = saved_; }
  InsidePool(const InsidePool &) = delete;
  InsidePool &operator=(const InsidePool &) = delete;

private:
  bool saved_;
};

}

ThreadPool::ThreadPool(unsigned threads) {
  if (threads == 0) {
    threads = std::thread::hardware_concurrency();
  }
  if (threads == 0) {
    threads = 1;
  }
  workers_.reserve(threads - 1);
  try {
    for (unsigned i = 1; i < threads; ++i) {
      workers_.emplace_back([this] { worker_loop(); });
    }
  } catch (...) {
    stop_workers();
    throw;
  }
}

ThreadPool::~ThreadPool() { stop_workers(); }

void ThreadPool::stop_workers() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  for (auto &t : workers_) {
    t.join();
  }
}

void ThreadPool::run_items(Job &job) {
  for (;;) {
    std::size_t i = job.next.fetch_add(1, std::memory_order_relaxed);
    if (i >= job.count) {
      return;
    }
    try {
      (*job.fn)(i);
    } catch (...) {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!job.error) {
        job.error = std::current_exception();
      }
      job.next.store(job.count, std::memory_order_relaxed);
    }
  }
}

void ThreadPool::worker_loop() {
  tl_inside_pool = true;
  std::uint64_t seen = 0;
  for (;;) {
    Job *job = nullptr;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait(lock, [&] { return stop_ || (job_ != nullptr && epoch_ != seen); });
      if (stop_) {
        return;
      }
      seen = epoch_;
      job = job_;
      ++busy_;
    }
    run_items(*job);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (--busy_ == 0) {
        done_.notify_all();
      }
    }
  }
}

void ThreadPool::parallel_for(std::size_t count, const std::function<void(std::size_t)> &fn) {
  if (count == 0) {
    return;
  }
  if (count == 1 || workers_.empty() || tl_inside_pool) {
    for (std::size_t i = 0; i < count; ++i) {
      fn(i);
    }
    return;
  }
  std::lock_guard<std::mutex> call_lock(call_mutex_);
  Job job;
  job.fn = &fn;
  job.count = count;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    job_ = &job;
    ++epoch_;
  }
  wake_.notify_all();
  {
    InsidePool inside;
    run_items(job);
  }
  {
    std::unique_lock<std::mutex> lock(mutex_);
    done_.wait(lock, [&] { return busy_ == 0; });
    job_ = nullptr;
  }
  if (job.error) {
    std::rethrow_exception(job.error);
  }
}

}
