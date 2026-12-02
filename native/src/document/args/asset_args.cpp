#include "editor/document/args/asset_args.hpp"

#include <string>

namespace editor {

namespace {

const std::string *optional_string(const Json &payload, const char *key, std::string &storage) {
  if (!has_field(payload, key)) {
    return nullptr;
  }
  storage = get_string(payload, key);
  return &storage;
}

}

Json asset_json(const AssetInfo &info) {
  return Json{
      {"asset_id", info.id}, {"name", info.name}, {"mime", info.mime}, {"size", info.size}, {"sha256", info.sha256}};
}

Json asset_begin(AssetStore &store, const Json &payload) {
  const std::int64_t size = get_int(payload, "size");
  const std::int64_t chunk = get_int_or(payload, "chunk_bytes", static_cast<std::int64_t>(kDefaultChunkBytes));
  const std::string name = get_string_or(payload, "name", "");
  const std::string mime = get_string_or(payload, "mime", "application/octet-stream");
  const AssetUpload u = store.begin(size, chunk, name, mime);
  return Json{{"asset_id", u.id}, {"chunk_bytes", u.chunk_bytes}, {"chunks", u.chunks}, {"lease_ms", kAssetLeaseMs}};
}

Json asset_chunk(AssetStore &store, const Json &payload, const std::uint8_t *data, std::size_t size) {
  const std::string id = get_string(payload, "asset_id");
  const std::int64_t offset = get_int(payload, "offset");
  std::string sha;
  const AssetChunkReceipt r = store.chunk(id, offset, optional_string(payload, "sha256", sha), data, size);
  return Json{{"asset_id", r.id}, {"received", r.received}, {"size", r.size}};
}

Json asset_commit(AssetStore &store, const Json &payload) {
  const std::string id = get_string(payload, "asset_id");
  std::string sha;
  std::string manifest;
  return asset_json(
      store.commit(id, optional_string(payload, "sha256", sha), optional_string(payload, "chunks_sha256", manifest)));
}

Blob asset_read(AssetStore &store, const Json &payload, Json &result) {
  const std::string id = get_string(payload, "asset_id");
  const std::int64_t offset = get_int_or(payload, "offset", 0);
  const std::int64_t length = get_int_or(payload, "length", static_cast<std::int64_t>(kMaxChunkBytes));
  AssetSlice slice;
  Blob blob = store.read(id, offset, length, slice);
  result = Json{{"asset_id", slice.id},
                {"offset", static_cast<std::int64_t>(slice.offset)},
                {"length", slice.length},
                {"size", slice.size}};
  return blob;
}

}
