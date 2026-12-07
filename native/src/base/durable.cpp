#include "editor/base/durable.hpp"

#include "editor/base/fault.hpp"
#include "editor/base/unique_fd.hpp"

#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace editor {

namespace {

bool full_sync(int fd) {
#if defined(__APPLE__)
  for (;;) {
    if (::fcntl(fd, F_FULLFSYNC) == 0) {
      return true;
    }
    if (errno != EINTR) {
      return false;
    }
  }
#else
  (void)fd;
  return false;
#endif
}

}

bool sync_file(int fd, Durability level) {
  if (level == Durability::Device && full_sync(fd)) {
    EDITOR_FAULT_BARRIER(fd);
    return true;
  }
  while (::fsync(fd) != 0) {
    if (errno != EINTR) {
      return false;
    }
  }
  EDITOR_FAULT_BARRIER(fd);
  return true;
}

bool sync_directory(const std::string &dir, Durability level) {
  UniqueFd fd(::open(dir.empty() ? "." : dir.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY));
  if (!fd) {
    return false;
  }
  if (EDITOR_FAULT_SYNC("dir.sync", fd.get()) == fault::Action::Fail) {
    errno = EIO;
    return false;
  }
  return sync_file(fd.get(), level);
}

bool sync_parent(const std::string &path, Durability level) {
  const std::size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) {
    return sync_directory(".", level);
  }
  return sync_directory(slash == 0 ? "/" : path.substr(0, slash), level);
}

}
