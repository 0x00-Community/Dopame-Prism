#include "editor/kernel.hpp"

#include "editor/args.hpp"
#include "editor/image_codec.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"
#include "editor/png_codec.hpp"
#include "editor/psd_codec.hpp"
#include "editor/psd_document.hpp"
#include "editor/raster_ops.hpp"
#include "editor/sha256.hpp"

#include "editor/thread_pool.hpp"
#include <cstdio>
#include <sys/stat.h>
#include <unordered_set>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <type_traits>
#include <unordered_map>

namespace editor {

namespace {

std::int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string dump_line(const Json &record) { return record.dump(-1, ' ', false, Json::error_handler_t::replace); }

std::string journal_id(std::uint64_t revision) { return "j-" + std::to_string(revision); }

void check_output_size(const IRect &rect) {
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4;
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
}

constexpr int kMaxReadLevel = 4;

int parse_level(const Json &payload) {
  std::int64_t level = get_int_or(payload, "level", 0);
  if (level < 0 || level > kMaxReadLevel) {
    fail(StatusCode::InvalidArgument, "level must be between 0 and 4");
  }
  return static_cast<int>(level);
}

IRect level_canvas(int width, int height, int level) {
  const int n = 1 << level;
  return {0, 0, (width + n - 1) / n, (height + n - 1) / n};
}

void read_level_rgba(const Raster &raster, const IRect &rect, int level, std::uint8_t *dst, std::size_t stride,
                     ThreadPool &pool) {
  const int n = 1 << level;
  pool.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t i) {
    const int oy = rect.y + static_cast<int>(i);
    const int y0 = oy * n;
    const int y1 = std::min(raster.height(), y0 + n);
    const int ty = y0 / kTileSize;
    std::uint8_t *row = dst + i * stride;
    for (int ox = rect.x; ox < rect.right(); ++ox) {
      const int x0 = ox * n;
      const int x1 = std::min(raster.width(), x0 + n);
      const int tx = x0 / kTileSize;
      std::uint8_t *o = row + static_cast<std::size_t>(ox - rect.x) * 4;
      const Tile *tile = raster.tile(tx, ty);
      if (!tile) {
        std::memset(o, 0, 4);
        continue;
      }
      std::uint64_t sr = 0;
      std::uint64_t sg = 0;
      std::uint64_t sb = 0;
      std::uint64_t sa = 0;
      for (int y = y0; y < y1; ++y) {
        const std::uint8_t *p = tile->px + (static_cast<std::size_t>(y - ty * kTileSize) * kTileSize +
                                            static_cast<std::size_t>(x0 - tx * kTileSize)) *
                                               4;
        for (int x = x0; x < x1; ++x, p += 4) {
          const std::uint64_t a = p[3];
          sr += p[0] * a;
          sg += p[1] * a;
          sb += p[2] * a;
          sa += a;
        }
      }
      const std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
      if (sa == 0) {
        std::memset(o, 0, 4);
        continue;
      }
      o[0] = static_cast<std::uint8_t>((2 * sr + sa) / (2 * sa));
      o[1] = static_cast<std::uint8_t>((2 * sg + sa) / (2 * sa));
      o[2] = static_cast<std::uint8_t>((2 * sb + sa) / (2 * sa));
      o[3] = static_cast<std::uint8_t>((2 * sa + count) / (2 * count));
    }
  });
}

void read_level_mask(const LayerMask &mask, int width, int height, const IRect &rect, int level, std::uint8_t *dst,
                     std::size_t stride, ThreadPool &pool) {
  const int n = 1 << level;
  constexpr int kBandRows = 64;
  for (int band = rect.y; band < rect.bottom(); band += kBandRows) {
    const int rows = std::min(kBandRows, rect.bottom() - band);
    const IRect src = clip_rect64(static_cast<std::int64_t>(rect.x) * n, static_cast<std::int64_t>(band) * n,
                                  static_cast<std::int64_t>(rect.w) * n, static_cast<std::int64_t>(rows) * n,
                                  IRect{0, 0, width, height});
    std::vector<std::uint8_t> full(static_cast<std::size_t>(src.w) * static_cast<std::size_t>(src.h));
    read_layer_mask(mask, src, full.data(), static_cast<std::size_t>(src.w), pool);
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t i) {
      const int oy = band + static_cast<int>(i);
      std::uint8_t *row = dst + static_cast<std::size_t>(oy - rect.y) * stride;
      const int y0 = oy * n - src.y;
      const int y1 = std::min(src.h, y0 + n);
      for (int ox = rect.x; ox < rect.right(); ++ox) {
        const int x0 = ox * n - src.x;
        const int x1 = std::min(src.w, x0 + n);
        std::uint64_t sum = 0;
        for (int y = y0; y < y1; ++y) {
          const std::uint8_t *p = full.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(src.w);
          for (int x = x0; x < x1; ++x) {
            sum += p[x];
          }
        }
        const std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
        row[ox - rect.x] = static_cast<std::uint8_t>(count ? (2 * sum + count) / (2 * count) : mask.value);
      }
    });
  }
}

