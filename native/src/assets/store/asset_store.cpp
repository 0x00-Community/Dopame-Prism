#include "editor/assets/store/asset_store.hpp"

#include "editor/base/durable.hpp"
#include "editor/base/status.hpp"
#include "editor/base/temp_file.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace editor {

namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t kDiskMargin = std::uint64_t{256} << 20;

std::int64_t steady_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

bool write_at(int fd, const std::uint8_t *data, std::size_t size, std::uint64_t offset) {
  while (size > 0) {
    ssize_t n = ::pwrite(fd, data, size, static_cast<off_t>(offset));
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    data += n;
    size -= static_cast<std::size_t>(n);
    offset += static_cast<std::uint64_t>(n);
  }
  return true;
}

bool read_at(int fd, std::uint8_t *data, std::size_t size, std::uint64_t offset) {
  while (size > 0) {
    ssize_t n = ::pread(fd, data, size, static_cast<off_t>(offset));
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    if (n == 0) {
      return false;
    }
    data += n;
    size -= static_cast<std::size_t>(n);
    offset += static_cast<std::uint64_t>(n);
  }
  return true;
}

std::string errno_text() { return std::strerror(errno); }

bool pid_alive(long pid) { return pid > 0 && (::kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM); }

void remove_stale(const fs::path &root) {
  std::error_code ec;
  for (const auto &item : fs::directory_iterator(root, ec)) {
    const std::string name = item.path().filename().string();
    if (name.empty() || !std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; })) {
      continue;
    }
    long pid = std::strtol(name.c_str(), nullptr, 10);
    if (pid != static_cast<long>(::getpid()) && !pid_alive(pid)) {
      fs::remove_all(item.path(), ec);
    }
  }
}

}

AssetStore::AssetStore(const std::string &data_dir, Clock clock) : clock_(std::move(clock)) {
  fs::path root = fs::path(data_dir) / "assets";
  std::error_code ec;
  fs::create_directories(root, ec);
  remove_stale(root);
  fs::path mine = root / std::to_string(::getpid());
  fs::remove_all(mine, ec);
  fs::create_directories(mine, ec);
  dir_ = mine.string();
}

AssetStore::~AssetStore() {
  while (!entries_.empty()) {
    drop(entries_.begin());
  }
  std::error_code ec;
  fs::remove_all(dir_, ec);
}

std::int64_t AssetStore::now() const { return clock_ ? clock_() : steady_ms(); }

std::uint64_t AssetStore::live_bytes() const {
  std::uint64_t total = 0;
  for (const auto &kv : entries_) {
    total += kv.second.info.size;
  }
  return total;
}

std::string AssetStore::path_of(const Entry &e) const { return dir_ + "/" + e.info.id + (e.ready ? ".bin" : ".part"); }

void AssetStore::drop(std::map<std::string, Entry>::iterator it) {
  it->second.fd.reset();
  ::unlink(path_of(it->second).c_str());
  entries_.erase(it);
}

void AssetStore::sweep() {
  const std::int64_t t = now();
  for (auto it = entries_.begin(); it != entries_.end();) {
    auto next = std::next(it);
    if (it->second.expires <= t) {
      drop(it);
    }
    it = next;
  }
}

AssetStore::Entry &AssetStore::entry(const std::string &id) {
  auto it = entries_.find(id);
  if (it == entries_.end()) {
    fail(StatusCode::NotFound, "asset " + id + " does not exist or its lease expired");
  }
  it->second.expires = now() + kAssetLeaseMs;
  return it->second;
}

AssetStore::Entry &AssetStore::uploading(const std::string &id) {
  Entry &e = entry(id);
  if (e.ready || e.output) {
    fail(StatusCode::InvalidArgument, "asset " + e.info.id + " is not an upload in progress");
  }
  return e;
}

void AssetStore::reserve(std::uint64_t size) {
  if (size > kMaxAssetBytes) {
    fail(StatusCode::OutOfBudget, "asset of " + std::to_string(size) + " bytes exceeds max_asset");
  }
  if (entries_.size() >= kMaxLiveAssets) {
    fail(StatusCode::OutOfBudget, "too many live assets; release or abort some first");
  }
  if (live_bytes() + size > kMaxLiveAssetBytes) {
    fail(StatusCode::OutOfBudget, "live assets would exceed the asset store budget");
  }
  struct statvfs vfs{};
  if (::statvfs(dir_.c_str(), &vfs) == 0) {
    std::uint64_t free_bytes = static_cast<std::uint64_t>(vfs.f_bavail) * static_cast<std::uint64_t>(vfs.f_frsize);
    if (free_bytes < size + kDiskMargin) {
      fail(StatusCode::OutOfBudget, "not enough free disk space for the asset");
    }
  }
}

