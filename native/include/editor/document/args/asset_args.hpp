#pragma once

#include "editor/assets/store/asset_store.hpp"
#include "editor/base/blob.hpp"
#include "editor/document/args/args.hpp"

#include <cstddef>
#include <cstdint>

namespace editor {

Json asset_json(const AssetInfo &info);
Json asset_begin(AssetStore &store, const Json &payload);
Json asset_chunk(AssetStore &store, const Json &payload, const std::uint8_t *data, std::size_t size);
Json asset_commit(AssetStore &store, const Json &payload);
Blob asset_read(AssetStore &store, const Json &payload, Json &result);

}
