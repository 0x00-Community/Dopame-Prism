#include "editor/assets/store/journal.hpp"
#include "editor/base/unique_fd.hpp"
#include "editor/document/kernel/kernel.hpp"
#include "editor/host/frame.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/worker/service.hpp"

#include <algorithm>
#include <cerrno>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <functional>
#include <mutex>
#include <new>
#include <string>
#include <system_error>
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
  bool woken = false;
  editor::ReadStatus final_status = editor::ReadStatus::Eof;
};

constexpr std::size_t kQueueMaxItems = 8;
constexpr unsigned kReadThreads = 2;
constexpr std::size_t kQueueMaxBytes = std::size_t{512} << 20;

void finish(FrameQueue &queue, editor::ReadStatus status) {
  std::lock_guard<std::mutex> lock(queue.mutex);
  queue.finished = true;
  queue.final_status = status;
  queue.changed.notify_all();
}

void read_frames(FrameQueue &queue, int cancel_fd) {
  for (;;) {
    QueuedFrame item;
    try {
      item.status =
          editor::read_frame(STDIN_FILENO, item.frame, editor::kMaxJsonBytes, editor::kMaxBinBytes, cancel_fd);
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

void reader_loop(FrameQueue &queue, int cancel_fd) {
  try {
    read_frames(queue, cancel_fd);
  } catch (...) {
    try {
      finish(queue, editor::ReadStatus::IoError);
    } catch (...) {
    }
  }
}

struct WakePipe {
  WakePipe() {
    int fds[2];
    if (::pipe(fds) != 0) {
      throw std::system_error(errno, std::generic_category(), "pipe");
    }
    read_end.reset(fds[0]);
    write_end.reset(fds[1]);
    ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
  }

  editor::UniqueFd read_end;
  editor::UniqueFd write_end;
};

class ReaderThread {
public:
  ReaderThread() : thread_(reader_loop, std::ref(queue_), wake_.read_end.get()) {}
  ~ReaderThread() { stop(); }
  ReaderThread(const ReaderThread &) = delete;
  ReaderThread &operator=(const ReaderThread &) = delete;

  enum class Event { Frame, Wake, End };

  Event next(QueuedFrame &item) {
    std::unique_lock<std::mutex> lock(queue_.mutex);
    queue_.changed.wait(lock, [&] { return queue_.woken || !queue_.items.empty() || queue_.finished; });
    if (queue_.woken) {
      queue_.woken = false;
      return Event::Wake;
    }
    if (queue_.items.empty()) {
      return Event::End;
    }
    item = std::move(queue_.items.front());
    queue_.items.pop_front();
    queue_.bytes -= item.frame.json.size() + item.frame.binary.size();
    queue_.changed.notify_all();
    return Event::Frame;
  }

  void wake() {
    std::lock_guard<std::mutex> lock(queue_.mutex);
    queue_.woken = true;
    queue_.changed.notify_all();
  }

  editor::ReadStatus join() {
    thread_.join();
    return queue_.final_status;
  }

  void stop() noexcept {
    if (!thread_.joinable()) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(queue_.mutex);
      queue_.stopping = true;
      queue_.changed.notify_all();
    }
    const char byte = 0;
    while (::write(wake_.write_end.get(), &byte, 1) < 0 && errno == EINTR) {
    }
    thread_.join();
  }

private:
  FrameQueue queue_;
  WakePipe wake_;
  std::thread thread_;
};

constexpr int kFatalExit = 70;

const char kFatalFrame[] =
    "{\"protocol_version\":\"1.0\",\"request_id\":null,\"ok\":false,\"error\":{\"code\":\"INTERNAL_ERROR\","
    "\"message\":\"worker stopped after an internal failure\",\"retryable\":false},\"worker_ms\":0}";

class CloseJournal {
public:
  explicit CloseJournal(editor::Journal &journal) : journal_(journal) {}
  ~CloseJournal() { journal_.close_all(); }
  CloseJournal(const CloseJournal &) = delete;
  CloseJournal &operator=(const CloseJournal &) = delete;

private:
  editor::Journal &journal_;
};

void pump(ReaderThread &reader, editor::Dispatcher &dispatcher, const bool &write_failed) {
  while (!write_failed) {
    QueuedFrame item;
    const ReaderThread::Event event = reader.next(item);
    if (event == ReaderThread::Event::End) {
      dispatcher.drain();
      return;
    }
    if (event == ReaderThread::Event::Wake) {
      dispatcher.poll();
    } else {
      dispatcher.submit(std::move(item.frame), item.status);
    }
  }
}

bool pump_guarded(ReaderThread &reader, editor::Dispatcher &dispatcher, const bool &write_failed) noexcept {
  try {
    pump(reader, dispatcher, write_failed);
    return true;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] frame loop failed: %s; stopping\n", e.what());
  } catch (...) {
    std::fprintf(stderr, "[editor-worker] frame loop failed; stopping\n");
  }
  return false;
}

int serve(const std::string &data_dir, unsigned threads, unsigned read_threads, bool verbose) {
  editor::ThreadPool pool(threads);
  editor::ThreadPool read_pool(read_threads);
  editor::Journal journal(data_dir);
  const CloseJournal close_journal(journal);
  editor::AssetStore assets(data_dir);
  editor::Kernel kernel(pool, journal, assets);
  editor::Service service(kernel, verbose);
  std::fprintf(stderr, "[editor-worker] ready: %u threads (+%u for reads during a job), data-dir %s\n",
               pool.threads(), read_pool.threads(), data_dir.c_str());

  ReaderThread reader;
  int exit_code = 0;
  bool write_failed = false;
  bool loop_ok = true;
  {
    editor::Dispatcher dispatcher(
        service, &read_pool,
        [&](editor::OutFrame &&out) {
          if (write_failed) {
            return;
          }
          if (!editor::write_frame(STDOUT_FILENO, out.json, out.binary.bytes(), out.binary.size)) {
            std::fprintf(stderr, "[editor-worker] stdout closed: %s\n", std::strerror(errno));
            write_failed = true;
            exit_code = 1;
          }
        },
        [&] { reader.wake(); });
    loop_ok = pump_guarded(reader, dispatcher, write_failed);
  }
  if (!loop_ok) {
    if (!write_failed) {
      editor::write_frame(STDOUT_FILENO, kFatalFrame, nullptr, 0);
    }
    reader.stop();
    exit_code = kFatalExit;
  } else if (write_failed) {
    reader.stop();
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
  return exit_code;
}

void usage() {
  std::fprintf(stderr, "usage: editor-worker --data-dir <dir> [--threads N] [--read-threads N] [--verbose]\n"
                       "speaks DPF1 frames on stdin/stdout (docs/protocol.md); exits 0 on stdin EOF\n");
}

}

int main(int argc, char **argv) {
  std::signal(SIGPIPE, SIG_IGN);
  std::string data_dir;
  unsigned threads = 0;
  unsigned read_threads = kReadThreads;
  bool verbose = false;
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg == "--data-dir" && i + 1 < argc) {
      data_dir = argv[++i];
    } else if (arg.rfind("--data-dir=", 0) == 0) {
      data_dir = arg.substr(11);
    } else if (arg == "--threads" && i + 1 < argc) {
      threads = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
    } else if (arg == "--read-threads" && i + 1 < argc) {
      read_threads = std::max(1u, static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10)));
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

  int exit_code = kFatalExit;
  try {
    exit_code = serve(data_dir, threads, read_threads, verbose);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] fatal: %s\n", e.what());
  } catch (...) {
    std::fprintf(stderr, "[editor-worker] fatal: unknown failure\n");
  }
  if (verbose) {
    std::fprintf(stderr, "[editor-worker] exit %d\n", exit_code);
  }
  return exit_code;
}
