#include "editor/document/kernel/persistence.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/store/wal_frame.hpp"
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
#include <cerrno>
#include <exception>
#include <set>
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
  journal_.store(doc.id, tail_pack(doc), blobs);
  remember(doc, fresh);
}

void Persistence::remember(Document &doc, std::vector<std::string> &fresh) {
  for (std::string &hex : fresh) {
    doc.chain.where[hex] = doc.chain.tail_pack();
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

namespace {

std::vector<std::string> chain_packs(const JournalChain &chain) {
  std::vector<std::string> out;
  for (const LogEntry &l : chain.logs) {
    if (!l.pack.empty()) {
      out.push_back(l.pack);
    }
  }
  out.insert(out.end(), chain.packs.begin(), chain.packs.end());
  return out;
}

Json aliases_json(const std::vector<std::pair<std::string, std::string>> &aliases) {
  Json out = Json::array();
  for (const auto &a : aliases) {
    out.push_back(Json::array({a.first, a.second}));
  }
  return out;
}

}

const std::string &Persistence::tail_pack(const Document &doc) const {
  if (!doc.chain.open()) {
    throw JournalFailure("journal: document " + doc.id + " has no journal; nothing was written", true);
  }
  return doc.chain.tail_pack();
}

Manifest Persistence::layout_of(const Document &doc, std::uint64_t generation) const {
  Manifest m;
  m.journal = doc.chain.journal;
  m.generation = generation;
  m.next_file = doc.chain.next_file;
  m.logs = doc.chain.logs;
  m.packs = doc.chain.packs;
  m.retained = doc.chain.retained;
  m.document = doc.id;
  m.aliases = doc.chain.aliases;
  m.time_ms = now_ms();
  return m;
}

void Persistence::publish(const Manifest &m) const {
  // The JSON is gone before the layout is written: destroying it allocates, and a failure there while a publish
  // failure unwinds would end the process.
  const std::string line = dump_line(manifest_json(m));
  const std::string name = manifest_name(m.journal, m.generation);
  journal_.publish(name, line, journal_.commit_sync());
}

void Persistence::open_tail(Document &doc, std::uint64_t base_revision) {
  JournalChain &chain = doc.chain;
  const std::uint64_t file = chain.next_file++;
  const std::string stem = artifact_stem(chain.journal, file, new_attempt());
  LogHeader h;
  h.journal = chain.journal;
  h.file = stem + ".jlog";
  h.predecessor = chain.open() ? chain.tail() : "";
  h.base_revision = base_revision;
  h.generation = chain.generation + 1;
  journal_.create(doc.id, h.file, dump_line(header_json(h)));
  try {
    journal_.create(doc.id, stem + ".jpack", "");
  } catch (...) {
    journal_.close(h.file);
    (void)journal_.unlink_names({h.file});
    throw;
  }
  LogEntry e;
  e.name = h.file;
  e.pack = stem + ".jpack";
  e.base_revision = base_revision;
  chain.logs.push_back(std::move(e));
}

void Persistence::drop_tail(Document &doc) {
  const LogEntry tail = doc.chain.logs.back();
  doc.chain.logs.pop_back();
  journal_.close(tail.name);
  journal_.close(tail.pack);
  (void)journal_.unlink_names({tail.name, tail.pack});
  (void)journal_.sync_dir();
}

void Persistence::forget_older_layouts(const Manifest &now) const {
  // `now` is on disk (its folder synced), so every file an older layout of the journal names and `now` does not is
  // garbage, including the files of a layout whose publication was left uncertain and has since been superseded.
  JournalGenerations older;
  try {
    for (const auto &g : generations(now.journal)) {
      if (g.first < now.generation) {
        older.push_back(g);
      }
    }
  } catch (const std::bad_alloc &) {
    throw;
  } catch (const std::exception &e) {
    // Older layouts only cost space; the next start removes them.
    std::fprintf(stderr, "[editor-worker] older layouts of %s kept: %s\n", now.journal.c_str(), e.what());
    return;
  }
  if (!older.empty()) {
    collect(now.journal, older, now, true);
  }
}

void Persistence::rotate(Document &doc, bool background) {
  if (!doc.chain.open()) {
    return;
  }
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
  record["receipts"] = receipts_.window_json(doc.id);
  record["aliases"] = aliases_json(doc.chain.aliases);
  // Kept as text from here on: destroying a JSON tree allocates, and no tree may be left to destroy while a failed
  // publish unwinds.
  std::string record_line = dump_line(record);
  record = Json();
  const std::vector<std::string> old = chain_packs(doc.chain);
  std::map<std::string, std::uint64_t> live_in;
  for (std::size_t i = 0; i < blobs.size(); ++i) {
    auto at = doc.chain.where.find(live[i]);
    if (at != doc.chain.where.end()) {
      live_in[at->second] += blobs[i].size;
    }
  }
  std::vector<std::string> kept;
  for (const std::string &pack : old) {
    const std::uint64_t size = journal_.file_bytes(pack);
    if (size > 0 && static_cast<double>(live_in[pack]) >= keep_ * static_cast<double>(size)) {
      kept.push_back(pack);
    }
  }

  const std::string old_tail = doc.chain.tail();
  const std::string old_pack = doc.chain.tail_pack();
  open_tail(doc, doc.revision);
  const std::uint64_t checkpoint_file = doc.chain.next_file++;
  LogEntry &sealed = doc.chain.logs[doc.chain.logs.size() - 2];
  sealed.sealed = true;
  auto unseal = [&doc, this] {
    LogEntry &e = doc.chain.logs[doc.chain.logs.size() - 2];
    e.sealed = false;
    e.end = 0;
    drop_tail(doc);
  };
  try {
    sealed.end = journal_.file_bytes(old_tail);
    if (!journal_.seal(old_tail)) {
      const int saved = errno;
      throw JournalFailure("journal: cannot flush " + old_tail + " before the checkpoint: " + std::strerror(saved) +
                               "; the journal is unchanged",
                           true);
    }
  } catch (...) {
    unseal();
    throw;
  }
  Manifest before;
  try {
    before = layout_of(doc, ++doc.chain.generation);
    publish(before);
  } catch (const JournalFailure &e) {
    if (e.settled()) {
      unseal();
    } else {
      journal_.mark_broken(doc.id);
    }
    throw;
  } catch (...) {
    unseal();
    throw;
  }
  journal_.close(old_tail);
  journal_.close(old_pack);
  forget_older_layouts(before);

  auto job = std::make_shared<JournalCompaction>();
  const std::string stem = artifact_stem(doc.chain.journal, checkpoint_file, new_attempt());
  for (std::size_t i = 0; i < blobs.size(); ++i) {
    auto at = doc.chain.where.find(live[i]);
    const bool stays = at != doc.chain.where.end() && std::find(kept.begin(), kept.end(), at->second) != kept.end();
    if (!stays) {
      job->plan.blobs.push_back(blobs[i]);
      job->copied.push_back(live[i]);
    }
  }
  LogHeader h;
  h.journal = doc.chain.journal;
  h.file = stem + ".jlog";
  h.base_revision = doc.revision;
  h.generation = ++doc.chain.generation;
  job->plan.document_id = doc.id;
  job->plan.log.name = h.file;
  job->plan.log.first_line = dump_line(header_json(h));
  job->plan.log.line = std::move(record_line);
  if (!job->plan.blobs.empty()) {
    job->plan.pack.name = stem + ".jpack";
  }
  Manifest &m = job->layout;
  m.journal = doc.chain.journal;
  m.generation = h.generation;
  m.next_file = doc.chain.next_file;
  LogEntry c;
  c.name = h.file;
  c.pack = job->plan.pack.name;
  c.base_revision = doc.revision;
  c.sealed = true;
  c.end = frame_wal_record(job->plan.log.first_line).size() + frame_wal_record(job->plan.log.line).size();
  m.logs = {c, doc.chain.logs.back()};
  m.packs = kept;
  m.retained = doc.chain.retained;
  m.document = doc.id;
  m.aliases = doc.chain.aliases;
  m.time_ms = now_ms();
  const std::vector<std::string> now = m.files();
  const std::set<std::string> keep(now.begin(), now.end());
  const std::set<std::string> retained(m.retained.begin(), m.retained.end());
  for (const std::string &name : before.files()) {
    if (keep.count(name) == 0 && retained.count(name) == 0) {
      job->plan.superseded.push_back(name);
    }
  }
  job->plan.old_manifests.push_back(manifest_name(before.journal, before.generation));
  job->plan.manifest = manifest_name(m.journal, m.generation);
  job->plan.manifest_line = dump_line(manifest_json(m));
  doc.packed = std::unordered_set<std::string>(live.begin(), live.end());
  std::uint64_t total = 0;
  for (const PackBlob &b : job->plan.blobs) {
    total += kPackHeader + b.size;
  }
  for (const std::string &pack : kept) {
    total += journal_.file_bytes(pack);
  }
  doc.compact_checked = total;
  ++doc.chain.rotations;
  job->snapshot = doc.state;
  if (!background) {
    std::exception_ptr failed;
    try {
      journal_.install(job->plan, job->published);
    } catch (...) {
      failed = std::current_exception();
    }
    finish(doc, *job);
    if (failed) {
      std::rethrow_exception(failed);
    }
    return;
  }
  JournalCompaction *plan = job.get();
  const Journal &journal = journal_;
  job->done = std::async(std::launch::async, [plan, &journal] { journal.install(plan->plan, plan->published); });
  doc.chain.running = std::move(job);
}

void Persistence::finish(Document &doc, JournalCompaction &job) {
  if (!job.published.load()) {
    return;
  }
  // The layout is on disk now, so the chain has to follow it without failing halfway: the planned layout already
  // holds {checkpoint log, current tail} (nothing changes the tail entry while the job runs), and swapping it in
  // cannot throw.
  doc.chain.logs.swap(job.layout.logs);
  doc.chain.packs.swap(job.layout.packs);
  try {
    for (const std::string &hex : job.copied) {
      doc.chain.where[hex] = job.plan.pack.name;
    }
    for (auto it = doc.chain.where.begin(); it != doc.chain.where.end();) {
      it = doc.packed.count(it->first) == 0 ? doc.chain.where.erase(it) : std::next(it);
    }
  } catch (...) {
    // `where` only decides which packs the next checkpoint keeps; a missing or stale entry makes it copy that
    // tile again, which is safe.
  }
}

void Persistence::settle(Document &doc) {
  if (!doc.chain.running) {
    return;
  }
  const std::shared_ptr<JournalCompaction> job = std::move(doc.chain.running);
  doc.chain.running.reset();
  std::exception_ptr failed;
  try {
    job->done.get();
  } catch (...) {
    failed = std::current_exception();
  }
  finish(doc, *job);
  if (failed) {
    std::rethrow_exception(failed);
  }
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
  for (const std::string &pack : chain_packs(doc.chain)) {
    total += journal_.file_bytes(pack);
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
    f.path = journal_.path(doc.chain.tail());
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
  if (journal_.broken(doc.id) || !doc.chain.open()) {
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

StagedReceipt Persistence::stage_receipt(const std::string &document_id, const RequestStamp &request,
                                         const std::string &transaction_id) {
  if (request.empty()) {
    return StagedReceipt{};
  }
  ReceiptRecord r;
  r.key = request.key;
  r.method = request.method;
  r.digest = request.digest;
  r.scope = request.scope;
  r.transaction_id = transaction_id;
  r.key_epoch = kKeyEpoch;
  return receipts_.stage(document_id, std::move(r));
}

void Persistence::publish_receipt(StagedReceipt &staged, std::uint64_t revision, std::int64_t time_ms) noexcept {
  if (!staged.live()) {
    return;
  }
  ReceiptRecord &r = staged.record();
  r.revision = revision;
  r.time_ms = time_ms;
  auto it = stamps_.find(r.key);
  if (it != stamps_.end() && it->second.digest == r.digest && it->second.method == r.method) {
    it->second.state = StampState::Committed;
    it->second.revision = revision;
    it->second.time_ms = time_ms;
  }
  receipts_.publish(staged);
}

std::int64_t Persistence::journal_document(Document &doc, const std::string &kind, const RequestStamp &request) {
  Affected all;
  for (const Layer &l : doc.state.layers) {
    all.created.push_back(l.id);
  }
  const std::int64_t time = now_ms();
  Json record{{"kind", kind},
              {"document_id", doc.id},
              {"journal_id", journal_id(doc.revision)},
              {"revision", doc.revision},
              {"time_ms", time},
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
  const std::string line = dump_line(record);
  doc.chain = JournalChain{};
  // A reserved request names its journal before anything is written, so that its fence can tell after a crash
  // whether this journal holds the commit.
  doc.chain.journal = request.journal.empty() ? new_journal_uuid() : request.journal;
  doc.packed.clear();
  open_tail(doc, doc.revision);
  try {
    publish(layout_of(doc, ++doc.chain.generation));
    persist(doc, DocState{}, doc.state, all);
    journal_.append(doc.id, doc.chain.tail(), line);
  } catch (...) {
    abandon(doc, true);
    throw;
  }
  return time;
}

void Persistence::abandon(Document &doc, bool published) {
  // Nothing was committed: the manifest goes first, so a crash part-way leaves no layout naming missing files.
  if (journal_.broken(doc.id)) {
    return;
  }
  std::vector<std::string> names;
  for (const LogEntry &l : doc.chain.logs) {
    journal_.close(l.name);
    journal_.close(l.pack);
    names.push_back(l.name);
    names.push_back(l.pack);
  }
  // The data goes only once no layout that names it can be left on disk; otherwise startup finds a layout whose
  // files are whole and recovers it.
  const bool unlisted =
      !published || (journal_.unlink_names({manifest_name(doc.chain.journal, doc.chain.generation)}).empty() &&
                     journal_.sync_dir());
  if (unlisted) {
    (void)journal_.unlink_names(names);
    (void)journal_.sync_dir();
  }
  doc.chain = JournalChain{};
  doc.packed.clear();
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
  journal_.store(doc.id, tail_pack(doc), blobs);
  journal_.append(doc.id, doc.chain.tail(), dump_line(record));
}

void Persistence::append(const Document &doc, const Json &record) {
  (void)tail_pack(doc);
  journal_.append(doc.id, doc.chain.tail(), dump_line(record));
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
  receipts_.drop(doc.id);
  if (!doc.chain.open()) {
    return;
  }
  std::vector<std::string> ids{doc.id};
  std::vector<std::string> legacy;
  for (const auto &a : doc.chain.aliases) {
    ids.push_back(a.first);
  }
  for (const LogEntry &l : doc.chain.logs) {
    journal_.close(l.name);
    journal_.close(l.pack);
    if (l.legacy) {
      legacy.push_back(l.name);
    }
  }
  for (const std::string &p : doc.chain.packs) {
    if (journal_file_kind(p) == JournalFileKind::Legacy) {
      legacy.push_back(p);
    }
  }
  // Files set aside after damage outlive the close: they may hold later edits, and only Recovery Files removes them.
  const std::vector<std::string> keep = doc.chain.retained;
  try {
    retire(doc.chain.journal, ids, legacy, "close", nullptr, keep);
  } catch (const std::exception &e) {
    if (retiring_.count(doc.chain.journal) == 0) {
      // Nothing was recorded, so nothing may go: the journal stays and is offered for recovery like any other.
      std::fprintf(stderr, "[editor-worker] closing %s kept its journal: the retirement could not be recorded: %s\n",
                   doc.id.c_str(), e.what());
      JournalCatalogEntry entry;
      entry.journal = doc.chain.journal;
      entry.ids = ids;
      catalog_[doc.id] = std::move(entry);
      doc.chain = JournalChain{};
      return;
    }
    // Fenced, but the record may not be on disk: the files stay, and a restart either finds the retirement and
    // removes them or offers the journal for recovery.
    std::fprintf(stderr, "[editor-worker] closing %s kept its journal: the retirement may not be on disk: %s\n",
                 doc.id.c_str(), e.what());
    doc.chain = JournalChain{};
    return;
  }
  const std::vector<std::string> failed = remove_journal(doc.chain.journal, legacy, keep);
  if (!failed.empty()) {
    health_.remove_failed.push_back(doc.id);
    std::fprintf(stderr, "[editor-worker] closing %s kept its journal: %s could not be removed\n", doc.id.c_str(),
                 failed.front().c_str());
  }
  doc.chain = JournalChain{};
}

}
