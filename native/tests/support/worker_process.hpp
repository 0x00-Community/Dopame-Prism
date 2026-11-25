#pragma once

#include "editor/base/unique_fd.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <signal.h>
#include <spawn.h>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <vector>

extern char **environ;

namespace test_support {

class TempDir {
public:
  explicit TempDir(const std::string &prefix = "editor-test") {
    const char *tmp = std::getenv("TMPDIR");
    std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/" + prefix + "-XXXXXX";
    std::vector<char> buf(pattern.begin(), pattern.end());
    buf.push_back('\0');
    if (!mkdtemp(buf.data())) {
      throw std::system_error(errno, std::generic_category(), "mkdtemp " + pattern);
    }
    path_ = buf.data();
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }
  TempDir(const TempDir &) = delete;
  TempDir &operator=(const TempDir &) = delete;

  const std::string &path() const { return path_; }

private:
  std::string path_;
};

class WorkerProcess {
public:
  WorkerProcess(const std::string &path, const std::vector<std::string> &args) {
    editor::UniqueFd in_read;
    editor::UniqueFd in_write;
    editor::UniqueFd out_read;
    editor::UniqueFd out_write;
    make_pipe(in_read, in_write);
    make_pipe(out_read, out_write);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in_read.get(), 0);
    posix_spawn_file_actions_adddup2(&actions, out_write.get(), 1);
    std::vector<std::string> all{path};
    all.insert(all.end(), args.begin(), args.end());
    std::vector<char *> argv;
    for (std::string &a : all) {
      argv.push_back(&a[0]);
    }
    argv.push_back(nullptr);
    const int rc = posix_spawn(&pid_, path.c_str(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) {
      throw std::system_error(rc, std::generic_category(), "posix_spawn " + path);
    }
    to_ = std::move(in_write);
    from_ = std::move(out_read);
  }
  ~WorkerProcess() {
    to_.reset();
    from_.reset();
    if (pid_ > 0) {
      ::kill(pid_, SIGKILL);
      reap();
    }
  }
  WorkerProcess(const WorkerProcess &) = delete;
  WorkerProcess &operator=(const WorkerProcess &) = delete;

  pid_t pid() const { return pid_; }
  int to() const { return to_.get(); }
  int from() const { return from_.get(); }
  void close_input() { to_.reset(); }
  void close_output() { from_.reset(); }

  int wait() {
    to_.reset();
    from_.reset();
    return reap();
  }

  int wait_for_exit() { return reap(); }

private:
  static void make_pipe(editor::UniqueFd &read_end, editor::UniqueFd &write_end) {
    int fds[2];
    if (::pipe(fds) != 0) {
      throw std::system_error(errno, std::generic_category(), "pipe");
    }
    read_end.reset(fds[0]);
    write_end.reset(fds[1]);
    ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
  }

  int reap() {
    int status = 0;
    while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
    }
    pid_ = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  }

  pid_t pid_ = -1;
  editor::UniqueFd to_;
  editor::UniqueFd from_;
};

}
