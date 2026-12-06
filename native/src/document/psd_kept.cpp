#include "editor/document/psd_kept.hpp"

namespace editor {

namespace {

const char *guard_name(KeptGuard g) {
  return g == KeptGuard::Pixels ? "pixels" : g == KeptGuard::Style ? "style" : "free";
}

KeptGuard parse_guard(const std::string &s) {
  return s == "free" ? KeptGuard::Free : s == "style" ? KeptGuard::Style : KeptGuard::Pixels;
}

Json blocks_json(const std::vector<KeptBlock> &blocks) {
  Json out = Json::array();
  for (const KeptBlock &b : blocks) {
    Json e{{"guard", guard_name(b.guard)}, {"sha256", to_hex(b.digest)}, {"size", b.data ? b.data->size() : 0}};
    if (b.key.empty()) {
      e["id"] = b.id;
      e["name"] = b.name;
    } else {
      e["key"] = b.key;
    }
    out.push_back(std::move(e));
  }
  return out;
}

std::vector<KeptBlock> parse_blocks(const Json &value, const KeptLoader &load) {
  std::vector<KeptBlock> out;
  if (!value.is_array()) {
    return out;
  }
  for (const Json &e : value) {
    if (!e.is_object() || !e.contains("sha256") || !e.at("sha256").is_string()) {
      continue;
    }
    const std::string sha = e.at("sha256").get<std::string>();
    KeptBytes data = load(sha, e.value("size", std::size_t{0}));
    if (!data) {
      continue;
    }
    KeptBlock b;
    b.key = e.value("key", std::string());
    b.id = e.value("id", std::uint16_t{0});
    b.name = e.value("name", std::string());
    b.guard = parse_guard(e.value("guard", std::string("pixels")));
    b.digest = sha256(data->data(), data->size());
    if (to_hex(b.digest) != sha) {
      continue;
    }
    b.data = std::move(data);
    out.push_back(std::move(b));
  }
  return out;
}

}

KeptBlock make_kept(std::string key, std::uint16_t id, std::string name, KeptGuard guard,
                    std::vector<std::uint8_t> bytes) {
  KeptBlock b;
  b.key = std::move(key);
  b.id = id;
  b.name = std::move(name);
  b.guard = guard;
  b.digest = sha256(bytes.data(), bytes.size());
  b.data = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
  return b;
}

Json layer_kept_json(const LayerKept &kept) {
  return Json{{"layer_id", kept.layer_id},
              {"content", kept.content},
              {"smart_version", kept.smart_version},
              {"link", kept.link},
              {"vector_mask", kept.vector_mask},
              {"style", kept.style},
              {"text", kept.text},
              {"blocks", blocks_json(kept.blocks)}};
}

Json doc_kept_json(const DocKept &kept) {
  return Json{{"width", kept.width},
              {"height", kept.height},
              {"resources", blocks_json(kept.resources)},
              {"globals", blocks_json(kept.globals)}};
}

LayerKeptPtr parse_layer_kept(const Json &value, const KeptLoader &load) {
  if (!value.is_object()) {
    return nullptr;
  }
  auto kept = std::make_shared<LayerKept>();
  kept->layer_id = value.value("layer_id", std::string());
  kept->content = value.value("content", value.value("generation", std::uint64_t{0}));
  kept->smart_version = value.value("smart_version", std::uint64_t{0});
  kept->link = value.value("link", Json());
  kept->vector_mask = value.value("vector_mask", Json());
  kept->style = value.value("style", Json());
  kept->text = value.value("text", Json());
  kept->blocks = parse_blocks(value.value("blocks", Json::array()), load);
  if (kept->blocks.empty()) {
    return nullptr;
  }
  return kept;
}

DocKeptPtr parse_doc_kept(const Json &value, const KeptLoader &load) {
  if (!value.is_object()) {
    return nullptr;
  }
  auto kept = std::make_shared<DocKept>();
  kept->width = value.value("width", 0);
  kept->height = value.value("height", 0);
  kept->resources = parse_blocks(value.value("resources", Json::array()), load);
  kept->globals = parse_blocks(value.value("globals", Json::array()), load);
  if (kept->resources.empty() && kept->globals.empty()) {
    return nullptr;
  }
  return kept;
}

}