void check_canvas(std::int64_t width, std::int64_t height) {
  if (width <= 0 || height <= 0) {
    fail(StatusCode::InvalidArgument, "width and height must be >= 1");
  }
  if (width > kMaxCanvas || height > kMaxCanvas) {
    fail(StatusCode::OutOfBudget, "canvas larger than max_canvas " + std::to_string(kMaxCanvas));
  }
}

void add_canvas(Json &record, const DocState &from, const DocState &to) {
  if (canvas_changed(from, to)) {
    record["canvas"] = Json{{"width", to.width}, {"height", to.height}};
  }
}

Json read_result(const IRect &rect) {
  return Json{{"rect", rect_json(rect)},
              {"stride", static_cast<std::int64_t>(rect.w) * 4},
              {"format", "rgba8"},
              {"alpha", "straight"}};
}

}

Kernel::Kernel(ThreadPool &pool, Journal &journal, AssetStore &assets)
    : pool_(pool), journal_(journal), assets_(assets) {
  reserve_journal_ids();
}

const Document *Kernel::document(const std::string &id) const {
  auto it = docs_.find(id);
  return it == docs_.end() ? nullptr : it->second.get();
}

Document &Kernel::document_for(const Json &payload) {
  std::string id = get_string(payload, "document_id");
  auto it = docs_.find(id);
  if (it == docs_.end()) {
    fail(StatusCode::NotFound, "document " + id + " not found");
  }
  return *it->second;
}

