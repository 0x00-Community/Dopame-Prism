#include "editor/assets/store/journal.hpp"

#include "editor/assets/store/wal_frame.hpp"
#include "editor/base/c_handle.hpp"
#include "editor/base/durable.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/fault.hpp"
#include "editor/base/status.hpp"
#include "editor/base/temp_file.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

namespace editor {

namespace {

bool make_dirs(const std::string &path, Durability level) {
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
    if (::mkdir(partial.c_str(), 0700) == 0) {
      if (EDITOR_FAULT("dir.parent") == fault::Action::Fail || !sync_parent(partial, level)) {
        return false;
      }
    } else if (errno != EEXIST) {
      return false;
    } else if (!sync_parent(partial, level) && errno != EACCES && errno != EPERM && errno != EROFS && errno != EINVAL) {
      return false;
    }
  }
  struct stat st{};
  return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

UniqueFd create_temporary(const std::string &final_path, std::string &path) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  for (int attempt = 0; attempt < 64; ++attempt) {
    path = final_path + "." + std::to_string(::getpid()) + "-" + std::to_string(stamp) + "-" + std::to_string(attempt) + ".tmp";
    UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (fd || errno != EEXIST) {
      return fd;
    }
  }
  errno = EEXIST;
  return UniqueFd();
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

bool copy_tail(const std::string &path, off_t from, Durability level) {
  UniqueFd in(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
  if (!in || ::lseek(in.get(), from, SEEK_SET) != from) {
    return false;
  }
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  std::string into;
  UniqueFd out;
  for (int attempt = 0; attempt < 64 && !out; ++attempt) {
    into = path + ".cut-" + std::to_string(from) +
           (attempt == 0 ? "" : "-" + std::to_string(stamp) + "-" + std::to_string(attempt));
    out = UniqueFd(::open(into.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
    if (!out && errno != EEXIST) {
      return false;
    }
  }
  if (!out) {
    return false;
  }
  char buffer[1 << 16];
  for (;;) {
    const ssize_t n = ::read(in.get(), buffer, sizeof buffer);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n < 0) {
      return false;
    }
    if (n == 0) {
      break;
    }
    if (!write_all(out.get(), buffer, static_cast<std::size_t>(n))) {
      return false;
    }
  }
  return sync_file(out.get(), level) && sync_parent(into, level);
}

bool ends_with(const std::string &name, const char *suffix) {
  const std::size_t n = std::strlen(suffix);
  return name.size() > n && name.compare(name.size() - n, n, suffix) == 0;
}

}

bool temporary_name(const std::string &name) { return ends_with(name, ".tmp"); }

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

void Journal::ensure_directory() {
  if (dir_ready_) {
    return;
  }
  if (!make_dirs(dir_, commit_sync_) || !sync_parent(dir_, commit_sync_)) {
    const int saved = errno;
    throw JournalFailure("journal: cannot create or sync " + dir_ + ": " + std::strerror(saved) +
                             "; nothing was written, so the change was not committed",
                         true);
  }
  dir_ready_ = true;
}

int Journal::open_file(const std::string &path) {
  auto it = fds_.find(path);
  if (it != fds_.end()) {
    return it->second.get();
  }
  ensure_directory();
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
    (void)sync_file(it->second.get(), commit_sync_);
    fds_.erase(it);
  }
}

bool Journal::unlink_file(const std::string &path, std::vector<std::string> &failed) {
  if (EDITOR_FAULT("journal.unlink") == fault::Action::Fail) {
    failed.push_back(path);
    return false;
  }
  if (::unlink(path.c_str()) == 0 || errno == ENOENT) {
    return true;
  }
  failed.push_back(path);
  return false;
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
  int fd = open_file(requests_path());
  if (requests_end_ >= 0) {
    if (::ftruncate(fd, requests_end_) != 0 || !sync_file(fd, commit_sync_)) {
      const int saved = errno;
      throw JournalFailure(std::string("journal: the request log still ends in a failed write that could not be removed: ") +
                               std::strerror(saved),
                           true);
    }
    requests_end_ = -1;
  }
  const std::string record = frame_wal_record(line);
  const off_t start = ::lseek(fd, 0, SEEK_END);
  const bool written = write_torn(fd, record.data(), record.size(), "requests.mid_write");
  if (!written || (sync && !synced(fd, commit_sync_, "requests.fsync"))) {
    const int saved = errno;
    const bool settled = start >= 0 && EDITOR_FAULT("requests.rollback") != fault::Action::Fail &&
                         ::ftruncate(fd, start) == 0 && sync_file(fd, commit_sync_);
    if (!settled && start >= 0) {
      requests_end_ = start;
    }
    throw JournalFailure(std::string("journal: request log write failed: ") + std::strerror(saved) +
                             (settled ? "; the record was rolled back" : "; rolling it back failed too, so it may or may not be on disk"),
                         settled);
  }
  if (point) {
    (void)EDITOR_FAULT(point);
  }
}

bool Journal::seal_requests(std::uint64_t end) {
  close_file(requests_path());
  if (copy_tail(requests_path(), static_cast<off_t>(end), commit_sync_) &&
      truncate_synced(requests_path(), static_cast<off_t>(end), commit_sync_)) {
    return true;
  }
  requests_end_ = static_cast<off_t>(end);
  return false;
}

void Journal::rewrite_requests(const std::vector<std::string> &lines) {
  close_file(requests_path());
  ensure_directory();
  const std::string path = requests_path();
  std::string temporary;
  UniqueFd fd = create_temporary(path, temporary);
  TempFile tmp;
  if (fd) {
    tmp = TempFile(temporary);
  }
  bool ok = static_cast<bool>(fd);
  for (const std::string &line : lines) {
    const std::string record = frame_wal_record(line);
    ok = ok && write_all(fd.get(), record.data(), record.size());
  }
  if (!ok || !sync_file(fd.get(), commit_sync_)) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot rewrite the request log: " + std::string(std::strerror(saved)));
  }
  fd = UniqueFd();
  (void)EDITOR_FAULT("requests.temp");
  if (::rename(tmp.path().c_str(), path.c_str()) != 0) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot replace the request log: " + std::string(std::strerror(saved)));
  }
  tmp.commit();
  (void)EDITOR_FAULT("requests.renamed");
  if (!sync_dir()) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: the request log was replaced but " + dir_ + " could not be synced: " +
                                        std::strerror(saved));
  }
}

