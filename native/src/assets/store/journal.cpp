#include "editor/assets/store/journal.hpp"

#include "editor/assets/store/wal_frame.hpp"
#include "editor/base/c_handle.hpp"
#include "editor/base/durable.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/fault.hpp"
#include "editor/base/status.hpp"
#include "editor/base/temp_file.hpp"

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

bool write_torn(int fd, const char *data, std::size_t size, const char *point) {
  (void)point;
  const std::size_t first = EDITOR_FAULT_SPLIT(size);
  if (!write_all(fd, data, first)) {
    return false;
  }
  (void)EDITOR_FAULT(point);
  return write_all(fd, data + first, size - first);
}

bool synced(int fd, Durability level, const char *point) {
  (void)point;
  if (EDITOR_FAULT(point) == fault::Action::Fail) {
    errno = EIO;
    return false;
  }
  return sync_file(fd, level);
}

bool truncate_synced(const std::string &path, off_t size, Durability level) {
  UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CLOEXEC));
  if (!fd || ::ftruncate(fd.get(), size) != 0 || !sync_file(fd.get(), level)) {
    return false;
  }
  (void)EDITOR_FAULT("truncate.synced");
  return true;
}

bool ends_with(const std::string &name, const char *suffix) {
  const std::size_t n = std::strlen(suffix);
  return name.size() > n && name.compare(name.size() - n, n, suffix) == 0;
}

}

bool valid_segment_name(const std::string &name) {
  if (name.empty() || name.size() > 96) {
    return false;
  }
  for (const char c : name) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (!ok) {
      return false;
    }
  }
  return true;
}

void encode_pack_header(std::uint8_t *header, const PackBlob &blob) {
  std::memcpy(header, kPackMagic, 4);
  header[4] = static_cast<std::uint8_t>(blob.kind);
  std::memcpy(header + 5, blob.digest.data(), 32);
  store_be32(header + 37, static_cast<std::uint32_t>(blob.size));
}

bool has_pack_magic(const std::uint8_t *header) { return std::memcmp(header, kPackMagic, 4) == 0; }

PackHeader decode_pack_header(const std::uint8_t *header) {
  PackHeader h;
  h.kind = static_cast<PackKind>(header[4]);
  std::memcpy(h.digest.data(), header + 5, 32);
  h.size = load_be32(header + 37);
  return h;
}

Journal::Journal(std::string data_dir) : dir_(std::move(data_dir) + "/journal") {}

Journal::~Journal() { close_all(); }

std::string Journal::path_for(const std::string &document_id) const { return dir_ + "/" + document_id + ".wal"; }

std::string Journal::pack_path(const std::string &document_id) const { return dir_ + "/" + document_id + ".pack"; }

std::string Journal::segment_path(const std::string &segment) const { return dir_ + "/" + segment + ".seg"; }

std::string Journal::segment_pack_path(const std::string &segment) const { return dir_ + "/" + segment + ".segpack"; }

std::string Journal::wal_file(const std::string &document_id, const std::string &segment) const {
  return segment.empty() ? path_for(document_id) : segment_path(segment);
}

std::string Journal::pack_file(const std::string &document_id, const std::string &segment) const {
  return segment.empty() ? pack_path(document_id) : segment_pack_path(segment);
}

int Journal::open_file(const std::string &path) {
  auto it = fds_.find(path);
  if (it != fds_.end()) {
    return it->second.get();
  }
  if (!make_dirs(dir_)) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot create " + dir_ + ": " + std::strerror(saved));
  }
  struct stat st{};
  const bool fresh = ::stat(path.c_str(), &st) != 0;
  UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600));
  if (!fd) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot open " + path + ": " + std::strerror(saved));
  }
  if (fresh && !sync_dir()) {
    const int saved = errno;
    ::unlink(path.c_str());
    fail(StatusCode::InternalError, "journal: cannot sync " + dir_ + " after creating " + path + ": " + std::strerror(saved));
  }
  return fds_.emplace(path, std::move(fd)).first->second.get();
}