Json Kernel::hash_tiles(const std::vector<TileChange> &changes) {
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

Json Kernel::selection_record(const DocState &from, const DocState &to) {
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

Json Kernel::mask_records(const DocState &from, const DocState &to) {
  struct Pending {
    std::string layer_id;
    const LayerMask *mask = nullptr;
    std::vector<MaskTileChange> tiles;
  };
  std::vector<Pending> pending;
  auto consider = [&](const std::string &key, const LayerMask *before, const LayerMask *after) {
    if (same_layer_mask(before, after)) {
      return;
    }
    Pending p;
    p.layer_id = key;
    p.mask = after;
    if (after) {
      const Mask &grid = *after->grid;
      const Mask *old = before ? before->grid.get() : nullptr;
      if (old && (old->width() != grid.width() || old->height() != grid.height())) {
        old = nullptr;
      }
      for (int ty = 0; ty < grid.tiles_y(); ++ty) {
        for (int tx = 0; tx < grid.tiles_x(); ++tx) {
          if (old ? old->tile_ptr(tx, ty) != grid.tile_ptr(tx, ty) : grid.tile(tx, ty) != nullptr) {
            p.tiles.push_back({tx, ty, grid.tile(tx, ty)});
          }
        }
      }
    }
    pending.push_back(std::move(p));
  };
  for (const Layer &l : to.layers) {
    int prev = find_layer(from, l.id);
    const LayerMask *before = prev >= 0 && from.layers[static_cast<std::size_t>(prev)].mask
                                  ? &*from.layers[static_cast<std::size_t>(prev)].mask
                                  : nullptr;
    consider(l.id, before, l.mask ? &*l.mask : nullptr);
  }
  for (const AlphaChannel &ch : to.channels) {
    int prev = find_channel(from, ch.id);
    consider(channel_key(ch.id), prev >= 0 ? &from.channels[static_cast<std::size_t>(prev)].mask : nullptr, &ch.mask);
  }
  std::vector<const MaskTile *> unique;
  for (const Pending &p : pending) {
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
  for (const Pending &p : pending) {
    if (!p.mask) {
      out.push_back(Json{{"layer_id", p.layer_id}, {"mask", nullptr}});
      continue;
    }
    Json tiles = Json::array();
    for (const MaskTileChange &c : p.tiles) {
      Json entry{{"tx", c.tx}, {"ty", c.ty}};
      entry["sha256"] = c.tile ? Json(to_hex(c.tile->digest)) : Json(nullptr);
      tiles.push_back(std::move(entry));
    }
    out.push_back(Json{{"layer_id", p.layer_id},
                       {"enabled", p.mask->enabled},
                       {"default", p.mask->value},
                       {"generation", p.mask->generation},
                       {"tiles", std::move(tiles)}});
  }
  return out;
}

void Kernel::persist(Document &doc, const DocState &from, const DocState &to, const Affected &affected) {
  std::vector<std::string> fresh;
  std::vector<PackBlob> blobs = collect_blobs(from, to, affected, &doc.packed, fresh);
  journal_.store(doc.id, blobs);
  for (std::string &hex : fresh) {
    doc.packed.insert(std::move(hex));
  }
}

std::vector<PackBlob> Kernel::collect_blobs(const DocState &from, const DocState &to, const Affected &affected,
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
  for (const Layer &l : to.layers) {
    if (!l.mask) {
      continue;
    }
    int prev = find_layer(from, l.id);
    const LayerMask *before = prev >= 0 && from.layers[static_cast<std::size_t>(prev)].mask
                                  ? &*from.layers[static_cast<std::size_t>(prev)].mask
                                  : nullptr;
    if (same_layer_mask(before, &*l.mask)) {
      continue;
    }
    const Mask &grid = *l.mask->grid;
    const Mask *old = before ? before->grid.get() : nullptr;
    if (old && (old->width() != grid.width() || old->height() != grid.height())) {
      old = nullptr;
    }
    for (int ty = 0; ty < grid.tiles_y(); ++ty) {
      for (int tx = 0; tx < grid.tiles_x(); ++tx) {
        const MaskTile *t = grid.tile(tx, ty);
        if (t && t->digest_valid && (!old || old->tile_ptr(tx, ty) != grid.tile_ptr(tx, ty))) {
          add(PackKind::MaskTile, t->digest, t->px, kMaskTilePixels);
        }
      }
    }
  }
  for (const AlphaChannel &ch : to.channels) {
    const int prev = find_channel(from, ch.id);
    const LayerMask *before = prev >= 0 ? &from.channels[static_cast<std::size_t>(prev)].mask : nullptr;
    if (same_layer_mask(before, &ch.mask)) {
      continue;
    }
    const Mask &grid = *ch.mask.grid;
    const Mask *old = before ? before->grid.get() : nullptr;
    if (old && (old->width() != grid.width() || old->height() != grid.height())) {
      old = nullptr;
    }
    for (int ty = 0; ty < grid.tiles_y(); ++ty) {
      for (int tx = 0; tx < grid.tiles_x(); ++tx) {
        const MaskTile *t = grid.tile(tx, ty);
        if (t && t->digest_valid && (!old || old->tile_ptr(tx, ty) != grid.tile_ptr(tx, ty))) {
          add(PackKind::MaskTile, t->digest, t->px, kMaskTilePixels);
        }
      }
    }
  }
  return blobs;
}

// SPEC-10 checkpoint: one record holding the whole current state (as a document's
// first record does) plus a manifest, and a tile pack of just the live tiles.
void Kernel::checkpoint(Document &doc) {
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

// After a step: checkpoint when the pack has grown past `compact_min_` and holds more
// than `compact_ratio_` times the live tiles. The live size is recomputed only after
// the pack grows by another `compact_min_`.
void Kernel::maybe_checkpoint(Document &doc) {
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
    for (int ty = 0; ty < l.raster.tiles_y(); ++ty) {
      for (int tx = 0; tx < l.raster.tiles_x(); ++tx) {
        const Tile *t = l.raster.tile(tx, ty);
        if (t && tiles.insert(t).second) {
          live += kTileBytes;
        }
      }
    }
  }
  if (static_cast<double>(pack) > compact_ratio_ * static_cast<double>(std::max<std::uint64_t>(live, 1))) {
    checkpoint(doc);
  }
}

// A checkpoint is an optimisation: if it fails the step has still been journaled.
void Kernel::checkpoint_quietly(Document &doc) {
  try {
    maybe_checkpoint(doc);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] checkpoint of %s failed: %s\n", doc.id.c_str(), e.what());
  }
}

Document &Kernel::install_document(std::unique_ptr<Document> doc, const std::string &kind) {
  Affected all;
  for (const Layer &l : doc->state.layers) {
    all.created.push_back(l.id);
  }
  Json record{{"kind", kind},
              {"document_id", doc->id},
              {"journal_id", journal_id(doc->revision)},
              {"revision", doc->revision},
              {"time_ms", now_ms()},
              {"tile_size", kTileSize},
              {"snapshot", snapshot_json(*doc)},
              {"tiles", hash_tiles(changed_tiles(DocState{}, doc->state, all))}};
  Json masks = mask_records(DocState{}, doc->state);
  if (!masks.empty()) {
    record["masks"] = std::move(masks);
  }
  persist(*doc, DocState{}, doc->state, all);
  journal_.append(doc->id, dump_line(record));
  Document &ref = *doc;
  docs_[doc->id] = std::move(doc);
  return ref;
}

Reply Kernel::create_document(const Json &payload) {
  std::int64_t width = get_int(payload, "width");
  std::int64_t height = get_int(payload, "height");
  check_canvas(width, height);
  Rgba8 background{{255, 255, 255, 255}};
  if (has_field(payload, "background")) {
    const Json &bg = payload["background"];
    if (bg.is_string()) {
      std::string s = bg.get<std::string>();
      if (s == "transparent") {
        background = {{0, 0, 0, 0}};
      } else if (s != "white") {
        fail(StatusCode::InvalidArgument, "background must be \"white\", \"transparent\" or [r,g,b,a]");
      }
    } else {
      background = parse_color(bg, 4, "background");
    }
  }
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(++next_document_id_);
  doc->name = get_string_or(payload, "name", "Untitled-" + std::to_string(next_document_id_));
  doc->state.width = static_cast<int>(width);
  doc->state.height = static_cast<int>(height);
  Layer layer;
  layer.id = "L" + std::to_string(++next_layer_id_);
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(doc->state.width, doc->state.height);
  fill_raw(layer.raster, background);
  doc->state.layers.push_back(std::move(layer));
  Document &ref = install_document(std::move(doc), "create");
  return {snapshot_json(ref), {}};
}

// Image > Duplicate (protocol §4): a new document with the source's current state
// (layers, masks, styles, channels, paths and selection; tiles shared copy-on-write)
// and a history of its own.
Reply Kernel::duplicate_document(const Json &payload) {
  Document &src = document_for(payload);
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(++next_document_id_);
  doc->name = get_string_or(payload, "name", src.name + " copy");
  doc->state = src.state;
  doc->generation_clock = src.generation_clock;
  Document &ref = install_document(std::move(doc), "duplicate");
  return {snapshot_json(ref), {}};
}

Reply Kernel::open_png(const Json &payload, const std::vector<std::uint8_t> &binary) {
  int w = 0;
  int h = 0;
  if (!png_dimensions(binary.data(), binary.size(), w, h)) {
    fail(StatusCode::InvalidArgument, "request binary is not a readable PNG");
  }
  check_canvas(w, h);
  auto doc = new_document(get_string_or(payload, "name", ""), w, h);
  Layer layer;
  layer.id = "L" + std::to_string(++next_layer_id_);
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(w, h);
  std::string error;
  bool ok = decode_image(
      binary.data(), binary.size(),
      [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
        write_pixels(layer.raster, 0, y, rgba, w, rows, stride, pool_);
      },
      error);
  if (!ok) {
    fail(StatusCode::InvalidArgument, error);
  }
  doc->state.layers.push_back(std::move(layer));
  Document &ref = install_document(std::move(doc), "open_png");
  return {snapshot_json(ref), {}};
}

Reply Kernel::snapshot(const Json &payload) { return {snapshot_json(document_for(payload)), {}}; }

std::unique_ptr<Document> Kernel::new_document(const std::string &name, int width, int height) {
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(++next_document_id_);
  doc->name = name.empty() ? "Untitled-" + std::to_string(next_document_id_) : name;
  doc->state.width = width;
  doc->state.height = height;
  return doc;
}

Reply Kernel::open_asset(const Json &payload) {
  const std::string asset_id = get_string(payload, "asset_id");
  MappedFile file = assets_.map(asset_id);
  if (psd_signature(file.data(), file.size())) {
    PsdDocument psd;
    std::string error;
    if (!read_psd(file.data(), file.size(), psd, error, pool_)) {
      fail(StatusCode::InvalidArgument, error);
    }
    check_canvas(psd.width, psd.height);
    auto doc = new_document(get_string_or(payload, "name", ""), psd.width, psd.height);
    Json report = import_psd(psd, doc->state, next_layer_id_, doc->generation_clock, pool_);
    Document &ref = install_document(std::move(doc), "open_asset");
    Json result = snapshot_json(ref);
    result["import_report"] = std::move(report);
    return {std::move(result), {}};
  }
  int w = 0;
  int h = 0;
  if (!image_dimensions(file.data(), file.size(), w, h)) {
    fail(StatusCode::InvalidArgument, "asset " + asset_id + " is not a readable PNG or JPEG");
  }
  check_canvas(w, h);
  auto doc = new_document(get_string_or(payload, "name", ""), w, h);
  Layer layer;
  layer.id = "L" + std::to_string(++next_layer_id_);
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(w, h);
  std::string error;
  bool ok = decode_image(
      file.data(), file.size(),
      [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
        write_pixels(layer.raster, 0, y, rgba, w, rows, stride, pool_);
      },
      error);
  if (!ok) {
    fail(StatusCode::InvalidArgument, error);
  }
  doc->state.layers.push_back(std::move(layer));
  Document &ref = install_document(std::move(doc), "open_asset");
  return {snapshot_json(ref), {}};
}

std::vector<BinarySlice> Kernel::binaries_for(const Json &ops, const std::vector<std::uint8_t> &binary,
                                              MappedFile &mapped) {
  const Json *with_asset = nullptr;
  std::size_t binary_ops = 0;
  for (const Json &op : ops) {
    if (!op.is_object() || !has_field(op, "op") || !op["op"].is_string()) {
      continue;
    }
    const std::string name = op["op"].get<std::string>();
    if (is_binary_op(name)) {
      ++binary_ops;
      if (has_field(op, "args") && op["args"].is_object() && has_field(op["args"], "asset_id")) {
        with_asset = &op["args"];
      }
    }
  }
  if (!with_asset) {
    return split_binaries(ops, binary);
  }
  if (binary_ops != 1 || !binary.empty()) {
    fail(StatusCode::InvalidArgument, "an image.place with asset_id must be the only binary op and carry no binary");
  }
  mapped = assets_.map(get_string(*with_asset, "asset_id"));
  return {BinarySlice{mapped.data(), mapped.size()}};
}

Reply Kernel::close_document(const Json &payload) {
  Document &doc = document_for(payload);
  std::string id = doc.id;
  journal_.remove(id);
  docs_.erase(id);
  return {Json::object(), {}};
}

std::vector<CompositeLayer> Kernel::visible_layers(const Document &doc) const { return composite_program(doc.state); }

Reply Kernel::export_png(const Json &payload) {
  Document &doc = document_for(payload);
  IRect canvas{0, 0, doc.state.width, doc.state.height};
  Blob pixels = make_blob(static_cast<std::size_t>(doc.state.width) * static_cast<std::size_t>(doc.state.height) * 4);
  composite_region(visible_layers(doc), canvas, pixels.bytes(), static_cast<std::size_t>(doc.state.width) * 4, pool_);
  ByteBuffer png = encode_png(pixels.bytes(), doc.state.width, doc.state.height,
                              static_cast<std::size_t>(doc.state.width) * 4, &pool_);
  if (png.empty()) {
    fail(StatusCode::InternalError, "PNG encoding failed");
  }
  if (png.size() > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "encoded PNG exceeds max_bin");
  }
  Json result{{"width", doc.state.width}, {"height", doc.state.height}, {"bytes", png.size()}};
  return {std::move(result), blob_from(std::move(png))};
}

Reply Kernel::export_asset(const Json &payload) {
  Document &doc = document_for(payload);
  const std::string format = get_string_or(payload, "format", "png");
  if (format != "png" && format != "jpeg" && format != "psd") {
    fail(StatusCode::Unsupported, "export format must be png, jpeg or psd");
  }
  std::int64_t quality = get_int_or(payload, "quality", 90);
  if (quality < 1 || quality > 100) {
    fail(StatusCode::InvalidArgument, "quality must be between 1 and 100");
  }
  const int w = doc.state.width;
  const int h = doc.state.height;
  const std::vector<CompositeLayer> layers = visible_layers(doc);
  const std::string ext = format == "png" ? ".png" : format == "psd" ? ".psd" : ".jpg";
  const std::string name = get_string_or(payload, "name", doc.name + ext);
  AssetInfo info;
  Json report;
  if (format == "psd") {
    const std::string id = assets_.open_output(name, "image/vnd.adobe.photoshop");
    try {
      report = export_psd(
          doc.state, layers, [&](const std::uint8_t *data, std::size_t size) { assets_.append(id, data, size); },
          pool_);
      info = assets_.close_output(id);
    } catch (...) {
      assets_.release(id);
      throw;
    }
  } else if (format == "png") {
    const std::string id = assets_.open_output(name, "image/png");
    try {
      bool ok = encode_png_bands(
          w, h,
          [&](int y, int rows, std::uint8_t *rgba, std::size_t stride) {
            composite_region(layers, IRect{0, y, w, rows}, rgba, stride, pool_);
          },
          [&](const std::uint8_t *data, std::size_t size) { assets_.append(id, data, size); }, &pool_);
      if (!ok) {
        fail(StatusCode::InternalError, "png encoding failed");
      }
      info = assets_.close_output(id);
    } catch (...) {
      assets_.release(id);
      throw;
    }
  } else {
    const std::size_t stride = static_cast<std::size_t>(w) * 4;
    constexpr int kBand = 256;
    ByteBuffer rgb(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3);
    ByteBuffer band(stride * kBand);
    for (int y = 0; y < h; y += kBand) {
      const int rows = std::min(kBand, h - y);
      composite_region(layers, IRect{0, y, w, rows}, band.data(), stride, pool_);
      pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        const std::uint8_t *src = band.data() + r * stride;
        std::uint8_t *dst = rgb.data() + (static_cast<std::size_t>(y) + r) * static_cast<std::size_t>(w) * 3;
        for (int x = 0; x < w; ++x) {
          const unsigned a = src[x * 4 + 3];
          for (int c = 0; c < 3; ++c) {
            dst[x * 3 + c] = static_cast<std::uint8_t>((src[x * 4 + c] * a + 255u * (255u - a) + 127u) / 255u);
          }
        }
      });
    }
    ByteBuffer encoded = encode_jpeg_rgb(rgb.data(), w, h, static_cast<int>(quality));
    if (encoded.empty()) {
      fail(StatusCode::InternalError, "jpeg encoding failed");
    }
    info = assets_.put(name, "image/jpeg", encoded.data(), encoded.size());
  }
  Json result = asset_json(info);
  result["width"] = w;
  result["height"] = h;
  result["format"] = format;
  if (!report.is_null()) {
    result["export_report"] = std::move(report);
  }
  return {std::move(result), {}};
}

