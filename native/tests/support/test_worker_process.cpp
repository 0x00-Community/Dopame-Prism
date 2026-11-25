#include "harness.hpp"
#include "worker_process.hpp"

#include <cerrno>
#include <filesystem>
#include <fcntl.h>
#include <stdexcept>
#include <sys/wait.h>

using test_support::TempDir;
using test_support::WorkerProcess;

TEST(worker_process_kills_and_reaps_a_child_left_running) {
  pid_t pid = -1;
  std::string dir;
  try {
    const TempDir temp("editor-proc");
    dir = temp.path();
    WorkerProcess child("/bin/sleep", {"30"});
    pid = child.pid();
    CHECK((::fcntl(child.to(), F_GETFD) & FD_CLOEXEC) != 0);
    CHECK((::fcntl(child.from(), F_GETFD) & FD_CLOEXEC) != 0);
    CHECK(std::filesystem::is_directory(dir));
    throw std::runtime_error("unwind");
  } catch (const std::runtime_error &) {
  }
  REQUIRE(pid > 0);
  errno = 0;
  CHECK(::waitpid(pid, nullptr, WNOHANG) == -1 && errno == ECHILD);
  CHECK(!std::filesystem::exists(dir));
}

TEST(worker_process_reports_the_exit_code_after_stdin_closes) {
  WorkerProcess child("/bin/cat", {});
  CHECK_EQ(child.wait(), 0);
  CHECK_EQ(child.pid(), -1);
}
