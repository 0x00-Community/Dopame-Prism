#include "editor/document/kernel/persistence.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#include "kernel_internal.hpp"

namespace editor {

using namespace kernel_internal;

namespace {

void add_canvas(Json &record, const DocState &from, const DocState &to) {
  if (canvas_changed(from, to)) {
    record["canvas"] = Json{{"width", to.width}, {"height", to.height}};
  }
}

}

Json Persistence::hash_tiles(const std::vector<TileChange> &changes) {
  std::vector<const Tile *> unique;
  std::unordered_map<const Tile *, std::size_t> slot;
  for (const TileChange &c : changes) {
    if (c.tile && slot.emplace(c.tile, unique.size()).second) {
      unique.push_back(c.tile);
    }
  }
  std::vector<std::string> digests(unique.size());
  pool_.parallel_for(unique.size(), [&](std::size_t i) {
    const Tile *tile = unique[i];
    if (!tile->digest_valid) {
      tile->digest = sha256(tile->px, kTileBytes);
      tile->digest_valid = true;
    }
    digests[i] = to_hex(tile->digest);
  });
  Json out = Json::array();
  for (const TileChange &c : changes) {
    Json entry{{"layer_id", c.layer_id}, {"tx", c.tx}, {"ty", c.ty}};
    entry["sha256"] = c.tile ? Json(digests[slot[c.tile]]) : Json(nullptr);
    out.push_back(std::move(entry));
  }
  return out;
}

Json Persistence::selection_record(const DocState &from, const DocState &to) {
  if (!to.selection) {
    return nullptr;
  }
  std::vector<MaskTileChange> changes = changed_mask_tiles(from, to);
  std::vector<const MaskTile *> unique;
  for (const MaskTileChange &c : changes) {
    if (c.tile && !c.tile->digest_valid) {
      unique.push_back(c.tile);
    }
  }
  std::sort(unique.begin(), unique.end());
  unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
  pool_.parallel_for(unique.size(), [&](std::size_t i) {
    const MaskTile *tile = unique[i];
    tile->digest = sha256(tile->px, kMaskTilePixels);
    tile->digest_valid = true;
  });
  Json tiles = Json::array();
  for (const MaskTileChange &c : changes) {
    Json entry{{"tx", c.tx}, {"ty", c.ty}};
    entry["sha256"] = c.tile ? Json(to_hex(c.tile->digest)) : Json(nullptr);
    tiles.push_back(std::move(entry));
  }
  return Json{{"generation", to.selection_generation},
              {"bounds", rect_json(to.selection->bounds())},
              {"tiles", std::move(tiles)}};
}

Json Persistence::mask_records(const DocState &from, const DocState &to) {
  const std::vector<MaskPlaneChange> pending = changed_mask_planes(from, to);
  std::vector<const MaskTile *> unique;
  for (const MaskPlaneChange &p : pending) {
    for (const MaskTileChange &c : p.tiles) {
      if (c.tile && !c.tile->digest_valid) {
        unique.push_back(c.tile);
      }
    }
  }
  std::sort(unique.begin(), unique.end());
  unique.erase(std::unique(unique.begin(), unique.end()), unique.end());
  pool_.parallel_for(unique.size(), [&](std::size_t i) {
    const MaskTile *tile = unique[i];
    tile->digest = sha256(tile->px, kMaskTilePixels);
    tile->digest_valid = true;
  });
  Json out = Json::array();
  for (const MaskPlaneChange &p : pending) {
    if (!p.mask) {
      out.push_back(Json{{"layer_id", p.key}, {"mask", nullptr}});
      continue;
    }
    Json tiles = Json::array();
    for (const MaskTileChange &c : p.tiles) {
      Json entry{{"tx", c.tx}, {"ty", c.ty}};
      entry["sha256"] = c.tile ? Json(to_hex(c.tile->digest)) : Json(nullptr);
      tiles.push_back(std::move(entry));
    }
    out.push_back(Json{{"layer_id", p.key},
                       {"enabled", p.mask->enabled},
                       {"default", p.mask->value},
                       {"generation", p.mask->generation},
                       {"tiles", std::move(tiles)}});
  }
  return out;
}

void Persistence::persist(Document &doc, const DocState &from, const DocState &to, const Affected &affected) {
  std::vector<std::string> fresh;
  std::vector<PackBlob> blobs = collect_blobs(from, to, affected, &doc.packed, fresh);
  journal_.store(doc.id, blobs);
  for (std::string &hex : fresh) {
    doc.packed.insert(std::move(hex));
  }
}

std::vector<PackBlob> Persistence::collect_blobs(const DocState &from, const DocState &to, const Affected &affected,
                                            const std::unordered_set<std::string> *skip,
                                            std::vector<std::string> &fresh) {
  std::vector<PackBlob> blobs;
  std::unordered_set<std::string> seen;
  auto add = [&](PackKind kind, const std::array<std::uint8_t, 32> &digest, const std::uint8_t *data,
                 std::size_t size) {
    std::string hex = to_hex(digest);
    if ((skip && skip->count(hex) != 0) || !seen.insert(hex).second) {
      return;
    }
    fresh.push_back(std::move(hex));
    blobs.push_back(PackBlob{kind, digest, data, size});
  };
  for (const TileChange &c : changed_tiles(from, to, affected)) {
    if (c.tile && c.tile->digest_valid) {
      add(PackKind::RasterTile, c.tile->digest, c.tile->px, kTileBytes);
    }
  }
  if (affected.selection && to.selection) {
    for (const MaskTileChange &c : changed_mask_tiles(from, to)) {
      if (c.tile && c.tile->digest_valid) {
        add(PackKind::MaskTile, c.tile->digest, c.tile->px, kMaskTilePixels);
      }
    }
  }
  for (const MaskPlaneChange &p : changed_mask_planes(from, to)) {
    for (const MaskTileChange &c : p.tiles) {
      if (c.tile && c.tile->digest_valid) {
        add(PackKind::MaskTile, c.tile->digest, c.tile->px, kMaskTilePixels);
      }
    }
  }
  auto add_kept = [&](const std::vector<KeptBlock> &kept) {
    for (const KeptBlock &b : kept) {
      add(PackKind::Blob, b.digest, b.data->data(), b.data->size());
    }
  };
  for (const Layer &l : to.layers) {
    if (l.psd_kept) {
      add_kept(l.psd_kept->blocks);
    }
    if (l.smart && l.smart->file && l.smart->file->data) {
      add(PackKind::Blob, l.smart->file->digest, l.smart->file->data->data(), l.smart->file->data->size());
    }
  }
  if (to.psd_kept) {
    add_kept(to.psd_kept->resources);
    add_kept(to.psd_kept->globals);
  }
  return blobs;
}

void Persistence::checkpoint(Document &doc) {
  Affected all;
  for (const Layer &l : doc.state.layers) {
    all.created.push_back(l.id);
  }
  all.selection = doc.state.selection != nullptr;
  Json record{{"kind", "checkpoint"},
              {"schema_version", "1.0"},
              {"document_id", doc.id},
              {"journal_id", journal_id(doc.revision)},
              {"revision", doc.revision},
              {"time_ms", now_ms()},
              {"tile_size", kTileSize},
              {"snapshot", snapshot_json(doc)},
              {"tiles", hash_tiles(changed_tiles(DocState{}, doc.state, all))}};
  Json masks = mask_records(DocState{}, doc.state);
  if (!masks.empty()) {
    record["masks"] = std::move(masks);
  }
  record["profile"] = profile_record(doc.state);
  if (all.selection) {
    record["selection"] = selection_record(DocState{}, doc.state);
  }
  std::vector<std::string> live;
  std::vector<PackBlob> blobs = collect_blobs(DocState{}, doc.state, all, nullptr, live);
  std::uint64_t bytes = 0;
  std::string digests;
  for (const PackBlob &b : blobs) {
    bytes += b.size;
    digests.append(reinterpret_cast<const char *>(b.digest.data()), b.digest.size());
  }
  record["manifest"] =
      Json{{"tiles", blobs.size()},
           {"bytes", bytes},
           {"sha256", to_hex(sha256(reinterpret_cast<const std::uint8_t *>(digests.data()), digests.size()))}};
  journal_.compact(doc.id, dump_line(record), blobs);
  doc.packed = std::unordered_set<std::string>(live.begin(), live.end());
  doc.compact_checked = bytes;
}

void Persistence::maybe_checkpoint(Document &doc) {
  struct stat st{};
  if (::stat(journal_.pack_path(doc.id).c_str(), &st) != 0) {
    return;
  }
  const std::uint64_t pack = static_cast<std::uint64_t>(st.st_size);
  if (pack < compact_min_ || pack < doc.compact_checked + compact_min_) {
    return;
  }
  doc.compact_checked = pack;
  std::unordered_set<const void *> tiles;
  std::uint64_t live = 0;
  for (const Layer &l : doc.state.layers) {
    for (const Raster *r : {&l.raster, &l.low}) {
      for (int ty = 0; ty < r->tiles_y(); ++ty) {
        for (int tx = 0; tx < r->tiles_x(); ++tx) {
          const Tile *t = r->tile(tx, ty);
          if (t && tiles.insert(t).second) {
            live += kTileBytes;
          }
        }
      }
    }
  }
  if (static_cast<double>(pack) > compact_ratio_ * static_cast<double>(std::max<std::uint64_t>(live, 1))) {
    checkpoint(doc);
  }
}

void Persistence::checkpoint_quietly(Document &doc) {
  if (journal_.broken(doc.id)) {
    return;
  }
  try {
    maybe_checkpoint(doc);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] checkpoint of %s failed: %s\n", doc.id.c_str(), e.what());
  }
}


