#pragma once

#include "editor/base/blob.hpp"
#include "editor/base/mapped_file.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/temp_file.hpp"
#include "editor/base/unique_fd.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace editor {

constexpr std::uint64_t kMaxAssetBytes = std::uint64_t{4} << 30;
constexpr std::uint64_t kMaxLiveAssetBytes = std::uint64_t{8} << 30;
constexpr std::size_t kMaxLiveAssets = 16;
constexpr std::size_t kMinChunkBytes = std::size_t{64} << 10;
constexpr std::size_t kMaxChunkBytes = std::size_t{16} << 20;
constexpr std::size_t kDefaultChunkBytes = std::size_t{8} << 20;
constexpr std::int64_t kAssetLeaseMs = 120000;

struct AssetInfo {
  std::string id;
  std::string name;
  std::string mime;
  std::string sha256;
  std::uint64_t size = 0;
};

struct AssetUpload {
  std::string id;
  std::size_t chunk_bytes = 0;
  std::size_t chunks = 0;
};

struct AssetChunkReceipt {
  std::string id;
  std::uint64_t received = 0;
  std::uint64_t size = 0;
};

struct AssetSlice {
  std::string id;
  std::uint64_t offset = 0;
  std::size_t length = 0;
  std::uint64_t size = 0;
};

class AssetStore {
public:
  using Clock = std::function<std::int64_t()>;

  explicit AssetStore(const std::string &data_dir, Clock clock = {});
  ~AssetStore();
  AssetStore(const AssetStore &) = delete;
  AssetStore &operator=(const AssetStore &) = delete;

  AssetUpload begin(std::int64_t size, std::int64_t chunk_bytes, const std::string &name, const std::string &mime);
  AssetChunkReceipt chunk(const std::string &id, std::int64_t offset, const std::string *sha256,
                          const std::uint8_t *data, std::size_t size);
  AssetInfo commit(const std::string &id, const std::string *sha256, const std::string *chunks_sha256);
  Blob read(const std::string &id, std::int64_t offset, std::int64_t length, AssetSlice &slice);
  void release(const std::string &id);
  AssetInfo put(const std::string &name, const std::string &mime, const std::uint8_t *data, std::size_t size);
  std::string open_output(const std::string &name, const std::string &mime);
  void append(const std::string &id, const std::uint8_t *data, std::size_t size);
  void write_output_at(const std::string &id, std::uint64_t offset, const std::uint8_t *data, std::size_t size);
  AssetInfo close_output(const std::string &id);
  MappedFile map(const std::string &id);
  const AssetInfo &info(const std::string &id);
  // The lease of an uploaded asset holding exactly this content (SHA-256 hex and size): a request can name its
  // input by content, so the same request resent after a restart names the same bytes under a new lease.
  std::string find_content(const std::string &sha256, std::uint64_t size);
  void sweep();

  const std::string &directory() const { return dir_; }
  std::size_t live() const { return entries_.size(); }
  std::uint64_t live_bytes() const;

private:
  struct Entry {
    AssetInfo info;
    bool ready = false;
    bool output = false;
    bool positional = false;
    UniqueFd fd;
    std::size_t chunk_bytes = 0;
    std::vector<bool> received;
    std::vector<Sha256Digest> digests;
    std::uint64_t hashed = 0;
    Sha256 running;
    std::int64_t expires = 0;
  };

  Entry &entry(const std::string &id);
  Entry &uploading(const std::string &id);
  std::string path_of(const Entry &e) const;
  void reserve(std::uint64_t size);
  void advance_hash(Entry &e);
  void insert(Entry &&e, TempFile &file);
  void publish(Entry &e);
  void drop(std::map<std::string, Entry>::iterator it);
  std::int64_t now() const;

  std::string dir_;
  Clock clock_;
  std::map<std::string, Entry> entries_;
  std::uint64_t next_id_ = 0;
};

class OutputAsset {
public:
  OutputAsset(AssetStore &store, const std::string &name, const std::string &mime);
  ~OutputAsset();
  OutputAsset(const OutputAsset &) = delete;
  OutputAsset &operator=(const OutputAsset &) = delete;

  void append(const std::uint8_t *data, std::size_t size) { store_.append(id_, data, size); }
  void write_at(std::uint64_t offset, const std::uint8_t *data, std::size_t size) {
    store_.write_output_at(id_, offset, data, size);
  }
  AssetInfo close();

private:
  AssetStore &store_;
  std::string id_;
  bool open_ = true;
};

}