Reply Kernel::layer_read(const Json &payload) {
  Document &doc = document_for(payload);
  std::string layer_id = get_string(payload, "layer_id");
  if (has_field(payload, "step")) {
    // The layer's pixels at a History step (the History Brush's source); a layer that
    // did not exist then, or a different canvas, reads as transparent.
    const DocState &then = history_state(doc, get_int(payload, "step"));
    const int level = parse_level(payload);
    IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
    IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
    check_output_size(rect);
    Blob blob = make_blob(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4);
    const int at = find_layer(then, layer_id);
    if (at < 0 || canvas_changed(then, doc.state)) {
      std::memset(blob.bytes(), 0, blob.size);
    } else if (level == 0) {
      read_pixels(then.layers[static_cast<std::size_t>(at)].raster, rect, blob.bytes(),
                  static_cast<std::size_t>(rect.w) * 4, pool_);
    } else {
      read_level_rgba(then.layers[static_cast<std::size_t>(at)].raster, rect, level, blob.bytes(),
                      static_cast<std::size_t>(rect.w) * 4, pool_);
    }
    Json result = read_result(rect);
    result["level"] = level;
    return {std::move(result), std::move(blob)};
  }
  int idx = find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  const Layer &layer = doc.state.layers[static_cast<std::size_t>(idx)];
  // channel: the layer's own pixels, or one of its derived effect rasters
  // (protocol §5.12); an effect the layer does not have reads as transparent.
  const std::string channel = get_string_or(payload, "channel", "pixels");
  const LayerEffects *fx = layer.effects.get();
  const Raster *source = &layer.raster;
  const bool bevel = channel == "bevel_highlight" || channel == "bevel_shadow";
  if (channel == "shadow" || channel == "stroke" || channel == "fill" || channel == "glow" || channel == "inner" ||
      channel == "inner_glow" || channel == "satin" || bevel) {
    const bool has = fx && (channel == "shadow"       ? fx->has_shadow
                            : channel == "stroke"     ? fx->has_stroke
                            : channel == "glow"       ? fx->has_glow
                            : channel == "inner"      ? fx->has_inner
                            : channel == "inner_glow" ? fx->has_inner_glow
                            : channel == "satin"      ? fx->has_satin
                            : bevel                   ? fx->has_bevel
                                                      : fx->has_fill);
    source = !has                           ? nullptr
             : channel == "shadow"          ? &fx->shadow
             : channel == "stroke"          ? &fx->stroke
             : channel == "glow"            ? &fx->glow
             : channel == "inner"           ? &fx->inner
             : channel == "inner_glow"      ? &fx->inner_glow
             : channel == "satin"           ? &fx->satin
             : channel == "bevel_highlight" ? &fx->bevel_highlight
             : channel == "bevel_shadow"    ? &fx->bevel_shadow
                                            : &fx->fill;
  } else if (channel != "pixels") {
    fail(StatusCode::InvalidArgument, "channel must be pixels, shadow, stroke, fill, glow, inner, inner_glow, satin, "
                                      "bevel_highlight or bevel_shadow");
  }
  const int level = parse_level(payload);
  IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  check_output_size(rect);
  Blob blob = make_blob(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h) * 4);
  if (!source) {
    std::memset(blob.bytes(), 0, blob.size);
  } else if (level == 0) {
    read_pixels(*source, rect, blob.bytes(), static_cast<std::size_t>(rect.w) * 4, pool_);
  } else {
    read_level_rgba(*source, rect, level, blob.bytes(), static_cast<std::size_t>(rect.w) * 4, pool_);
  }
  Json result = read_result(rect);
  result["generation"] = layer.generation;
  result["level"] = level;
  return {std::move(result), std::move(blob)};
}

