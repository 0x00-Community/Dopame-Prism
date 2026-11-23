#include "editor/journal.hpp"

#include "editor/status.hpp"

#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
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

std::string Journal::pack_path(const std::string &document_id) const { return dir_ + "/" + document_id + ".pack"; }

int Journal::open_file(const std::string &path) {
  auto it = fds_.find(path);
  if (it != fds_.end()) {
    return it->second.get();
  }
  if (!make_dirs(dir_)) {
    fail(StatusCode::InternalError, "journal: cannot create " + dir_ + ": " + std::strerror(errno));
  }
  UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600));
  if (!fd) {
    fail(StatusCode::InternalError, "journal: cannot open " + path + ": " + std::strerror(errno));
  }
  return fds_.emplace(path, std::move(fd)).first->second.get();
}

void Journal::close_file(const std::string &path) {
  auto it = fds_.find(path);
  if (it != fds_.end()) {
    ::fsync(it->second.get());
    fds_.erase(it);
  }
}

void Journal::append(const std::string &document_id, const std::string &line) {
  int fd = open_file(path_for(document_id));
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

namespace {

bool write_blobs(int fd, const std::vector<PackBlob> &blobs) {
  for (const PackBlob &b : blobs) {
    std::uint8_t header[kPackHeader];
    std::memcpy(header, kPackMagic, 4);
    header[4] = static_cast<std::uint8_t>(b.kind);
    std::memcpy(header + 5, b.digest.data(), 32);
    const std::uint32_t n = static_cast<std::uint32_t>(b.size);
    header[37] = static_cast<std::uint8_t>(n >> 24);
    header[38] = static_cast<std::uint8_t>(n >> 16);
    header[39] = static_cast<std::uint8_t>(n >> 8);
    header[40] = static_cast<std::uint8_t>(n);
    if (!write_all(fd, reinterpret_cast<const char *>(header), kPackHeader) ||
        !write_all(fd, reinterpret_cast<const char *>(b.data), b.size)) {
      return false;
    }
  }
  return true;
}

bool sync(int fd) {
  while (::fsync(fd) != 0) {
    if (errno != EINTR) {
      return false;
    }
  }
  return true;
}

void sync_dir(const std::string &dir) {
  UniqueFd fd(::open(dir.c_str(), O_RDONLY | O_CLOEXEC));
  if (fd) {
    (void)::fsync(fd.get());
  }
}

}

void Journal::compact(const std::string &document_id, const std::string &line, const std::vector<PackBlob> &blobs) {
  const std::string wal = path_for(document_id);
  const std::string pack = pack_path(document_id);
  const std::string wal_tmp = wal + ".tmp";
  const std::string pack_tmp = pack + ".tmp";
  auto write_file = [&](const std::string &path, auto &&body) {
    UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    if (!fd || !body(fd.get()) || !sync(fd.get())) {
      const int saved = errno;
      ::unlink(path.c_str());
      fail(StatusCode::InternalError, "journal: checkpoint write failed for " + path + ": " + std::strerror(saved));
    }
  };
  write_file(pack_tmp, [&](int fd) { return write_blobs(fd, blobs); });
  write_file(wal_tmp, [&](int fd) {
    std::string record = line;
    record.push_back('\n');
    return write_all(fd, record.data(), record.size());
  });
  close(document_id);
  if (::rename(wal_tmp.c_str(), wal.c_str()) != 0) {
    const int saved = errno;
    ::unlink(wal_tmp.c_str());
    ::unlink(pack_tmp.c_str());
    fail(StatusCode::InternalError, std::string("journal: checkpoint rename failed: ") + std::strerror(saved));
  }
  sync_dir(dir_);
  if (::rename(pack_tmp.c_str(), pack.c_str()) != 0) {
    ::unlink(pack_tmp.c_str());
  }
  sync_dir(dir_);
}

void Journal::store(const std::string &document_id, const std::vector<PackBlob> &blobs) {
  if (blobs.empty()) {
    return;
  }
  int fd = open_file(pack_path(document_id));
  off_t start = ::lseek(fd, 0, SEEK_END);
  if (!write_blobs(fd, blobs)) {
    int saved = errno;
    if (start >= 0) {
      (void)::ftruncate(fd, start);
    }
    fail(StatusCode::InternalError, std::string("journal: tile pack write failed: ") + std::strerror(saved));
  }
  if (!sync(fd)) {
    fail(StatusCode::InternalError, std::string("journal: tile pack fsync failed: ") + std::strerror(errno));
  }
}

void Journal::close(const std::string &document_id) {
  close_file(path_for(document_id));
  close_file(pack_path(document_id));
}

void Journal::close_all() {
  for (auto &entry : fds_) {
    ::fsync(entry.second.get());
  }
  fds_.clear();
}

void Journal::remove(const std::string &document_id) {
  close(document_id);
  ::unlink(path_for(document_id).c_str());
  ::unlink(pack_path(document_id).c_str());
}

void Journal::rename(const std::string &from, const std::string &to) {
  close(from);
  if (::rename(path_for(from).c_str(), path_for(to).c_str()) != 0) {
    fail(StatusCode::InternalError, "journal: cannot rename " + from + ": " + std::strerror(errno));
  }
  if (::rename(pack_path(from).c_str(), pack_path(to).c_str()) != 0 && errno != ENOENT) {
    const int saved = errno;
    (void)::rename(path_for(to).c_str(), path_for(from).c_str());
    fail(StatusCode::InternalError, "journal: cannot rename the tile pack of " + from + ": " + std::strerror(saved));
  }
}

void Journal::truncate(const std::string &document_id, std::uint64_t wal_bytes, std::uint64_t pack_bytes) {
  close(document_id);
  if (::truncate(path_for(document_id).c_str(), static_cast<off_t>(wal_bytes)) != 0) {
    fail(StatusCode::InternalError, "journal: cannot truncate " + document_id + ": " + std::strerror(errno));
  }
  struct stat st{};
  if (::stat(pack_path(document_id).c_str(), &st) == 0 && static_cast<std::uint64_t>(st.st_size) > pack_bytes) {
    (void)::truncate(pack_path(document_id).c_str(), static_cast<off_t>(pack_bytes));
  }
}

std::vector<std::string> Journal::list() const {
  std::vector<std::string> out;
  std::unique_ptr<DIR, int (*)(DIR *)> dir(::opendir(dir_.c_str()), ::closedir);
  if (!dir) {
    return out;
  }
  while (dirent *e = ::readdir(dir.get())) {
    std::string name = e->d_name;
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".wal") == 0) {
      out.push_back(name.substr(0, name.size() - 4));
    }
  }
  return out;
}

}
