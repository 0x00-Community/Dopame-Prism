#include "editor/journal.hpp"

#include "editor/status.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace editor {

namespace {

bool make_dirs(const std::string &path) {
  if (path.empty()) {
    return false;
  }
  std::string partial;
  std::size_t pos = 0;
  while (pos != std::string::npos) {
    pos = path.find('/', pos + 1);
    partial = path.substr(0, pos);
    if (partial.empty()) {
      continue;
    }
    if (mkdir(partial.c_str(), 0700) != 0 && errno != EEXIST) {
      return false;
    }
  }
  struct stat st{};
  return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool write_all(int fd, const char *data, std::size_t size) {
  while (size > 0) {
    ssize_t n = ::write(fd, data, size);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    data += n;
    size -= static_cast<std::size_t>(n);
  }
  return true;
}

}

Journal::Journal(std::string data_dir) : dir_(std::move(data_dir) + "/journal") {}

Journal::~Journal() { close_all(); }

std::string Journal::path_for(const std::string &document_id) const { return dir_ + "/" + document_id + ".wal"; }

int Journal::open_fd(const std::string &document_id) {
  auto it = fds_.find(document_id);
  if (it != fds_.end()) {
    return it->second;
  }
  if (!make_dirs(dir_)) {
    fail(StatusCode::InternalError, "journal: cannot create " + dir_ + ": " + std::strerror(errno));
  }
  std::string path = path_for(document_id);
  int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
  if (fd < 0) {
    fail(StatusCode::InternalError, "journal: cannot open " + path + ": " + std::strerror(errno));
  }
  fds_[document_id] = fd;
  return fd;
}

void Journal::append(const std::string &document_id, const std::string &line) {
  int fd = open_fd(document_id);
  std::string record = line;
  record.push_back('\n');
  off_t start = ::lseek(fd, 0, SEEK_END);
  if (!write_all(fd, record.data(), record.size())) {
    int saved = errno;
    if (start >= 0) {
      (void)::ftruncate(fd, start);
    }
    fail(StatusCode::InternalError, std::string("journal: write failed: ") + std::strerror(saved));
  }
  while (::fsync(fd) != 0) {
    if (errno != EINTR) {
      fail(StatusCode::InternalError, std::string("journal: fsync failed: ") + std::strerror(errno));
    }
  }
}

void Journal::close(const std::string &document_id) {
  auto it = fds_.find(document_id);
  if (it != fds_.end()) {
    ::fsync(it->second);
    ::close(it->second);
    fds_.erase(it);
  }
}

void Journal::close_all() {
  for (auto &entry : fds_) {
    ::fsync(entry.second);
    ::close(entry.second);
  }
  fds_.clear();
}

}