bool Journal::sync_dir() {
  if (!sync_directory(dir_, commit_sync_)) {
    return false;
  }
  (void)EDITOR_FAULT("dir.synced");
  return true;
}

bool Journal::roll_back(const std::string &document_id, int fd, off_t start) {
  const bool done = start >= 0 && EDITOR_FAULT("wal.rollback") != fault::Action::Fail && ::ftruncate(fd, start) == 0 &&
                    sync_file(fd, commit_sync_);
  if (!done) {
    broken_.insert(document_id);
  }
  return done;
}

void Journal::close_file(const std::string &path) {
  auto it = fds_.find(path);
  if (it != fds_.end()) {
    ::fsync(it->second.get());
    fds_.erase(it);
  }
}

void Journal::append(const std::string &document_id, const std::string &segment, const std::string &line) {
  refuse_broken(document_id);
  int fd = open_file(wal_file(document_id, segment));
  const std::string record = frame_wal_record(line);
  const off_t start = ::lseek(fd, 0, SEEK_END);
  const bool written = write_torn(fd, record.data(), record.size(), "wal.mid_write");
  int saved = errno;
  if (written) {
    (void)EDITOR_FAULT("wal.written");
    if (synced(fd, commit_sync_, "wal.fsync")) {
      (void)EDITOR_FAULT("wal.synced");
      return;
    }
    saved = errno;
  }
  const bool settled = roll_back(document_id, fd, start);
  throw JournalFailure(std::string("journal: ") + (written ? "fsync" : "write") + " failed: " + std::strerror(saved) +
                           (settled ? "; the record was rolled back, so the change was not committed"
                                    : "; rolling the record back failed too, so the change may or may not be on "
                                      "disk and the document is read-only"),
                       settled);
}

void Journal::append_request(const std::string &line, bool sync, const char *point) {
  (void)point;
  int fd = open_file(requests_path());
  const std::string record = frame_wal_record(line);
  const off_t start = ::lseek(fd, 0, SEEK_END);
  if (!write_torn(fd, record.data(), record.size(), "requests.mid_write") ||
      (sync && !synced(fd, commit_sync_, "requests.fsync"))) {
    const int saved = errno;
    if (start >= 0 && EDITOR_FAULT("requests.rollback") != fault::Action::Fail) {
      (void)::ftruncate(fd, start);
    }
    throw JournalFailure(std::string("journal: request log write failed: ") + std::strerror(saved), true);
  }
  if (point) {
    (void)EDITOR_FAULT(point);
  }
}

