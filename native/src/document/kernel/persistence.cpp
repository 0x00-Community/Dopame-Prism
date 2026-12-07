#include "editor/document/kernel/persistence.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/unique_fd.hpp"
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
#include <fcntl.h>
#include <iterator>
#include <map>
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
  journal_.store(doc.id, doc.chain.segment, blobs);
  remember(doc, fresh);
}

void Persistence::remember(Document &doc, std::vector<std::string> &fresh) {
  for (std::string &hex : fresh) {
    doc.chain.where[hex] = doc.chain.segment;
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

void Persistence::rotate(Document &doc, bool background) {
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
  add_precision_state(record, precision_through(doc, doc.cursor));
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
  std::vector<std::string> old = doc.chain.packs;
  if (!doc.chain.segment.empty()) {
    old.push_back(doc.chain.segment);
  }
  std::map<std::string, std::uint64_t> live_in;
  for (std::size_t i = 0; i < blobs.size(); ++i) {
    auto at = doc.chain.where.find(live[i]);
    if (at != doc.chain.where.end()) {
      live_in[at->second] += blobs[i].size;
    }
  }
  auto keeps = [&](const std::string &stem) {
    struct stat st{};
    const std::string path = stem.empty() ? journal_.pack_path(doc.id) : journal_.segment_pack_path(stem);
    if (::stat(path.c_str(), &st) != 0 || st.st_size == 0) {
      return false;
    }
    return static_cast<double>(live_in[stem]) >= keep_ * static_cast<double>(st.st_size);
  };
  const bool keep_base = keeps("");
  std::vector<std::string> kept;
  std::vector<std::string> retire;
  for (const std::string &stem : old) {
    (keeps(stem) ? kept : retire).push_back(stem);
  }
  const std::string next = doc.id + "-" + std::to_string(doc.revision) + "-" + std::to_string(++doc.chain.rotations);
  auto job = std::make_shared<JournalCompaction>();
  std::uint64_t written = 0;
  for (std::size_t i = 0; i < blobs.size(); ++i) {
    auto at = doc.chain.where.find(live[i]);
    const bool stays = at != doc.chain.where.end() &&
                       (at->second.empty() ? keep_base
                                           : std::find(kept.begin(), kept.end(), at->second) != kept.end());
    if (!stays) {
      written += blobs[i].size;
      job->plan.blobs.push_back(blobs[i]);
      job->copied.push_back(live[i]);
    }
  }
  job->plan.write_pack = !keep_base || !job->plan.blobs.empty();
  job->plan.pack = keep_base ? next + "-live" : "";
  job->packs = kept;
  if (keep_base && job->plan.write_pack) {
    job->packs.push_back(job->plan.pack);
  }
  std::vector<std::string> listed = job->packs;
  listed.insert(listed.end(), retire.begin(), retire.end());
  record["segment"] = Json{{"next", next}, {"packs", listed}};
  record["receipts"] = receipts_.window_json(doc.id);
  const Json link{{"kind", "segment"},
                  {"document_id", doc.id},
                  {"journal_id", journal_id(doc.revision)},
                  {"revision", doc.revision},
                  {"time_ms", now_ms()},
                  {"segment", {{"next", next}}}};
  journal_.link(doc.id, doc.chain.segment, next, dump_line(link));
  doc.chain.segment = next;
  doc.chain.packs = listed;
  doc.packed = std::unordered_set<std::string>(live.begin(), live.end());
  std::uint64_t total = written;
  for (const std::string &stem : job->packs) {
    struct stat st{};
    if (stem != job->plan.pack && ::stat(journal_.segment_pack_path(stem).c_str(), &st) == 0) {
      total += static_cast<std::uint64_t>(st.st_size);
    }
  }
  if (keep_base) {
    struct stat st{};
    total += ::stat(journal_.pack_path(doc.id).c_str(), &st) == 0 ? static_cast<std::uint64_t>(st.st_size) : 0;
  }
  doc.compact_checked = total;
  job->snapshot = doc.state;
  job->plan.document_id = doc.id;
  job->plan.line = dump_line(record);
  job->plan.drop_logs = old;
  job->plan.retire = std::move(retire);
  if (!background) {
    journal_.install(job->plan);
    finish(doc, *job);
    return;
  }
  const JournalCompaction *plan = job.get();
  const Journal &journal = journal_;
  job->done = std::async(std::launch::async, [plan, &journal] { journal.install(plan->plan); });
  doc.chain.running = std::move(job);
}

void Persistence::finish(Document &doc, JournalCompaction &job) {
  for (const std::string &hex : job.copied) {
    doc.chain.where[hex] = job.plan.pack;
  }
  for (auto it = doc.chain.where.begin(); it != doc.chain.where.end();) {
    it = doc.packed.count(it->first) == 0 ? doc.chain.where.erase(it) : std::next(it);
  }
  doc.chain.packs = std::move(job.packs);
}

void Persistence::settle(Document &doc) {
  if (!doc.chain.running) {
    return;
  }
  const std::shared_ptr<JournalCompaction> job = std::move(doc.chain.running);
  doc.chain.running.reset();
  job->done.get();
  finish(doc, *job);
}

void Persistence::checkpoint(Document &doc) {
  try {
    settle(doc);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] checkpoint of %s failed: %s\n", doc.id.c_str(), e.what());
  }
  rotate(doc, false);
}

std::uint64_t Persistence::pack_bytes(const Document &doc) const {
  std::uint64_t total = 0;
  struct stat st{};
  if (::stat(journal_.pack_path(doc.id).c_str(), &st) == 0) {
    total += static_cast<std::uint64_t>(st.st_size);
  }
  std::vector<std::string> segments = doc.chain.packs;
  segments.push_back(doc.chain.segment);
  for (const std::string &segment : segments) {
    if (!segment.empty() && ::stat(journal_.segment_pack_path(segment).c_str(), &st) == 0) {
      total += static_cast<std::uint64_t>(st.st_size);
    }
  }
  return total;
}

void Persistence::maybe_checkpoint(Document &doc) {
  if (doc.chain.running) {
    if (doc.chain.running->done.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      return;
    }
    settle(doc);
  }
  const std::uint64_t pack = pack_bytes(doc);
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
    rotate(doc, true);
  }
}