Reply Kernel::composite_read(const Json &payload) {
  Document &doc = document_for(payload);
  const int level = parse_level(payload);
  const IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  check_output_size(rect);
  const std::size_t stride = static_cast<std::size_t>(rect.w) * 4;
  Blob blob = make_blob(stride * static_cast<std::size_t>(rect.h));
  if (level == 0) {
    composite_region(visible_layers(doc), rect, blob.bytes(), stride, pool_);
  } else {
    std::vector<CompositeLayer> layers = composite_program(doc.state);
    std::vector<Raster> rasters;
    std::vector<MaskPtr> masks;
    rasters.reserve(layers.size());
    masks.reserve(layers.size());
    std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(rect.h));
    std::vector<std::uint8_t> grey(static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h));
    for (CompositeLayer &c : layers) {
      if (c.op != CompositeOp::Layer && c.op != CompositeOp::Adjust) {
        continue;
      }
      const Layer &l = doc.state.layers[c.index];
      if (c.op == CompositeOp::Layer) {
        read_level_rgba(*c.raster, rect, level, rgba.data(), stride, pool_);
        rasters.emplace_back(rect.right(), rect.bottom());
        write_pixels(rasters.back(), rect.x, rect.y, rgba.data(), rect.w, rect.h, stride, pool_);
        c.raster = &rasters.back();
      }
      if (c.mask) {
        read_level_mask(*l.mask, doc.state.width, doc.state.height, rect, level, grey.data(),
                        static_cast<std::size_t>(rect.w), pool_);
        masks.push_back(mask_from_bytes(rect.right(), rect.bottom(), l.mask->value, rect, grey.data(),
                                        static_cast<std::size_t>(rect.w), pool_));
        c.mask = masks.back().get();
      }
    }
    composite_region(layers, rect, blob.bytes(), stride, pool_);
  }
  Json result = read_result(rect);
  result["level"] = level;
  return {std::move(result), std::move(blob)};
}

