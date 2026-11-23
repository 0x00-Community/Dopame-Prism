#include "editor/frame.hpp"
#include "editor/journal.hpp"
#include "editor/kernel.hpp"
#include "editor/service.hpp"
#include "editor/thread_pool.hpp"

#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unistd.h>

namespace {

struct QueuedFrame {
  editor::InFrame frame;
  editor::ReadStatus status = editor::ReadStatus::Ok;
};

struct FrameQueue {
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<QueuedFrame> items;
  std::size_t bytes = 0;
  bool finished = false;
  bool stopping = false;
  editor::ReadStatus final_status = editor::ReadStatus::Eof;
};

constexpr std::size_t kQueueMaxItems = 8;
constexpr std::size_t kQueueMaxBytes = std::size_t{512} << 20;

void finish(FrameQueue &queue, editor::ReadStatus status) {
  std::lock_guard<std::mutex> lock(queue.mutex);
  queue.finished = true;
  queue.final_status = status;
  queue.changed.notify_all();
}

void read_frames(FrameQueue &queue) {
  for (;;) {
    QueuedFrame item;
    try {
      item.status = editor::read_frame(STDIN_FILENO, item.frame, editor::kMaxJsonBytes, editor::kMaxBinBytes);
    } catch (const std::bad_alloc &) {
      item.status = editor::ReadStatus::IoError;
    }
    if (item.status != editor::ReadStatus::Ok && item.status != editor::ReadStatus::TooLarge) {
      finish(queue, item.status);
      return;
    }
    std::size_t size = item.frame.json.size() + item.frame.binary.size();
    std::unique_lock<std::mutex> lock(queue.mutex);
    queue.changed.wait(lock, [&] {
      return queue.stopping || queue.items.empty() ||
             (queue.items.size() < kQueueMaxItems && queue.bytes + size <= kQueueMaxBytes);
    });
    if (queue.stopping) {
      return;
    }
    queue.items.push_back(std::move(item));
    queue.bytes += size;
    queue.changed.notify_all();
  }
}

void reader_loop(std::shared_ptr<FrameQueue> queue) {
  try {
    read_frames(*queue);
  } catch (...) {
    try {
      finish(*queue, editor::ReadStatus::IoError);
    } catch (...) {
    }
  }
}

class ReaderThread {
public:
  ReaderThread() : queue_(std::make_shared<FrameQueue>()), thread_(reader_loop, queue_) {}
  ~ReaderThread() {
    if (!thread_.joinable()) {
      return;
    }
    try {
      std::lock_guard<std::mutex> lock(queue_->mutex);
      queue_->stopping = true;
      queue_->changed.notify_all();
    } catch (...) {
    }
    thread_.join();
  }
  ReaderThread(const ReaderThread &) = delete;
  ReaderThread &operator=(const ReaderThread &) = delete;

  bool next(QueuedFrame &item) {
    std::unique_lock<std::mutex> lock(queue_->mutex);
    queue_->changed.wait(lock, [&] { return !queue_->items.empty() || queue_->finished; });
    if (queue_->items.empty()) {
      return false;
    }
    item = std::move(queue_->items.front());
    queue_->items.pop_front();
    queue_->bytes -= item.frame.json.size() + item.frame.binary.size();
    queue_->changed.notify_all();
    return true;
  }

  editor::ReadStatus join() {
    thread_.join();
    return queue_->final_status;
  }

  void abandon() { thread_.detach(); }

private:
  std::shared_ptr<FrameQueue> queue_;
  std::thread thread_;
};

void usage() {
  std::fprintf(stderr, "usage: editor-worker --data-dir <dir> [--threads N] [--verbose]\n"
                       "speaks DPF1 frames on stdin/stdout (docs/protocol.md); exits 0 on stdin EOF\n");
}

}

int main(int argc, char **argv) {
  std::signal(SIGPIPE, SIG_IGN);
  std::string data_dir;
  unsigned threads = 0;
  bool verbose = false;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--data-dir" && i + 1 < argc) {
      data_dir = argv[++i];
    } else if (arg.rfind("--data-dir=", 0) == 0) {
      data_dir = arg.substr(11);
    } else if (arg == "--threads" && i + 1 < argc) {
      threads = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
    } else if (arg == "--verbose") {
      verbose = true;
    } else if (arg == "--version") {
      std::fprintf(stderr, "editor-worker %s\n", EDITOR_WORKER_VERSION);
      return 0;
    } else if (arg == "--help" || arg == "-h") {
      usage();
      return 0;
    } else {
      std::fprintf(stderr, "[editor-worker] unknown argument %s\n", arg.c_str());
      usage();
      return 2;
    }
  }
  if (data_dir.empty()) {
    const char *tmp = std::getenv("TMPDIR");
    data_dir = std::string(tmp && *tmp ? tmp : "/tmp") + "/editor-worker-" + std::to_string(::getpid());
    std::fprintf(stderr, "[editor-worker] no --data-dir given; journal goes to %s\n", data_dir.c_str());
  }

  editor::ThreadPool pool(threads);
  editor::Journal journal(data_dir);
  editor::AssetStore assets(data_dir);
  editor::Kernel kernel(pool, journal, assets);
  editor::Service service(kernel, verbose);
  std::fprintf(stderr, "[editor-worker] ready: %u threads, data-dir %s\n", pool.threads(), data_dir.c_str());

  ReaderThread reader;
  int exit_code = 0;
  bool write_failed = false;
  for (;;) {
    QueuedFrame item;
    if (!reader.next(item)) {
      break;
    }
    editor::OutFrame out = service.handle(item.frame, item.status);
    if (!editor::write_frame(STDOUT_FILENO, out.json, out.binary.bytes(), out.binary.size)) {
      std::fprintf(stderr, "[editor-worker] stdout closed: %s\n", std::strerror(errno));
      write_failed = true;
      exit_code = 1;
      break;
    }
  }
  if (write_failed) {
    reader.abandon();
  } else {
    switch (reader.join()) {
    case editor::ReadStatus::BadMagic: {
      std::fprintf(stderr, "[editor-worker] bad frame magic on stdin; stopping\n");
      std::string json = "{\"protocol_version\":\"1.0\",\"request_id\":null,\"ok\":false,\"error\":{\"code\":"
                         "\"INVALID_ARGUMENT\",\"message\":\"bad frame magic\",\"retryable\":false},\"worker_ms\":0}";
      editor::write_frame(STDOUT_FILENO, json, nullptr, 0);
      exit_code = 2;
      break;
    }
    case editor::ReadStatus::Truncated:
      std::fprintf(stderr, "[editor-worker] stdin closed in the middle of a frame; frame dropped\n");
      break;
    case editor::ReadStatus::IoError:
      std::fprintf(stderr, "[editor-worker] stdin read error; stopping\n");
      exit_code = 1;
      break;
    default:
      break;
    }
  }
  journal.close_all();
  if (verbose) {
    std::fprintf(stderr, "[editor-worker] exit %d\n", exit_code);
  }
  return exit_code;
}
