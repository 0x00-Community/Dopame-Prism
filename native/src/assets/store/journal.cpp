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
  if (EDITOR_FAULT_SYNC(point, fd) == fault::Action::Fail) {
    errno = EIO;
    return false;
  }
  return sync_file(fd, level);
}

bool truncate_synced(const std::string &path, off_t size, Durability level) {
  UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CLOEXEC));
  if (!fd || EDITOR_FAULT("truncate") == fault::Action::Fail || ::ftruncate(fd.get(), size) != 0 ||
      !sync_file(fd.get(), level)) {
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

bool Journal::present() const {
  struct stat st{};
  return ::stat(dir_.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool Journal::exists(const std::string &name) const {
  struct stat st{};
  return ::lstat(path(name).c_str(), &st) == 0;
}

void Journal::ensure_directory() {
  if (!refused_.empty()) {
    throw JournalFailure("journal: " + refused_ + "; nothing was written", true);
  }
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

int Journal::writable(const std::string &name) const {
  auto it = fds_.find(name);
  if (it == fds_.end()) {
    fail(StatusCode::InternalError, "journal: " + name + " is not open for writing in this process; files from an "
                                    "earlier run are never appended to");
  }
  return it->second.get();
}

void Journal::create(const std::string &owner, const std::string &name, const std::string &first_line) {
  refuse_broken(owner);
  ensure_directory();
  // The owner's read-only flag exists before anything is written for it, so a failed write can set it without
  // allocating.
  broken_.try_emplace(owner, false);
  const std::string file = path(name);
  UniqueFd fd(::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_CLOEXEC, 0600));
  if (!fd) {
    const int saved = errno;
    throw JournalFailure("journal: cannot create " + name + ": " + std::strerror(saved) + "; nothing was written", true);
  }
  bool ok = true;
  if (!first_line.empty()) {
    const std::string record = frame_wal_record(first_line);
    ok = write_all(fd.get(), record.data(), record.size());
  }
  if (!ok || EDITOR_FAULT("log.create") == fault::Action::Fail || !sync_file(fd.get(), commit_sync_)) {
    const int saved = ok ? (errno ? errno : EIO) : errno;
    fd.reset();
    ::unlink(file.c_str());
    throw JournalFailure("journal: cannot write " + name + ": " + std::strerror(saved) + "; nothing was committed", true);
  }
  (void)EDITOR_FAULT("log.created");
  fds_.emplace(name, std::move(fd));
}

bool Journal::sync_dir() const {
  if (!sync_directory(dir_, commit_sync_)) {
    return false;
  }
  (void)EDITOR_FAULT("dir.synced");
  return true;
}

bool Journal::roll_back(const std::string &owner, int fd, off_t start) {
  const bool done = start >= 0 && EDITOR_FAULT("wal.rollback") != fault::Action::Fail && ::ftruncate(fd, start) == 0 &&
                    sync_file(fd, commit_sync_);
  if (!done) {
    mark_broken(owner);
  }
  return done;
}

void Journal::close_file(const std::string &name) {
  auto it = fds_.find(name);
  if (it != fds_.end()) {
    (void)sync_file(it->second.get(), commit_sync_);
    fds_.erase(it);
  }
}

void Journal::close(const std::string &name) { close_file(name); }

void Journal::append(const std::string &owner, const std::string &log, const std::string &line) {
  refuse_broken(owner);
  int fd = writable(log);
  const std::string record = frame_wal_record(line);
  const off_t start = ::lseek(fd, 0, SEEK_END);
  bool written = false;
  int saved = 0;
  try {
    written = write_torn(fd, record.data(), record.size(), "wal.mid_write");
    saved = errno;
    if (written) {
      (void)EDITOR_FAULT("wal.written");
      if (synced(fd, commit_sync_, "wal.fsync")) {
        (void)EDITOR_FAULT("wal.synced");
        return;
      }
      saved = errno;
    }
  } catch (...) {
    // Whatever left the write early, the bytes behind `start` are not a committed record: cut them off before
    // anything else can be appended after them. When that fails, the record may be on disk.
    if (!roll_back(owner, fd, start)) {
      throw JournalFailure("journal: the write was interrupted and rolling it back failed, so the change may or may "
                           "not be on disk and the document is read-only",
                           false);
    }
    throw;
  }
  const bool settled = roll_back(owner, fd, start);
  throw JournalFailure(std::string("journal: ") + (written ? "fsync" : "write") + " failed: " + std::strerror(saved) +
                           (settled ? "; the record was rolled back, so the change was not committed"
                                    : "; rolling the record back failed too, so the change may or may not be on "
                                      "disk and the document is read-only"),
                       settled);
}

int Journal::open_requests() {
  const std::string name = "requests.log";
  auto it = fds_.find(name);
  if (it != fds_.end()) {
    return it->second.get();
  }
  ensure_directory();
  const std::string file = requests_path();
  struct stat st{};
  const bool fresh = ::stat(file.c_str(), &st) != 0;
  UniqueFd fd(::open(file.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600));
  if (!fd) {
    const int saved = errno;
    throw JournalFailure("journal: cannot open " + file + ": " + std::strerror(saved), true);
  }
  if (fresh && !sync_dir()) {
    const int saved = errno;
    fd.reset();
    ::unlink(file.c_str());
    throw JournalFailure("journal: cannot sync " + dir_ + " after creating " + file + ": " + std::strerror(saved), true);
  }
  return fds_.emplace(name, std::move(fd)).first->second.get();
}

void Journal::append_request(const std::string &line, bool sync, const char *point) {
  if (!refused_.empty()) {
    throw JournalFailure("journal: " + refused_ + "; nothing was written", true);
  }
  int fd = open_requests();
  if (requests_unsynced_) {
    if (!sync_dir()) {
      const int saved = errno;
      throw JournalFailure("journal: the request log was replaced but " + dir_ + " still cannot be synced: " +
                               std::strerror(saved) + "; nothing was written",
                           true);
    }
    requests_unsynced_ = false;
  }
  if (requests_end_ >= 0 && requests_uncopied_) {
    // The bytes past the end were found at startup and their copy is not known to be on disk: they are copied
    // again, file and name synced, before anything cuts them off.
    if (!copy_tail(requests_path(), requests_end_, commit_sync_)) {
      const int saved = errno;
      throw JournalFailure(std::string("journal: the unfinished end of the request log could not be set aside: ") +
                               std::strerror(saved) + "; nothing was written",
                           true);
    }
    requests_uncopied_ = false;
  }
  if (requests_end_ >= 0) {
    if (EDITOR_FAULT("truncate") == fault::Action::Fail || ::ftruncate(fd, requests_end_) != 0 ||
        !sync_file(fd, commit_sync_)) {
      const int saved = errno;
      throw JournalFailure(std::string("journal: the request log still ends in a failed write that could not be removed: ") +
                               std::strerror(saved),
                           true);
    }
    requests_end_ = -1;
  }
  const std::string record = frame_wal_record(line);
  const off_t start = ::lseek(fd, 0, SEEK_END);
  bool ok = false;
  try {
    ok = write_torn(fd, record.data(), record.size(), "requests.mid_write") && (!sync || synced(fd, commit_sync_, "requests.fsync"));
  } catch (...) {
    // The partial record is cut off before the next request record goes in.
    if (start >= 0) {
      requests_end_ = start;
    }
    throw;
  }
  if (!ok) {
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

bool Journal::sync_requests() {
  UniqueFd fd(::open(requests_path().c_str(), O_RDONLY | O_CLOEXEC));
  if (!fd) {
    return errno == ENOENT;
  }
  return synced(fd.get(), commit_sync_, "requests.start_sync");
}

bool Journal::seal_requests(std::uint64_t end) {
  close_file("requests.log");
  const bool copied = copy_tail(requests_path(), static_cast<off_t>(end), commit_sync_);
  if (copied && truncate_synced(requests_path(), static_cast<off_t>(end), commit_sync_)) {
    return true;
  }
  requests_end_ = static_cast<off_t>(end);
  requests_uncopied_ = !copied;
  return false;
}

void Journal::rewrite_requests(const std::vector<std::string> &lines) {
  close_file("requests.log");
  ensure_directory();
  const std::string file = requests_path();
  std::string temporary;
  UniqueFd fd = create_temporary(file, temporary);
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
    throw JournalFailure("journal: cannot rewrite the request log: " + std::string(std::strerror(saved)), true);
  }
  fd = UniqueFd();
  (void)EDITOR_FAULT("requests.temp");
  if (EDITOR_FAULT("requests.rename") == fault::Action::Fail || ::rename(tmp.path().c_str(), file.c_str()) != 0) {
    const int saved = errno ? errno : EIO;
    throw JournalFailure("journal: cannot replace the request log: " + std::string(std::strerror(saved)), true);
  }
  tmp.commit();
  // Until the folder is synced a power loss may bring the old log back, without anything appended to the new one.
  requests_unsynced_ = true;
  (void)EDITOR_FAULT("requests.renamed");
  if (EDITOR_FAULT("requests.dir_sync") == fault::Action::Fail || !sync_dir()) {
    const int saved = errno;
    throw JournalFailure("journal: the request log was replaced but " + dir_ + " could not be synced: " +
                             std::strerror(saved) + "; no record goes in until it can be",
                         false);
  }
  requests_unsynced_ = false;
  (void)EDITOR_FAULT("requests.dir_synced");
}

bool Journal::broken(const std::string &owner) const {
  if (all_broken_) {
    return true;
  }
  auto it = broken_.find(owner);
  return it != broken_.end() && it->second;
}

void Journal::mark_broken(const std::string &owner) noexcept {
  auto it = broken_.find(owner);
  if (it != broken_.end()) {
    it->second = true;
    return;
  }
  try {
    broken_.emplace(owner, true);
  } catch (...) {
    // No flag to set: every document becomes read-only rather than this one staying writable.
    all_broken_ = true;
  }
}

std::vector<std::string> Journal::broken_ids() const {
  std::vector<std::string> out;
  for (const auto &kv : broken_) {
    if (kv.second || all_broken_) {
      out.push_back(kv.first);
    }
  }
  return out;
}

void Journal::refuse_broken(const std::string &owner) const {
  if (broken(owner)) {
    throw JournalReadOnly("document " + owner +
                          " is read-only: a failed journal write could not be rolled back, so its last change may or "
                          "may not be on disk; save a copy and reopen it");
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

bool link_or_rename(const std::string &from, const std::string &to, bool &linked) {
  linked = false;
  if (EDITOR_FAULT("manifest.link") == fault::Action::Fail) {
    errno = EIO;
    return false;
  }
  if (::link(from.c_str(), to.c_str()) == 0) {
    linked = true;
    return true;
  }
  if (errno != EPERM && errno != ENOTSUP && errno != EOPNOTSUPP && errno != EMLINK) {
    return false;
  }
  struct stat st{};
  if (::lstat(to.c_str(), &st) == 0) {
    errno = EEXIST;
    return false;
  }
  return ::rename(from.c_str(), to.c_str()) == 0;
}

}

void Journal::write_new(const NewFile &file) const {
  const std::string target = path(file.name);
  UniqueFd fd(::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600));
  if (!fd) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot create " + file.name + ": " + std::strerror(saved));
  }
  TempFile cleanup(target);
  bool ok = true;
  for (const std::string *line : {&file.first_line, &file.line}) {
    if (ok && !line->empty()) {
      const std::string record = frame_wal_record(*line);
      ok = write_all(fd.get(), record.data(), record.size());
    }
  }
  if (ok && file.blobs) {
    ok = write_blobs(fd.get(), *file.blobs);
  }
  if (!ok || !sync_file(fd.get(), Durability::Device)) {
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: checkpoint write failed for " + file.name + ": " + std::strerror(saved));
  }
  cleanup.commit();
}

void Journal::publish(const std::string &name, const std::string &line, Durability level) const {
  if (!refused_.empty()) {
    throw JournalFailure("journal: " + refused_ + "; the previous layout stays in effect", true);
  }
  const std::string target = path(name);
  // Every file the layout names (a new log and pack are created without a folder sync) has its name on disk before
  // the layout's own name can be: otherwise a power loss could keep a layout that names missing files. The sync
  // comes before the temporary file exists, so its name never outlives a crash.
  if (EDITOR_FAULT("manifest.names") == fault::Action::Fail || !sync_directory(dir_, level)) {
    const int saved = errno ? errno : EIO;
    throw JournalFailure("journal: cannot sync " + dir_ + " before publishing the layout " + name + ": " +
                             std::strerror(saved) + "; the previous layout stays in effect",
                         true);
  }
  std::string temporary;
  UniqueFd fd = create_temporary(target, temporary);
  TempFile tmp;
  if (fd) {
    tmp = TempFile(temporary);
  }
  const std::string record = frame_wal_record(line);
  if (!fd || !write_all(fd.get(), record.data(), record.size()) || !synced(fd.get(), level, "manifest.fsync")) {
    const int saved = errno;
    throw JournalFailure("journal: cannot write the layout " + name + ": " + std::strerror(saved) +
                             "; the previous layout stays in effect",
                         true);
  }
  fd = UniqueFd();
  (void)EDITOR_FAULT("manifest.temp");
  // Built before the layout becomes visible: once it is, a failure is reported as this, never as settled, and
  // reporting it allocates nothing.
  const JournalFailure unsettled("journal: the layout " + name + " was published but " + dir_ +
                                     " could not be synced; it may or may not survive a power loss",
                                 false);
  bool linked = false;
  if (!link_or_rename(tmp.path(), target, linked)) {
    const int saved = errno;
    throw JournalFailure("journal: cannot publish the layout " + name + ": " + std::strerror(saved) +
                             "; the previous layout stays in effect",
                         true);
  }
  // From here on the layout is visible under its name, so any failure leaves its fate unknown, never settled.
  try {
    if (linked) {
      tmp.discard();
    } else {
      tmp.commit();
    }
    (void)EDITOR_FAULT("manifest.linked");
    if (EDITOR_FAULT("manifest.dir_sync") == fault::Action::Fail || !sync_directory(dir_, level)) {
      throw unsettled;
    }
    (void)EDITOR_FAULT("dir.synced");
    (void)EDITOR_FAULT("manifest.published");
  } catch (...) {
    throw unsettled;
  }
}

void Journal::install(const CheckpointPlan &plan, std::atomic<bool> &published) const {
  std::vector<std::string> written;
  try {
    if (!plan.pack.name.empty()) {
      NewFile pack = plan.pack;
      pack.blobs = &plan.blobs;
      write_new(pack);
      written.push_back(pack.name);
    }
    write_new(plan.log);
    written.push_back(plan.log.name);
    (void)EDITOR_FAULT("checkpoint.temp");
    // publish() syncs the folder before the layout's name, which puts the new log and pack names on disk first.
    publish(plan.manifest, plan.manifest_line, Durability::Device);
  } catch (const JournalFailure &e) {
    if (e.settled()) {
      (void)unlink_names(written);
    }
    throw;
  } catch (...) {
    (void)unlink_names(written);
    throw;
  }
  published.store(true);
  (void)EDITOR_FAULT("checkpoint.installed");
  std::vector<std::string> failed = unlink_names(plan.superseded);
  (void)EDITOR_FAULT("checkpoint.retiring");
  if (!plan.superseded.empty() && !sync_dir()) {
    failed.push_back(dir_);
  }
  if (failed.empty()) {
    const std::vector<std::string> left = unlink_names(plan.old_manifests);
    failed.insert(failed.end(), left.begin(), left.end());
    (void)sync_dir();
  }
  (void)EDITOR_FAULT("checkpoint.retired");
  if (!failed.empty()) {
    std::fprintf(stderr, "[editor-worker] checkpoint of %s left %zu superseded file(s); the next start removes them\n",
                 plan.document_id.c_str(), failed.size());
  }
}

bool Journal::seal(const std::string &name) {
  auto it = fds_.find(name);
  if (it == fds_.end()) {
    return true;
  }
  // The file stays open: if the layout that seals it is never published, the log stays the tail.
  return EDITOR_FAULT("log.seal") != fault::Action::Fail && sync_file(it->second.get(), Durability::Device);
}

std::vector<std::string> Journal::unlink_names(const std::vector<std::string> &names) const {
  std::vector<std::string> failed;
  for (const std::string &name : names) {
    if (EDITOR_FAULT("journal.unlink") == fault::Action::Fail) {
      failed.push_back(name);
      continue;
    }
    if (::unlink(path(name).c_str()) == 0 || errno == ENOENT) {
      (void)EDITOR_FAULT("gc.unlinked");
      continue;
    }
    failed.push_back(name);
  }
  return failed;
}

void Journal::store(const std::string &owner, const std::string &pack, const std::vector<PackBlob> &blobs) {
  if (blobs.empty()) {
    return;
  }
  refuse_broken(owner);
  int fd = writable(pack);
  const off_t start = ::lseek(fd, 0, SEEK_END);
  bool written = false;
  int saved = 0;
  try {
    written = write_blobs(fd, blobs);
    saved = errno;
    if (written) {
      if (synced(fd, commit_sync_, "pack.fsync")) {
        (void)EDITOR_FAULT("pack.synced");
        return;
      }
      saved = errno;
    }
  } catch (...) {
    (void)roll_back(owner, fd, start);
    throw;
  }
  const bool settled = roll_back(owner, fd, start);
  throw JournalFailure(std::string("journal: tile pack ") + (written ? "fsync" : "write") + " failed: " +
                           std::strerror(saved) +
                           (settled ? "; the tiles were rolled back, so the change was not committed"
                                    : "; rolling them back failed too, so the document is read-only"),
                       settled);
}

void Journal::close_all() {
  for (auto &entry : fds_) {
    (void)sync_file(entry.second.get(), commit_sync_);
  }
  fds_.clear();
}

std::vector<std::string> Journal::names() const {
  std::vector<std::string> out;
  if (EDITOR_FAULT("dir.list") == fault::Action::Fail) {
    fail(StatusCode::InternalError, "journal: cannot list " + dir_ + ": " + std::strerror(EIO));
  }
  const UniqueDir dir(::opendir(dir_.c_str()));
  if (!dir) {
    if (errno == ENOENT) {
      return out;
    }
    // Never an empty folder: a listing that failed says nothing about what is there.
    const int saved = errno;
    fail(StatusCode::InternalError, "journal: cannot list " + dir_ + ": " + std::strerror(saved));
  }
  for (;;) {
    errno = 0;
    dirent *e = ::readdir(dir.get());
    if (!e) {
      if (errno != 0) {
        const int saved = errno;
        fail(StatusCode::InternalError, "journal: cannot list " + dir_ + ": " + std::strerror(saved));
      }
      break;
    }
    const std::string name = e->d_name;
    if (name != "." && name != "..") {
      out.push_back(name);
    }
  }
  return out;
}

bool Journal::readable(std::string &why) const {
  struct stat st{};
  if (::stat(dir_.c_str(), &st) != 0) {
    if (errno == ENOENT) {
      return true;
    }
    why = "the recovery folder " + dir_ + " cannot be read: " + std::strerror(errno);
    return false;
  }
  if (!S_ISDIR(st.st_mode)) {
    why = "the recovery folder " + dir_ + " is not a folder";
    return false;
  }
  if (::access(dir_.c_str(), R_OK | X_OK) != 0) {
    why = "the recovery folder " + dir_ + " cannot be read: " + std::strerror(errno);
    return false;
  }
  try {
    (void)names();
  } catch (const Error &e) {
    why = std::string("the recovery folder cannot be read: ") + e.what();
    return false;
  }
  return true;
}

std::uint64_t Journal::file_bytes(const std::string &name) const {
  struct stat st{};
  return ::lstat(path(name).c_str(), &st) == 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
}

}