Reply Kernel::layer_thumbnail(const Json &payload) {
  Document &doc = document_for(payload);
  std::string layer_id = get_string(payload, "layer_id");
  int idx = find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  int max = static_cast<int>(has_field(payload, "max") ? get_int_in(payload, "max", 1, 1024) : 64);
  std::string channel = get_string_or(payload, "channel", "pixels");
  if (channel != "pixels" && channel != "mask") {
    fail(StatusCode::InvalidArgument, "channel must be \"pixels\" or \"mask\"");
  }
  const Layer &layer = doc.state.layers[static_cast<std::size_t>(idx)];
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> pixels;
  if (channel == "mask") {
    if (!layer.mask) {
      fail(StatusCode::NotFound, "layer " + layer_id + " has no mask");
    }
    pixels = mask_thumbnail(*layer.mask, max, w, h, pool_);
  } else {
    pixels = thumbnail(layer.raster, max, w, h, pool_);
  }
  return {Json{{"width", w}, {"height", h}}, blob_from(std::move(pixels))};
}

Reply Kernel::mask_read(const Json &payload) {
  Document &doc = document_for(payload);
  std::string layer_id = get_string(payload, "layer_id");
  int idx = find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  const Layer &layer = doc.state.layers[static_cast<std::size_t>(idx)];
  const int level = parse_level(payload);
  IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  if (!layer.mask) {
    fail(StatusCode::NotFound, "layer " + layer_id + " has no mask");
  }
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
  Blob blob;
  if (!rect.empty()) {
    blob = make_blob(bytes);
    if (level == 0) {
      read_layer_mask(*layer.mask, rect, blob.bytes(), static_cast<std::size_t>(rect.w), pool_);
    } else {
      read_level_mask(*layer.mask, doc.state.width, doc.state.height, rect, level, blob.bytes(),
                      static_cast<std::size_t>(rect.w), pool_);
    }
  }
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", layer.mask->generation},
              {"level", level}};
  return {std::move(result), std::move(blob)};
}