DeviceFlush::~DeviceFlush() {
  {
    std::lock_guard<std::mutex> lock(mutex);
    stop = true;
  }
  wake.notify_all();
  if (done.valid()) {
    done.wait();
  }
}

void Persistence::request_device_flush(Document &doc) {
  if (!doc.chain.flush) {
    doc.chain.flush = std::make_shared<DeviceFlush>();
  }
  DeviceFlush &f = *doc.chain.flush;
  {
    std::lock_guard<std::mutex> lock(f.mutex);
    f.path = journal_.wal_file(doc.id, doc.chain.segment);
    f.due = std::chrono::steady_clock::now() + flush_idle_;
    ++f.requested;
    if (f.running) {
      return;
    }
    f.running = true;
  }
  DeviceFlush *state = &f;
  f.done = std::async(std::launch::async, [state] {
    std::unique_lock<std::mutex> lock(state->mutex);
    for (;;) {
      if (state->flushed == state->requested) {
        state->running = false;
        return;
      }
      if (!state->stop && std::chrono::steady_clock::now() < state->due) {
        state->wake.wait_until(lock, state->due);
        continue;
      }
      const std::string path = state->path;
      const std::uint64_t target = state->requested;
      lock.unlock();
      const auto start = std::chrono::steady_clock::now();
      UniqueFd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
      if (fd) {
        (void)sync_file(fd.get(), Durability::Device);
      }
      const auto spent = std::chrono::steady_clock::now() - start;
      lock.lock();
      state->flushed = target;
      ++state->calls;
      state->nanos += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(spent).count());
    }
  });
}

void Persistence::checkpoint_quietly(Document &doc) {
  if (journal_.broken(doc.id)) {
    return;
  }
  try {
    if (device_flush_) {
      request_device_flush(doc);
    }
    maybe_checkpoint(doc);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] checkpoint of %s failed: %s\n", doc.id.c_str(), e.what());
  }
}

void Persistence::note(const Document &doc, const RequestStamp &request, std::uint64_t revision,
                       const std::string &transaction_id) noexcept {
  if (request.empty()) {
    return;
  }
  try {
    ReceiptRecord r;
    r.key = request.key;
    r.method = request.method;
    r.digest = request.digest;
    r.revision = revision;
    r.transaction_id = transaction_id;
    r.time_ms = now_ms();
    receipts_.add(doc.id, std::move(r));
  } catch (...) {
  }
}

void Persistence::journal_document(Document &doc, const std::string &kind, const RequestStamp &request) {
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
  add_precision_state(record, precision_through(doc, doc.cursor));
  if (!request.empty()) {
    record["request"] = request_json(request);
  }
  persist(doc, DocState{}, doc.state, all);
  journal_.append(doc.id, doc.chain.segment, dump_line(record));
}

Json Persistence::step_record(const Document &doc, const char *kind, std::uint64_t revision,
                         const std::string &transaction_id, const DocState &target, const Affected &affected,
                         const Json *transaction, const RequestStamp &request) {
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
  if (!request.empty()) {
    record["request"] = request_json(request);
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

void Persistence::add_precision_state(Json &record, const std::vector<PrecisionNote> &in_effect) const {
  if (!in_effect.empty()) {
    record["precision_state"] = precision_json(in_effect);
  }
}

void Persistence::write(const Document &doc, const std::vector<PackBlob> &blobs, const Json &record) {
  journal_.store(doc.id, doc.chain.segment, blobs);
  journal_.append(doc.id, doc.chain.segment, dump_line(record));
}

void Persistence::append(const Document &doc, const Json &record) {
  journal_.append(doc.id, doc.chain.segment, dump_line(record));
}

DeviceFlushStats Persistence::device_flushes(const Document &doc) const {
  DeviceFlushStats out;
  if (doc.chain.flush) {
    std::lock_guard<std::mutex> lock(doc.chain.flush->mutex);
    out.requested = doc.chain.flush->requested;
    out.flushed = doc.chain.flush->flushed;
    out.calls = doc.chain.flush->calls;
    out.nanos = doc.chain.flush->nanos;
  }
  return out;
}

void Persistence::remove(Document &doc) {
  if (doc.chain.flush) {
    std::lock_guard<std::mutex> lock(doc.chain.flush->mutex);
    doc.chain.flush->requested = doc.chain.flush->flushed;
  }
  doc.chain.flush.reset();
  try {
    settle(doc);
  } catch (const std::exception &) {
  }
  std::vector<std::string> segments = doc.chain.packs;
  if (!doc.chain.segment.empty()) {
    segments.push_back(doc.chain.segment);
  }
  const std::vector<std::string> failed = journal_.remove(doc.id, segments);
  if (!failed.empty()) {
    health_.remove_failed.push_back(doc.id);
    std::fprintf(stderr, "[editor-worker] closing %s kept its journal: %s could not be removed\n", doc.id.c_str(),
                 failed.front().c_str());
  }
  receipts_.drop(doc.id);
}
}