AssetUpload AssetStore::begin(std::int64_t size, std::int64_t chunk, const std::string &name, const std::string &mime) {
  sweep();
  if (size < 0) {
    fail(StatusCode::InvalidArgument, "size must be >= 0");
  }
  if (chunk < static_cast<std::int64_t>(kMinChunkBytes) || chunk > static_cast<std::int64_t>(kMaxChunkBytes)) {
    fail(StatusCode::InvalidArgument, "chunk_bytes must be between 64 KiB and 16 MiB");
  }
  reserve(static_cast<std::uint64_t>(size));
  Entry e;
  e.info.id = "A" + std::to_string(++next_id_);
  e.info.name = name;
  e.info.mime = mime;
  e.info.size = static_cast<std::uint64_t>(size);
  e.chunk_bytes = static_cast<std::size_t>(chunk);
  std::size_t count = static_cast<std::size_t>((e.info.size + e.chunk_bytes - 1) / e.chunk_bytes);
  e.received.assign(count, false);
  e.digests.assign(count, Sha256Digest{});
  e.expires = now() + kAssetLeaseMs;
  AssetUpload result{e.info.id, e.chunk_bytes, count};
  TempFile file(path_of(e));
  e.fd.reset(::open(file.path().c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
  if (!e.fd) {
    fail(StatusCode::InternalError, "cannot create asset file: " + errno_text());
  }
  if (::ftruncate(e.fd.get(), static_cast<off_t>(e.info.size)) != 0) {
    fail(StatusCode::OutOfBudget, "cannot size asset file: " + errno_text());
  }
  insert(std::move(e), file);
  return result;
}

void AssetStore::insert(Entry &&e, TempFile &file) {
  std::string id = e.info.id;
  entries_.emplace(std::move(id), std::move(e));
  file.commit();
}

void AssetStore::publish(Entry &e) {
  if (e.fd && !sync_file(e.fd.get())) {
    fail(StatusCode::InternalError, "cannot flush asset file: " + errno_text());
  }
  const std::string part = path_of(e);
  e.ready = true;
  if (::rename(part.c_str(), path_of(e).c_str()) != 0) {
    e.ready = false;
    fail(StatusCode::InternalError, "cannot publish asset file: " + errno_text());
  }
  e.fd.reset();
  if (!sync_parent(path_of(e))) {
    fail(StatusCode::InternalError, "cannot flush the asset directory: " + errno_text());
  }
}

void AssetStore::advance_hash(Entry &e) {
  while (e.hashed < e.info.size) {
    std::size_t index = static_cast<std::size_t>(e.hashed / e.chunk_bytes);
    if (!e.received[index]) {
      return;
    }
    std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(e.chunk_bytes, e.info.size - e.hashed));
    std::vector<std::uint8_t> buf(n);
    if (!read_at(e.fd.get(), buf.data(), n, e.hashed)) {
      fail(StatusCode::InternalError, "cannot read back asset chunk: " + errno_text());
    }
    e.running.update(buf.data(), n);
    e.hashed += n;
  }
}

AssetChunkReceipt AssetStore::chunk(const std::string &id, std::int64_t offset, const std::string *sha256_hex,
                                    const std::uint8_t *data, std::size_t size) {
  sweep();
  Entry &e = uploading(id);
  if (e.info.size == 0) {
    fail(StatusCode::InvalidArgument, "an empty asset takes no chunks; commit it directly");
  }
  if (offset < 0 || static_cast<std::uint64_t>(offset) >= std::max<std::uint64_t>(e.info.size, 1) ||
      static_cast<std::uint64_t>(offset) % e.chunk_bytes != 0) {
    fail(StatusCode::InvalidArgument, "offset must be a multiple of chunk_bytes inside the asset");
  }
  const std::uint64_t at = static_cast<std::uint64_t>(offset);
  const std::size_t index = static_cast<std::size_t>(at / e.chunk_bytes);
  const std::size_t expected = static_cast<std::size_t>(std::min<std::uint64_t>(e.chunk_bytes, e.info.size - at));
  if (size != expected) {
    fail(StatusCode::InvalidArgument, "chunk at offset " + std::to_string(at) + " has " + std::to_string(size) +
                                          " bytes, expected " + std::to_string(expected));
  }
  Sha256Digest digest = sha256(data, size);
  if (sha256_hex && *sha256_hex != to_hex(digest)) {
    fail(StatusCode::Interrupted, "chunk at offset " + std::to_string(at) + " failed its checksum; send it again");
  }
  if (e.received[index]) {
    if (e.digests[index] != digest) {
      fail(StatusCode::InvalidArgument,
           "chunk at offset " + std::to_string(at) + " was already received with other bytes");
    }
  } else {
    if (at == e.hashed) {
      if (!write_at(e.fd.get(), data, size, at)) {
        fail(StatusCode::InternalError, "cannot write asset chunk: " + errno_text());
      }
      e.running.update(data, size);
      e.hashed += size;
    } else if (!write_at(e.fd.get(), data, size, at)) {
      fail(StatusCode::InternalError, "cannot write asset chunk: " + errno_text());
    }
    e.received[index] = true;
    e.digests[index] = digest;
    advance_hash(e);
  }
  std::uint64_t got = 0;
  for (std::size_t i = 0; i < e.received.size(); ++i) {
    if (e.received[i]) {
      got += std::min<std::uint64_t>(e.chunk_bytes, e.info.size - i * e.chunk_bytes);
    }
  }
  return AssetChunkReceipt{e.info.id, got, e.info.size};
}

AssetInfo AssetStore::commit(const std::string &id, const std::string *sha256_hex, const std::string *chunks_sha256) {
  sweep();
  Entry &e = uploading(id);
  for (std::size_t i = 0; i < e.received.size(); ++i) {
    if (!e.received[i]) {
      fail(StatusCode::InvalidArgument, "chunk at offset " + std::to_string(i * e.chunk_bytes) + " is missing");
    }
  }
  if (chunks_sha256) {
    Sha256 manifest;
    for (const Sha256Digest &d : e.digests) {
      manifest.update(d.data(), d.size());
    }
    if (to_hex(manifest.finish()) != *chunks_sha256) {
      fail(StatusCode::Interrupted, "chunk manifest does not match the received chunks; upload the asset again");
    }
  }
  advance_hash(e);
  Sha256 total = e.running;
  std::string sha = to_hex(total.finish());
  if (sha256_hex && *sha256_hex != sha) {
    fail(StatusCode::Interrupted, "asset sha256 does not match; upload it again");
  }
  publish(e);
  e.info.sha256 = sha;
  e.received.clear();
  e.digests.clear();
  return e.info;
}

Blob AssetStore::read(const std::string &id, std::int64_t offset, std::int64_t length, AssetSlice &slice) {
  sweep();
  Entry &e = entry(id);
  if (!e.ready) {
    fail(StatusCode::InvalidArgument, "asset " + e.info.id + " is not committed yet");
  }
  if (offset < 0 || static_cast<std::uint64_t>(offset) > e.info.size || length < 0 ||
      length > static_cast<std::int64_t>(kMaxChunkBytes)) {
    fail(StatusCode::InvalidArgument, "offset must lie inside the asset and length must be at most 16 MiB");
  }
  std::size_t n = static_cast<std::size_t>(
      std::min<std::uint64_t>(static_cast<std::uint64_t>(length), e.info.size - static_cast<std::uint64_t>(offset)));
  Blob blob = make_blob(n);
  UniqueFd fd(::open(path_of(e).c_str(), O_RDONLY | O_CLOEXEC));
  if (!fd) {
    fail(StatusCode::InternalError, "cannot open asset file: " + errno_text());
  }
  if (!read_at(fd.get(), blob.bytes(), n, static_cast<std::uint64_t>(offset))) {
    fail(StatusCode::InternalError, "cannot read asset file: " + errno_text());
  }
  slice = AssetSlice{e.info.id, static_cast<std::uint64_t>(offset), n, e.info.size};
  return blob;
}

void AssetStore::release(const std::string &id) {
  auto it = entries_.find(id);
  if (it == entries_.end()) {
    fail(StatusCode::NotFound, "asset " + id + " does not exist or its lease expired");
  }
  drop(it);
}

AssetInfo AssetStore::put(const std::string &name, const std::string &mime, const std::uint8_t *data,
                          std::size_t size) {
  sweep();
  reserve(size);
  Entry e;
  e.info.id = "A" + std::to_string(++next_id_);
  e.info.name = name;
  e.info.mime = mime;
  e.info.size = size;
  e.info.sha256 = to_hex(sha256(data, size));
  e.expires = now() + kAssetLeaseMs;
  TempFile file(path_of(e));
  {
    UniqueFd fd(::open(file.path().c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    if (!fd) {
      fail(StatusCode::InternalError, "cannot create asset file: " + errno_text());
    }
    if (!write_at(fd.get(), data, size, 0)) {
      fail(StatusCode::InternalError, "cannot write asset file: " + errno_text());
    }
    if (!sync_file(fd.get())) {
      fail(StatusCode::InternalError, "cannot flush asset file: " + errno_text());
    }
  }
  e.ready = true;
  std::string published = path_of(e);
  AssetInfo info = e.info;
  if (::rename(file.path().c_str(), published.c_str()) != 0) {
    fail(StatusCode::InternalError, "cannot publish asset file: " + errno_text());
  }
  file.moved_to(std::move(published));
  if (!sync_parent(file.path())) {
    fail(StatusCode::InternalError, "cannot flush the asset directory: " + errno_text());
  }
  insert(std::move(e), file);
  return info;
}

std::string AssetStore::open_output(const std::string &name, const std::string &mime) {
  sweep();
  reserve(0);
  Entry e;
  e.info.id = "A" + std::to_string(++next_id_);
  e.info.name = name;
  e.info.mime = mime;
  e.output = true;
  e.expires = now() + kAssetLeaseMs;
  TempFile file(path_of(e));
  e.fd.reset(::open(file.path().c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
  if (!e.fd) {
    fail(StatusCode::InternalError, "cannot create asset file: " + errno_text());
  }
  std::string id = e.info.id;
  insert(std::move(e), file);
  return id;
}

void AssetStore::append(const std::string &id, const std::uint8_t *data, std::size_t size) {
  Entry &e = entry(id);
  if (!e.output || e.ready) {
    fail(StatusCode::InternalError, "asset " + id + " is not an open output");
  }
  if (e.info.size + size > kMaxAssetBytes) {
    fail(StatusCode::OutOfBudget, "output asset exceeds max_asset");
  }
  if (!write_at(e.fd.get(), data, size, e.info.size)) {
    fail(StatusCode::InternalError, "cannot write asset file: " + errno_text());
  }
  e.running.update(data, size);
  e.info.size += size;
}

void AssetStore::write_output_at(const std::string &id, std::uint64_t offset, const std::uint8_t *data,
                                 std::size_t size) {
  Entry &e = entry(id);
  if (!e.output || e.ready) {
    fail(StatusCode::InternalError, "asset " + id + " is not an open output");
  }
  if (offset > kMaxAssetBytes || size > kMaxAssetBytes - offset) {
    fail(StatusCode::OutOfBudget, "output asset exceeds max_asset");
  }
  if (size == 0) {
    return;
  }
  if (!write_at(e.fd.get(), data, size, offset)) {
    fail(StatusCode::InternalError, "cannot write asset file: " + errno_text());
  }
  if (!e.positional && offset == e.info.size) {
    e.running.update(data, size);
  } else {
    e.positional = true;
  }
  e.info.size = std::max(e.info.size, offset + size);
}

AssetInfo AssetStore::close_output(const std::string &id) {
  Entry &e = entry(id);
  if (!e.output || e.ready) {
    fail(StatusCode::InternalError, "asset " + id + " is not an open output");
  }
  if (e.positional) {
    e.running = Sha256();
    std::vector<std::uint8_t> buf(std::min<std::uint64_t>(e.info.size, std::uint64_t{1} << 20));
    for (std::uint64_t at = 0; at < e.info.size;) {
      const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(buf.size(), e.info.size - at));
      if (!read_at(e.fd.get(), buf.data(), n, at)) {
        fail(StatusCode::InternalError, "cannot read back asset file: " + errno_text());
      }
      e.running.update(buf.data(), n);
      at += n;
    }
  }
  publish(e);
  e.info.sha256 = to_hex(e.running.finish());
  return e.info;
}

MappedFile AssetStore::map(const std::string &id) {
  sweep();
  Entry &e = entry(id);
  if (!e.ready) {
    fail(StatusCode::InvalidArgument, "asset " + id + " is not committed yet");
  }
  return MappedFile(path_of(e));
}

const AssetInfo &AssetStore::info(const std::string &id) { return entry(id).info; }

std::string AssetStore::find_content(const std::string &sha256, std::uint64_t size) {
  for (auto &kv : entries_) {
    Entry &e = kv.second;
    if (e.ready && !e.output && e.info.size == size && e.info.sha256 == sha256) {
      e.expires = now() + kAssetLeaseMs;
      return kv.first;
    }
  }
  fail(StatusCode::NotFound, "no uploaded asset holds content " + sha256 + " of " + std::to_string(size) +
                                 " bytes; upload it again");
}

OutputAsset::OutputAsset(AssetStore &store, const std::string &name, const std::string &mime)
    : store_(store), id_(store.open_output(name, mime)) {}

OutputAsset::~OutputAsset() {
  if (open_) {
    try {
      store_.release(id_);
    } catch (...) {
    }
  }
}

AssetInfo OutputAsset::close() {
  AssetInfo info = store_.close_output(id_);
  open_ = false;
  return info;
}

}