Reply Kernel::channel_read(const Json &payload) {
  Document &doc = document_for(payload);
  const std::string id = get_string(payload, "channel_id");
  const int idx = find_channel(doc.state, id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "channel " + id + " not found");
  }
  const AlphaChannel &ch = doc.state.channels[static_cast<std::size_t>(idx)];
  const int level = parse_level(payload);
  IRect canvas = level_canvas(doc.state.width, doc.state.height, level);
  IRect rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : canvas;
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
  Blob blob;
  if (!rect.empty()) {
    blob = make_blob(bytes);
    if (level == 0) {
      read_layer_mask(ch.mask, rect, blob.bytes(), static_cast<std::size_t>(rect.w), pool_);
    } else {
      read_level_mask(ch.mask, doc.state.width, doc.state.height, rect, level, blob.bytes(),
                      static_cast<std::size_t>(rect.w), pool_);
    }
  }
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", ch.mask.generation},
              {"level", level}};
  return {std::move(result), std::move(blob)};
}

Reply Kernel::selection_read(const Json &payload) {
  Document &doc = document_for(payload);
  const Mask *mask = doc.state.selection.get();
  IRect canvas{0, 0, doc.state.width, doc.state.height};
  IRect rect;
  if (mask) {
    rect = has_field(payload, "rect") ? parse_rect(payload["rect"], canvas, "rect") : mask->bounds();
  } else if (has_field(payload, "rect")) {
    parse_rect(payload["rect"], canvas, "rect");
  }
  std::size_t bytes = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  if (bytes > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "result of " + std::to_string(bytes) + " bytes exceeds max_bin; read a smaller rect");
  }
  Blob blob;
  if (mask && !rect.empty()) {
    blob = make_blob(bytes);
    read_selection(*mask, rect, blob.bytes(), static_cast<std::size_t>(rect.w), pool_);
  }
  Json result{{"rect", rect_json(rect)},
              {"stride", rect.empty() ? 0 : rect.w},
              {"format", "r8"},
              {"generation", doc.state.selection_generation}};
  return {std::move(result), std::move(blob)};
}

Reply Kernel::validate(const Json &payload, const std::vector<std::uint8_t> &binary) {
  Document &doc = document_for(payload);
  const Json &tx = require_object(payload, "transaction");
  TxHeader header = parse_transaction(tx, doc.id);
  check_policy(tx, header);
  if (header.expected_revision != doc.revision) {
    fail(StatusCode::RevisionConflict, "expected_revision " + std::to_string(header.expected_revision) +
                                           " but document is at " + std::to_string(doc.revision));
  }
  const Json &ops = tx["operations"];
  MappedFile mapped;
  std::vector<BinarySlice> binaries = binaries_for(ops, binary, mapped);
  TxOutcome outcome = apply_operations(doc, ops, binaries, next_layer_id_, pool_);
  return {Json{{"warnings", outcome.warnings}}, {}};
}

namespace {

// Rects an amended history step must report on undo/redo: both steps' changes.
void merge_rects(PixelRects &into, const PixelRects &from) {
  for (const auto &[id, rect] : from) {
    auto it = into.find(id);
    if (it == into.end()) {
      into.emplace(id, rect);
    } else {
      it->second = unite(it->second, rect);
    }
  }
}

}