void Persistence::journal_document(Document &doc, const std::string &kind) {
  Affected all;
  for (const Layer &l : doc.state.layers) {
    all.created.push_back(l.id);
  }
  Json record{{"kind", kind},
              {"document_id", doc.id},
              {"journal_id", journal_id(doc.revision)},
              {"revision", doc.revision},
              {"time_ms", now_ms()},
              {"tile_size", kTileSize},
              {"snapshot", snapshot_json(doc)},
              {"tiles", hash_tiles(changed_tiles(DocState{}, doc.state, all))}};
  Json masks = mask_records(DocState{}, doc.state);
  if (!masks.empty()) {
    record["masks"] = std::move(masks);
  }
  record["profile"] = profile_record(doc.state);
  persist(doc, DocState{}, doc.state, all);
  journal_.append(doc.id, dump_line(record));
}

Json Persistence::step_record(const Document &doc, const char *kind, std::uint64_t revision,
                         const std::string &transaction_id, const DocState &target, const Affected &affected,
                         const Json *transaction) {
  Json record{{"kind", kind},
              {"document_id", doc.id},
              {"journal_id", journal_id(revision)},
              {"revision", revision},
              {"transaction_id", transaction_id},
              {"time_ms", now_ms()},
              {"tiles", hash_tiles(changed_tiles(doc.state, target, affected))}};
  if (transaction) {
    record["transaction"] = *transaction;
  }
  add_canvas(record, doc.state, target);
  if (profile_changed(doc.state, target)) {
    record["profile"] = profile_record(target);
  }
  if (affected.selection) {
    record["selection"] = selection_record(doc.state, target);
  }
  Json masks = mask_records(doc.state, target);
  if (!masks.empty()) {
    record["masks"] = std::move(masks);
  }
  if (affected.channels) {
    record["channels"] = channels_json(target);
  }
  if (affected.paths) {
    record["paths"] = paths_json(target);
  }
  if (doc.state.comps != target.comps) {
    record["comps"] = target.comps;
  }
  if (doc.state.light_angle != target.light_angle || doc.state.light_altitude != target.light_altitude) {
    record["global_light"] = {{"angle", target.light_angle}, {"altitude", target.light_altitude}};
  }
  if (doc.state.annotations != target.annotations) {
    record["annotations"] = target.annotations;
  }
  if (doc.state.depth != target.depth) {
    record["bit_depth"] = target.depth;
  }
  if (doc.state.gray != target.gray || doc.state.palette != target.palette || doc.state.duotone != target.duotone ||
      doc.state.bitmap != target.bitmap) {
    record["color_mode"] = color_mode_name(target);
    record["palette"] = palette_json(target);
    record["duotone"] = duotone_inks_json(target.duotone);
  }
  if (doc.state.guides != target.guides) {
    record["guides"] = guides_json(target.guides);
  }
  if (doc.state.info != target.info) {
    record["info"] = target.info;
  }
  record["nodes"] = nodes_json(target);
  return record;
}

void Persistence::write(const std::string &document_id, const std::vector<PackBlob> &blobs, const Json &record) {
  journal_.store(document_id, blobs);
  journal_.append(document_id, dump_line(record));
}

void Persistence::append(const std::string &document_id, const Json &record) {
  journal_.append(document_id, dump_line(record));
}

void Persistence::remove(const std::string &document_id) { journal_.remove(document_id); }
}