void Journal::rewrite_requests(const std::vector<std::string> &lines) {
  close_file(requests_path());
  const std::string path = requests_path();
  TempFile tmp(path + ".tmp");
  {
    UniqueFd fd(::open(tmp.path().c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    bool ok = static_cast<bool>(fd);
    for (const std::string &line : lines) {
      const std::string record = frame_wal_record(line);
      ok = ok && write_all(fd.get(), record.data(), record.size());
    }
    if (!ok || !sync_file(fd.get(), commit_sync_)) {
      const int saved = errno;
      fail(StatusCode::InternalError, "journal: cannot rewrite the request log: " + std::string(std::strerror(saved)));
    }
  }
  if (::rename(tmp.path().c_str(), path.c_str()) != 0) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot replace the request log: " + std::string(std::strerror(saved)));
  }
  tmp.commit();
  (void)sync_dir();
}

void Journal::rename_pack(const std::string &from, const std::string &to) {
  if (::rename(pack_path(from).c_str(), pack_path(to).c_str()) == 0) {
    (void)sync_dir();
  }
}

void Journal::refuse_broken(const std::string &document_id) const {
  if (broken(document_id)) {
    fail(StatusCode::PermissionDenied, "document " + document_id +
                                           " is read-only: a failed journal write could not be rolled back, so its "
                                           "last change may or may not be on disk; save a copy and reopen it");
  }
}

namespace {

bool write_blobs(int fd, const std::vector<PackBlob> &blobs) {
  for (const PackBlob &b : blobs) {
    std::uint8_t header[kPackHeader];
    encode_pack_header(header, b);
    if (!write_all(fd, reinterpret_cast<const char *>(header), kPackHeader) ||
        !write_torn(fd, reinterpret_cast<const char *>(b.data), b.size, "pack.mid_write")) {
      return false;
    }
  }
  return true;
}

}

void Journal::link(const std::string &document_id, const std::string &from, const std::string &to,
                   const std::string &line) {
  refuse_broken(document_id);
  const std::string next = segment_path(to);
  (void)open_file(next);
  try {
    append(document_id, from, line);
  } catch (...) {
    close_file(next);
    ::unlink(next.c_str());
    (void)sync_dir();
    throw;
  }
  close(document_id, from);
  (void)EDITOR_FAULT("checkpoint.rotated");
}

void Journal::install(const CheckpointPlan &plan) const {
  const std::string wal = path_for(plan.document_id);
  const std::string pack = pack_file(plan.document_id, plan.pack);
  TempFile wal_tmp(wal + ".tmp");
  TempFile pack_tmp(pack + ".tmp");
  auto write_file = [&](const std::string &path, auto &&body) {
    UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    if (!fd || !body(fd.get()) || !sync_file(fd.get(), Durability::Device)) {
      const int saved = errno;
      fail(StatusCode::InternalError, "journal: checkpoint write failed for " + path + ": " + std::strerror(saved));
    }
  };
  auto settle = [&](const char *what) {
    if (!sync_directory(dir_, Durability::Device)) {
      const int saved = errno;
      fail(StatusCode::InternalError, std::string("journal: cannot sync ") + dir_ + " after the checkpoint " + what +
                                          ": " + std::strerror(saved));
    }
  };
  if (plan.write_pack) {
    write_file(pack_tmp.path(), [&](int fd) { return write_blobs(fd, plan.blobs); });
  }
  write_file(wal_tmp.path(), [&](int fd) {
    const std::string record = frame_wal_record(plan.line);
    return write_all(fd, record.data(), record.size());
  });
  (void)EDITOR_FAULT("checkpoint.temp");
  if (::rename(wal_tmp.path().c_str(), wal.c_str()) != 0) {
    const int saved = errno;
    fail(StatusCode::InternalError, std::string("journal: checkpoint rename failed: ") + std::strerror(saved));
  }
  wal_tmp.commit();
  settle("log rename");
  (void)EDITOR_FAULT("checkpoint.renamed");
  if (plan.write_pack) {
    if (::rename(pack_tmp.path().c_str(), pack.c_str()) != 0) {
      const int saved = errno;
      fail(StatusCode::InternalError, std::string("journal: checkpoint pack rename failed: ") + std::strerror(saved));
    }
    pack_tmp.commit();
    settle("pack rename");
  }
  (void)EDITOR_FAULT("checkpoint.installed");
  for (const std::string &segment : plan.drop_logs) {
    ::unlink(segment_path(segment).c_str());
    (void)EDITOR_FAULT("checkpoint.retiring");
  }
  for (const std::string &segment : plan.retire) {
    ::unlink(segment_pack_path(segment).c_str());
  }
  if (!plan.drop_logs.empty() || !plan.retire.empty()) {
    (void)sync_directory(dir_, Durability::Os);
  }
  (void)EDITOR_FAULT("checkpoint.retired");
}

void Journal::store(const std::string &document_id, const std::string &segment, const std::vector<PackBlob> &blobs) {
  if (blobs.empty()) {
    return;
  }
  refuse_broken(document_id);
  int fd = open_file(pack_file(document_id, segment));
  off_t start = ::lseek(fd, 0, SEEK_END);
  if (!write_blobs(fd, blobs)) {
    int saved = errno;
    if (start >= 0) {
      (void)::ftruncate(fd, start);
    }
    throw JournalFailure(std::string("journal: tile pack write failed: ") + std::strerror(saved), true);
  }
  if (!sync_file(fd, commit_sync_)) {
    const int saved = errno;
    throw JournalFailure(std::string("journal: tile pack fsync failed: ") + std::strerror(saved), true);
  }
  (void)EDITOR_FAULT("pack.synced");
}

void Journal::close(const std::string &document_id, const std::string &segment) {
  close_file(wal_file(document_id, segment));
  close_file(pack_file(document_id, segment));
}

void Journal::close_all() {
  for (auto &entry : fds_) {
    ::fsync(entry.second.get());
  }
  fds_.clear();
}

void Journal::remove(const std::string &document_id, const std::vector<std::string> &segments) {
  close(document_id);
  if (EDITOR_FAULT("journal.unlink") == fault::Action::Fail) {
    return;
  }
  ::unlink(path_for(document_id).c_str());
  drop_segments(segments);
  ::unlink(pack_path(document_id).c_str());
  broken_.erase(document_id);
  (void)sync_dir();
}

void Journal::drop_segments(const std::vector<std::string> &segments) {
  for (const std::string &segment : segments) {
    close_file(segment_path(segment));
    close_file(segment_pack_path(segment));
    ::unlink(segment_path(segment).c_str());
    ::unlink(segment_pack_path(segment).c_str());
  }
}

void Journal::rename(const std::string &from, const std::string &to) {
  close(from);
  if (::rename(path_for(from).c_str(), path_for(to).c_str()) != 0) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot rename " + from + ": " + std::strerror(saved));
  }
  (void)EDITOR_FAULT("recover.renamed");
  if (::rename(pack_path(from).c_str(), pack_path(to).c_str()) != 0 && errno != ENOENT) {
    const int saved = errno;
    (void)::rename(path_for(to).c_str(), path_for(from).c_str());
    fail(StatusCode::InternalError, "journal: cannot rename the tile pack of " + from + ": " + std::strerror(saved));
  }
  (void)sync_dir();
}

