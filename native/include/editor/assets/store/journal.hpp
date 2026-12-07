#pragma once

#include "editor/base/durable.hpp"
#include "editor/base/status.hpp"
#include "editor/base/unique_fd.hpp"

#include <array>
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

class JournalCorrupt : public Error {
public:
  JournalCorrupt(const std::string &message, std::string file, std::uint64_t offset, std::uint64_t revision)
      : Error(StatusCode::Interrupted, message), file(std::move(file)), offset(offset), revision(revision) {}

  std::string file;
  std::uint64_t offset;
  std::uint64_t revision;
};

struct CheckpointPlan {
  std::string document_id;
  std::string line;
  std::vector<PackBlob> blobs;
  bool write_pack = true;
  std::string pack;
  std::vector<std::string> drop_logs;
  std::vector<std::string> retire;
};

bool valid_segment_name(const std::string &name);
bool temporary_name(const std::string &name);

struct KeptFile {
  std::string name;
  std::uint64_t bytes = 0;
};

class Journal {
public:
  explicit Journal(std::string data_dir);
  ~Journal();
  Journal(const Journal &) = delete;
  Journal &operator=(const Journal &) = delete;

  const std::string &directory() const { return dir_; }
  std::string path_for(const std::string &document_id) const;
  std::string pack_path(const std::string &document_id) const;
  std::string segment_path(const std::string &segment) const;
  std::string segment_pack_path(const std::string &segment) const;
  std::string wal_file(const std::string &document_id, const std::string &segment) const;
  std::string requests_path() const { return dir_ + "/requests.log"; }
  void append_request(const std::string &line, bool sync, const char *point);
  bool seal_requests(std::uint64_t end);
  void rewrite_requests(const std::vector<std::string> &lines);
  bool rename_pack(const std::string &from, const std::string &to);
  std::string pack_file(const std::string &document_id, const std::string &segment) const;
  void append(const std::string &document_id, const std::string &line) { append(document_id, "", line); }
  void append(const std::string &document_id, const std::string &segment, const std::string &line);
  void store(const std::string &document_id, const std::string &segment, const std::vector<PackBlob> &blobs);
  void close(const std::string &document_id) { close(document_id, ""); }
  void close(const std::string &document_id, const std::string &segment);
  void close_all();
  std::vector<std::string> remove(const std::string &document_id, const std::vector<std::string> &segments);
  void rename(const std::string &from, const std::string &to);
  void truncate(const std::string &document_id, const std::string &segment, std::uint64_t wal_bytes,
                std::uint64_t pack_bytes);
  void link(const std::string &document_id, const std::string &from, const std::string &to, const std::string &line);
  void install(const CheckpointPlan &plan) const;
  std::vector<std::string> list() const;
  std::vector<std::string> segments() const;
  std::vector<std::string> names() const;
  std::vector<KeptFile> temporaries() const;
  std::uint64_t file_bytes(const std::string &name) const;
  std::vector<std::string> drop_segments(const std::vector<std::string> &segments);
  bool broken(const std::string &document_id) const { return broken_.count(document_id) != 0; }
  std::vector<std::string> broken_ids() const { return std::vector<std::string>(broken_.begin(), broken_.end()); }
  void refuse_broken(const std::string &document_id) const;
  void set_commit_sync(Durability level) { commit_sync_ = level; }
  Durability commit_sync() const { return commit_sync_; }

private:
  int open_file(const std::string &path);
  void ensure_directory();
  void close_file(const std::string &path);
  bool roll_back(const std::string &document_id, int fd, off_t start);
  bool sync_dir();
  bool unlink_file(const std::string &path, std::vector<std::string> &failed);

  std::string dir_;
  std::map<std::string, UniqueFd> fds_;
  std::set<std::string> broken_;
  Durability commit_sync_ = Durability::Os;
  bool dir_ready_ = false;
  off_t requests_end_ = -1;
};

}
