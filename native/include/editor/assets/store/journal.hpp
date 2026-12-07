#pragma once

#include "editor/base/durable.hpp"
#include "editor/base/status.hpp"
#include "editor/base/unique_fd.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <sys/types.h>
#include <set>
#include <string>
#include <vector>

namespace editor {

constexpr char kPackMagic[4] = {'D', 'P', 'K', '1'};
constexpr std::size_t kPackHeader = 4 + 1 + 32 + 4;

enum class PackKind : std::uint8_t { RasterTile = 0, MaskTile = 1, Blob = 2 };

struct PackBlob {
  PackKind kind = PackKind::RasterTile;
  std::array<std::uint8_t, 32> digest{};
  const std::uint8_t *data = nullptr;
  std::size_t size = 0;
};

struct PackHeader {
  PackKind kind = PackKind::RasterTile;
  std::array<std::uint8_t, 32> digest{};
  std::uint32_t size = 0;
};

void encode_pack_header(std::uint8_t *header, const PackBlob &blob);
bool has_pack_magic(const std::uint8_t *header);
PackHeader decode_pack_header(const std::uint8_t *header);

class JournalFailure : public Error {
public:
  JournalFailure(const std::string &message, bool settled)
      : Error(StatusCode::InternalError, message), settled_(settled) {}
  bool settled() const { return settled_; }

private:
  bool settled_;
};

// A document whose last journal write could not be rolled back takes no more writes until it is reopened. The
// request refused this way was not applied, but it is not a final answer for its key: it may succeed later.
class JournalReadOnly : public Error {
public:
  explicit JournalReadOnly(const std::string &message) : Error(StatusCode::PermissionDenied, message) {}
};

class JournalCorrupt : public Error {
public:
  JournalCorrupt(const std::string &message, std::string file, std::uint64_t offset, std::uint64_t revision)
      : Error(StatusCode::Interrupted, message), file(std::move(file)), offset(offset), revision(revision) {}

  std::string file;
  std::uint64_t offset;
  std::uint64_t revision;
};

bool valid_segment_name(const std::string &name);
bool temporary_name(const std::string &name);

struct KeptFile {
  std::string name;
  std::uint64_t bytes = 0;
  std::string reason;
};

struct NewFile {
  std::string name;
  std::string first_line;
  std::string line;
  const std::vector<PackBlob> *blobs = nullptr;
};

struct CheckpointPlan {
  std::string document_id;
  NewFile log;
  NewFile pack;
  std::vector<PackBlob> blobs;
  std::string manifest;
  std::string manifest_line;
  std::vector<std::string> superseded;
  std::vector<std::string> old_manifests;
};

class Journal {
public:
  explicit Journal(std::string data_dir);
  ~Journal();
  Journal(const Journal &) = delete;
  Journal &operator=(const Journal &) = delete;

  const std::string &directory() const { return dir_; }
  std::string path(const std::string &name) const { return dir_ + "/" + name; }
  std::string requests_path() const { return dir_ + "/requests.log"; }
  bool present() const;
  bool exists(const std::string &name) const;
  std::uint64_t file_bytes(const std::string &name) const;
  std::vector<std::string> names() const;

  void ensure_directory();
  void create(const std::string &owner, const std::string &name, const std::string &first_line);
  void append(const std::string &owner, const std::string &log, const std::string &line);
  void store(const std::string &owner, const std::string &pack, const std::vector<PackBlob> &blobs);
  void write_new(const NewFile &file) const;
  // `level` is the commit level for layouts on the commit path (create, recover, rotation), whose bytes the idle
  // device flush covers; a background checkpoint publishes at Durability::Device.
  void publish(const std::string &name, const std::string &line, Durability level) const;
  void install(const CheckpointPlan &plan, std::atomic<bool> &published) const;
  bool seal(const std::string &name);
  std::vector<std::string> unlink_names(const std::vector<std::string> &names) const;
  bool sync_dir() const;
  void close(const std::string &name);
  void close_all();

  void append_request(const std::string &line, bool sync, const char *point);
  bool seal_requests(std::uint64_t end);
  void rewrite_requests(const std::vector<std::string> &lines);

  bool broken(const std::string &owner) const { return broken_.count(owner) != 0; }
  void forget_broken(const std::string &owner) { broken_.erase(owner); }
  void mark_broken(const std::string &owner) { broken_.insert(owner); }
  std::vector<std::string> broken_ids() const { return std::vector<std::string>(broken_.begin(), broken_.end()); }
  void refuse_broken(const std::string &owner) const;
  void set_commit_sync(Durability level) { commit_sync_ = level; }
  Durability commit_sync() const { return commit_sync_; }

private:
  int open_requests();
  int writable(const std::string &name) const;
  void close_file(const std::string &path);
  bool roll_back(const std::string &owner, int fd, off_t start);

  std::string dir_;
  std::map<std::string, UniqueFd> fds_;
  std::set<std::string> broken_;
  Durability commit_sync_ = Durability::Os;
  bool dir_ready_ = false;
  off_t requests_end_ = -1;
};

}