void Journal::truncate(const std::string &document_id, const std::string &segment, std::uint64_t wal_bytes,
                       std::uint64_t pack_bytes) {
  close(document_id, segment);
  const std::string wal = wal_file(document_id, segment);
  const std::string pack = pack_file(document_id, segment);
  struct stat st{};
  if (::stat(wal.c_str(), &st) == 0 && static_cast<std::uint64_t>(st.st_size) > wal_bytes &&
      !truncate_synced(wal, static_cast<off_t>(wal_bytes), commit_sync_)) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot truncate " + document_id + ": " + std::strerror(saved));
  }
  if (::stat(pack.c_str(), &st) == 0 && static_cast<std::uint64_t>(st.st_size) > pack_bytes) {
    (void)truncate_synced(pack, static_cast<off_t>(pack_bytes), commit_sync_);
  }
}

std::size_t Journal::sweep() {
  std::vector<std::string> stale;
  {
    const UniqueDir dir(::opendir(dir_.c_str()));
    if (!dir) {
      return 0;
    }
    while (dirent *e = ::readdir(dir.get())) {
      const std::string name = e->d_name;
      if (ends_with(name, ".wal.tmp") || ends_with(name, ".pack.tmp") || ends_with(name, ".segpack.tmp") ||
          name == "requests.log.tmp") {
        stale.push_back(name);
      }
    }
  }
  std::size_t removed = 0;
  for (const std::string &name : stale) {
    if (::unlink((dir_ + "/" + name).c_str()) == 0) {
      ++removed;
    }
  }
  if (removed > 0) {
    (void)sync_dir();
  }
  return removed;
}

std::vector<std::string> Journal::segments() const {
  std::set<std::string> out;
  const UniqueDir dir(::opendir(dir_.c_str()));
  if (!dir) {
    return {};
  }
  while (dirent *e = ::readdir(dir.get())) {
    const std::string name = e->d_name;
    for (const char *suffix : {".seg", ".segpack"}) {
      if (ends_with(name, suffix)) {
        out.insert(name.substr(0, name.size() - std::strlen(suffix)));
      }
    }
  }
  return std::vector<std::string>(out.begin(), out.end());
}

std::vector<std::string> Journal::list() const {
  std::vector<std::string> out;
  const UniqueDir dir(::opendir(dir_.c_str()));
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
