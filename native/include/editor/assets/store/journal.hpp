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

class Journal {
public:
  explicit Journal(std::string data_dir);
  ~Journal();
  Journal(const Journal &) = delete;
  Journal &operator=(const Journal &) = delete;

  const std::string &directory() const { return dir_; }
  std::string path_for(const std::string &document_id) const;
  std::string pack_path(const std::string &document_id) const;
  void append(const std::string &document_id, const std::string &line);
  void store(const std::string &document_id, const std::vector<PackBlob> &blobs);
  void close(const std::string &document_id);
  void close_all();
  void remove(const std::string &document_id);
  void rename(const std::string &from, const std::string &to);
  void truncate(const std::string &document_id, std::uint64_t wal_bytes, std::uint64_t pack_bytes);
  void compact(const std::string &document_id, const std::string &line, const std::vector<PackBlob> &blobs);
  std::vector<std::string> list() const;
  std::size_t sweep();
  bool broken(const std::string &document_id) const { return broken_.count(document_id) != 0; }
  void refuse_broken(const std::string &document_id) const;
  void set_commit_sync(Durability level) { commit_sync_ = level; }
  Durability commit_sync() const { return commit_sync_; }

private:
  int open_file(const std::string &path);
  void close_file(const std::string &path);
  bool roll_back(const std::string &document_id, int fd, off_t start);
  bool sync_dir();

  std::string dir_;
  std::map<std::string, UniqueFd> fds_;
  std::set<std::string> broken_;
  Durability commit_sync_ = Durability::Os;
};

}
