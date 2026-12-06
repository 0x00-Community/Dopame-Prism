#pragma once

#include "editor/base/json_types.hpp"
#include "editor/base/sha256.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace editor {

enum class KeptGuard : std::uint8_t { Free, Pixels, Style };

using KeptBytes = std::shared_ptr<const std::vector<std::uint8_t>>;

struct KeptBlock {
  std::string key;
  std::uint16_t id = 0;
  std::string name;
  KeptGuard guard = KeptGuard::Free;
  KeptBytes data;
  Sha256Digest digest{};
};

struct LayerKept {
  std::string layer_id;
  std::uint64_t content = 0;
  std::uint64_t smart_version = 0;
  Json link;
  Json vector_mask;
  Json style;
  Json text;
  std::vector<KeptBlock> blocks;
};

struct DocKept {
  int width = 0;
  int height = 0;
  std::vector<KeptBlock> resources;
  std::vector<KeptBlock> globals;
};

using LayerKeptPtr = std::shared_ptr<const LayerKept>;
using DocKeptPtr = std::shared_ptr<const DocKept>;
using KeptLoader = std::function<KeptBytes(const std::string &sha256, std::size_t size)>;

KeptBlock make_kept(std::string key, std::uint16_t id, std::string name, KeptGuard guard,
                    std::vector<std::uint8_t> bytes);
Json layer_kept_json(const LayerKept &kept);
Json doc_kept_json(const DocKept &kept);
LayerKeptPtr parse_layer_kept(const Json &value, const KeptLoader &load);
DocKeptPtr parse_doc_kept(const Json &value, const KeptLoader &load);

}
