#pragma once

#include "editor/args.hpp"
#include "editor/blob.hpp"
#include "editor/sha256.hpp"
#include "editor/temp_file.hpp"
#include "editor/unique_fd.hpp"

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

class MappedFile {
public:
  MappedFile() = default;
  explicit MappedFile(const std::string &path);
  ~MappedFile();
  MappedFile(MappedFile &&other) noexcept;
  MappedFile &operator=(MappedFile &&other) noexcept;
  MappedFile(const MappedFile &) = delete;
  MappedFile &operator=(const MappedFile &) = delete;

  const std::uint8_t *data() const { return static_cast<const std::uint8_t *>(addr_); }
  std::size_t size() const { return size_; }

private:
  void reset();

  void *addr_ = nullptr;
  std::size_t size_ = 0;
};

struct AssetInfo {
  std::string id;
  std::string name;
  std::string mime;
  std::string sha256;
  std::uint64_t size = 0;
};

Json asset_json(const AssetInfo &info);

class AssetStore {
public:
  using Clock = std::function<std::int64_t()>;

  explicit AssetStore(const std::string &data_dir, Clock clock = {});
  ~AssetStore();
  AssetStore(const AssetStore &) = delete;
  AssetStore &operator=(const AssetStore &) = delete;

  Json begin(const Json &payload);
  Json chunk(const Json &payload, const std::uint8_t *data, std::size_t size);
  Json commit(const Json &payload);
  Blob read(const Json &payload, Json &result);
  void release(const std::string &id);
  AssetInfo put(const std::string &name, const std::string &mime, const std::uint8_t *data, std::size_t size);
  std::string open_output(const std::string &name, const std::string &mime);
  void append(const std::string &id, const std::uint8_t *data, std::size_t size);
  AssetInfo close_output(const std::string &id);
  MappedFile map(const std::string &id);
  const AssetInfo &info(const std::string &id);
  void sweep();

  const std::string &directory() const { return dir_; }
  std::size_t live() const { return entries_.size(); }
  std::uint64_t live_bytes() const;

private:
  struct Entry {
    AssetInfo info;
    bool ready = false;
    bool output = false;
    UniqueFd fd;
    std::size_t chunk_bytes = 0;
    std::vector<bool> received;
    std::vector<Sha256Digest> digests;
    std::uint64_t hashed = 0;
    Sha256 running;
    std::int64_t expires = 0;
  };

  Entry &entry(const std::string &id);
  Entry &uploading(const Json &payload);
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
  AssetInfo close();

private:
  AssetStore &store_;
  std::string id_;
  bool open_ = true;
};

}