Reply Kernel::commit(const Json &payload, const std::vector<std::uint8_t> &binary) {
  Document &doc = document_for(payload);
  const Json &tx = require_object(payload, "transaction");
  TxHeader header = parse_transaction(tx, doc.id);
  check_policy(tx, header);
  if (header.expected_revision != doc.revision) {
    fail(StatusCode::RevisionConflict, "expected_revision " + std::to_string(header.expected_revision) +
                                           " but document is at " + std::to_string(doc.revision));
  }
  const Json &ops = tx["operations"];
  MappedFile mapped;
  std::vector<BinarySlice> binaries = binaries_for(ops, binary, mapped);
  TxOutcome outcome = apply_operations(doc, ops, binaries, next_layer_id_, pool_);
  Affected affected = diff_states(doc.state, outcome.state, outcome.rects, outcome.mask_rects, outcome.touched);
  std::uint64_t clock = assign_generations(outcome.state, affected, doc.generation_clock);
  std::uint64_t revision = doc.revision + 1;
  Json record{{"kind", "commit"},
              {"document_id", doc.id},
              {"journal_id", journal_id(revision)},
              {"revision", revision},
              {"transaction_id", header.transaction_id},
              {"time_ms", now_ms()},
              {"transaction", tx},
              {"tiles", hash_tiles(changed_tiles(doc.state, outcome.state, affected))}};
  add_canvas(record, doc.state, outcome.state);
  if (affected.selection) {
    record["selection"] = selection_record(doc.state, outcome.state);
  }
  Json masks = mask_records(doc.state, outcome.state);
  if (!masks.empty()) {
    record["masks"] = std::move(masks);
  }
  if (affected.channels) {
    record["channels"] = channels_json(outcome.state);
  }
  if (affected.paths) {
    record["paths"] = paths_json(outcome.state);
  }
  record["nodes"] = nodes_json(outcome.state);
  HistoryEntry entry;
  entry.transaction_id = header.transaction_id;
  entry.label = header.label;
  entry.origin = header.origin;
  entry.revision = revision;
  entry.after = outcome.state;
  entry.pixel_rects = std::move(outcome.rects);
  entry.mask_rects = std::move(outcome.mask_rects);
  entry.touched = std::move(outcome.touched);
  doc.history.reserve(doc.cursor + 1);
  persist(doc, doc.state, outcome.state, affected);
  journal_.append(doc.id, dump_line(record));

  static_assert(std::is_nothrow_move_assignable<DocState>::value, "commit must not throw after the journal append");
  static_assert(std::is_nothrow_move_constructible<HistoryEntry>::value,
                "commit must not throw after the journal append");
  // amend (a dialog previewing through commits): the step replaces the previous
  // one when that has the same label and origin, so one undo returns to the state
  // before the first preview. The revision still advances.
  const bool amend = get_bool_or(tx, "amend", false) && doc.cursor > 0 &&
                     doc.history[doc.cursor - 1].label == entry.label &&
                     doc.history[doc.cursor - 1].origin == entry.origin;
  if (amend) {
    HistoryEntry &last = doc.history[doc.cursor - 1];
    merge_rects(entry.pixel_rects, last.pixel_rects);
    merge_rects(entry.mask_rects, last.mask_rects);
    entry.touched.insert(last.touched.begin(), last.touched.end());
    entry.before = std::move(last.before);
    doc.history.resize(doc.cursor - 1);
  } else {
    entry.before = std::move(doc.state);
    doc.history.resize(doc.cursor);
  }
  doc.history.push_back(std::move(entry));
  doc.cursor = doc.history.size();
  doc.state = std::move(outcome.state);
  doc.revision = revision;
  doc.generation_clock = clock;

  checkpoint_quietly(doc);
  Json receipt{{"transaction_id", header.transaction_id},
               {"amended", amend},
               {"revision", revision},
               {"journal_id", journal_id(revision)},
               {"affected", affected_json(affected)},
               {"snapshot", snapshot_json(doc)}};
  return {std::move(receipt), {}};
}

Reply Kernel::step_history(const Json &payload, bool forward) {
  Document &doc = document_for(payload);
  std::int64_t expected = get_int(payload, "expected_revision");
  if (expected < 0 || static_cast<std::uint64_t>(expected) != doc.revision) {
    fail(StatusCode::RevisionConflict,
         "expected_revision " + std::to_string(expected) + " but document is at " + std::to_string(doc.revision));
  }
  if (forward ? doc.cursor >= doc.history.size() : doc.cursor == 0) {
    fail(StatusCode::InvalidArgument, forward ? "nothing to redo" : "nothing to undo");
  }
  HistoryEntry &entry = doc.history[forward ? doc.cursor : doc.cursor - 1];
  DocState target = forward ? entry.after : entry.before;
  Affected affected = diff_states(doc.state, target, entry.pixel_rects, entry.mask_rects, entry.touched);
  std::uint64_t clock = assign_generations(target, affected, doc.generation_clock);
  std::uint64_t revision = doc.revision + 1;
  Json record{{"kind", forward ? "redo" : "undo"},
              {"document_id", doc.id},
              {"journal_id", journal_id(revision)},
              {"revision", revision},
              {"transaction_id", entry.transaction_id},
              {"time_ms", now_ms()},
              {"tiles", hash_tiles(changed_tiles(doc.state, target, affected))}};
  add_canvas(record, doc.state, target);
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
  record["nodes"] = nodes_json(target);
  persist(doc, doc.state, target, affected);
  journal_.append(doc.id, dump_line(record));
  doc.state = std::move(target);
  doc.cursor = forward ? doc.cursor + 1 : doc.cursor - 1;
  doc.revision = revision;
  doc.generation_clock = clock;
  checkpoint_quietly(doc);
  Json receipt{{"transaction_id", entry.transaction_id},
               {"revision", revision},
               {"journal_id", journal_id(revision)},
               {"affected", affected_json(affected)},
               {"snapshot", snapshot_json(doc)}};
  return {std::move(receipt), {}};
}

Reply Kernel::undo(const Json &payload) { return step_history(payload, false); }

Reply Kernel::redo(const Json &payload) { return step_history(payload, true); }

Reply Kernel::history(const Json &payload) {
  Document &doc = document_for(payload);
  Json entries = Json::array();
  for (const HistoryEntry &e : doc.history) {
    entries.push_back(
        Json{{"transaction_id", e.transaction_id}, {"label", e.label}, {"revision", e.revision}, {"origin", e.origin}});
  }
  return {Json{{"entries", std::move(entries)}, {"cursor", doc.cursor}}, {}};
}

}