bool Journal::rename_pack(const std::string &from, const std::string &to) {
  return ::rename(pack_path(from).c_str(), pack_path(to).c_str()) == 0 && sync_dir();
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
  } catch (const JournalFailure &e) {
    close_file(next);
    std::vector<std::string> failed;
    if (!e.settled() || !unlink_file(next, failed) || !sync_dir()) {
      std::fprintf(stderr, "[editor-worker] kept journal segment %s: the link to it may be on disk\n", to.c_str());
    }
    throw;
  } catch (...) {
    close_file(next);
    std::vector<std::string> failed;
    if (!unlink_file(next, failed) || !sync_dir()) {
      std::fprintf(stderr, "[editor-worker] kept journal segment %s: it could not be removed\n", to.c_str());
    }
    throw;
  }
  close(document_id, from);
  (void)EDITOR_FAULT("checkpoint.rotated");
}

void Journal::install(const CheckpointPlan &plan) const {
  const std::string wal = path_for(plan.document_id);
  const std::string pack = pack_file(plan.document_id, plan.pack);
  TempFile wal_tmp;
  TempFile pack_tmp;
  auto write_file = [&](const std::string &final_path, TempFile &tmp, auto &&body) {
    std::string path;
    UniqueFd fd = create_temporary(final_path, path);
    if (fd) {
      tmp = TempFile(path);
    }
    if (!fd || !body(fd.get()) || !sync_file(fd.get(), Durability::Device)) {
      const int saved = errno;
      fail(StatusCode::InternalError, "journal: checkpoint write failed for " + final_path + ": " + std::strerror(saved));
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
    write_file(pack, pack_tmp, [&](int fd) { return write_blobs(fd, plan.blobs); });
  }
  write_file(wal, wal_tmp, [&](int fd) {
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
  std::vector<std::string> failed;
  for (const std::string &segment : plan.drop_logs) {
    if (::unlink(segment_path(segment).c_str()) != 0 && errno != ENOENT) {
      failed.push_back(segment + ".seg");
    }
    (void)EDITOR_FAULT("checkpoint.retiring");
  }
  for (const std::string &segment : plan.retire) {
    if (::unlink(segment_pack_path(segment).c_str()) != 0 && errno != ENOENT) {
      failed.push_back(segment + ".segpack");
    }
  }
  if ((!plan.drop_logs.empty() || !plan.retire.empty()) && !sync_directory(dir_, Durability::Os)) {
    failed.push_back(dir_);
  }
  for (const std::string &name : failed) {
    std::fprintf(stderr, "[editor-worker] kept %s after the checkpoint of %s: it could not be removed or synced\n",
                 name.c_str(), plan.document_id.c_str());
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
    (void)sync_file(entry.second.get(), commit_sync_);
  }
  fds_.clear();
}

std::vector<std::string> Journal::remove(const std::string &document_id, const std::vector<std::string> &segments) {
  close(document_id);
  std::vector<std::string> failed;
  if (!unlink_file(path_for(document_id), failed)) {
    return failed;
  }
  for (const std::string &name : drop_segments(segments)) {
    failed.push_back(name);
  }
  (void)unlink_file(pack_path(document_id), failed);
  if (EDITOR_FAULT("remove.dir_sync") == fault::Action::Fail || !sync_dir()) {
    failed.push_back(dir_);
  }
  if (failed.empty()) {
    broken_.erase(document_id);
  }
  return failed;
}

std::vector<std::string> Journal::drop_segments(const std::vector<std::string> &segments) {
  std::vector<std::string> failed;
  for (const std::string &segment : segments) {
    close_file(segment_path(segment));
    close_file(segment_pack_path(segment));
    (void)unlink_file(segment_path(segment), failed);
    (void)unlink_file(segment_pack_path(segment), failed);
  }
  return failed;
}

void Journal::rename(const std::string &from, const std::string &to) {
  close(from);
  struct stat st{};
  if (::stat(path_for(to).c_str(), &st) == 0 || ::stat(pack_path(to).c_str(), &st) == 0) {
    fail(StatusCode::InternalError, "journal: cannot rename " + from + " to " + to + ": files named " + to + " already exist");
  }
  if (::rename(path_for(from).c_str(), path_for(to).c_str()) != 0) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot rename " + from + ": " + std::strerror(saved));
  }
  (void)EDITOR_FAULT("recover.renamed");
  if (::rename(pack_path(from).c_str(), pack_path(to).c_str()) != 0 && errno != ENOENT) {
    const int saved = errno;
    const bool undone = ::rename(path_for(to).c_str(), path_for(from).c_str()) == 0;
    fail(StatusCode::InternalError, "journal: cannot rename the tile pack of " + from + ": " + std::strerror(saved) +
                                        (undone ? "" : "; the log keeps the new name and is finished at the next start"));
  }
  if (!sync_dir()) {
    std::fprintf(stderr, "[editor-worker] %s could not be synced after renaming %s to %s; the next start finishes it\n",
                 dir_.c_str(), from.c_str(), to.c_str());
  }
}

void Journal::truncate(const std::string &document_id, const std::string &segment, std::uint64_t wal_bytes,
                       std::uint64_t pack_bytes) {
  close(document_id, segment);
  const std::pair<std::string, std::uint64_t> parts[] = {{wal_file(document_id, segment), wal_bytes},
                                                         {pack_file(document_id, segment), pack_bytes}};
  for (const auto &[path, keep] : parts) {
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0 || static_cast<std::uint64_t>(st.st_size) <= keep) {
      continue;
    }
    if (!copy_tail(path, static_cast<off_t>(keep), commit_sync_)) {
      const int saved = errno;
      fail(StatusCode::InternalError, "journal: cannot keep a copy of the end of " + path + " before cutting it: " +
                                          std::strerror(saved) + "; nothing was cut");
    }
  }
  for (const auto &[path, keep] : parts) {
    struct stat st{};
    if (::stat(path.c_str(), &st) == 0 && static_cast<std::uint64_t>(st.st_size) > keep &&
        !truncate_synced(path, static_cast<off_t>(keep), commit_sync_)) {
      const int saved = errno;
      fail(StatusCode::InternalError, "journal: cannot truncate " + path + " of " + document_id + ": " + std::strerror(saved));
    }
  }
}

std::vector<std::string> Journal::names() const {
  std::vector<std::string> out;
  const UniqueDir dir(::opendir(dir_.c_str()));
  if (!dir) {
    return out;
  }
  while (dirent *e = ::readdir(dir.get())) {
    const std::string name = e->d_name;
    if (name != "." && name != "..") {
      out.push_back(name);
    }
  }
  return out;
}

std::uint64_t Journal::file_bytes(const std::string &name) const {
  struct stat st{};
  return ::stat((dir_ + "/" + name).c_str(), &st) == 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
}

std::vector<KeptFile> Journal::temporaries() const {
  std::vector<KeptFile> out;
  for (const std::string &name : names()) {
    if (temporary_name(name)) {
      out.push_back(KeptFile{name, file_bytes(name)});
    }
  }
  return out;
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
