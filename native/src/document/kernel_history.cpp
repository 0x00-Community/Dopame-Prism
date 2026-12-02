#include "editor/document/kernel.hpp"

#include "editor/assets/image_codec.hpp"
#include "editor/assets/png_codec.hpp"
#include "editor/assets/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args.hpp"
#include "editor/document/history_memory.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd_document.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/scheduler/interrupt.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iterator>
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

bool amends_top(const Document &doc, const Json &tx, const TxHeader &header) {
  auto it = tx.find("amend");
  if (doc.cursor == 0 || it == tx.end()) {
    return false;
  }
  const HistoryEntry &top = doc.history[doc.cursor - 1];
  if (it->is_string()) {
    return top.transaction_id == it->get_ref<const std::string &>();
  }
  return it->is_boolean() && it->get<bool>() && top.label == header.label && top.origin == header.origin;
}

void clear_preview(Document &doc) {
  doc.preview_tx.clear();
  doc.preview_redo.clear();
}

constexpr std::size_t kMaxSnapshots = 64;
constexpr const char *kSourceSnapshotName = "History Brush Source";

}

Json Kernel::step_record(const Document &doc, const char *kind, std::uint64_t revision,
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

void Kernel::check_revision(const Document &doc, const TxHeader &header) const {
  if (header.expected_revision != doc.revision) {
    fail(StatusCode::RevisionConflict, "expected_revision " + std::to_string(header.expected_revision) +
                                           " but document is at " + std::to_string(doc.revision));
  }
}

std::vector<std::string> Kernel::validate(Document &doc, const TxRequest &tx, const std::vector<std::uint8_t> &binary) {
  check_revision(doc, tx.header);
  const Json &ops = (*tx.body)["operations"];
  MappedFile mapped;
  std::vector<BinarySlice> binaries = binaries_for(ops, binary, mapped);
  admit_places(ops, binaries);
  TxOutcome outcome = apply_operations(doc, ops, binaries, next_layer_id_, pool_, typeset_, tx.channel.get());
  return std::move(outcome.warnings);
}

CommitJob Kernel::begin_commit(Document &doc, const TxRequest &request, const std::vector<std::uint8_t> &binary) {
  const Json &tx = *request.body;
  TxHeader header = request.header;
  check_revision(doc, header);
  CommitJob job;
  job.doc = &doc;
  job.tx = &tx;
  job.binaries = binaries_for(tx["operations"], binary, job.mapped);
  admit_places(tx["operations"], job.binaries);
  job.channel = request.channel.get();
  job.preview = request.preview.get();
  job.amend = amends_top(doc, tx, header);
  job.park = job.preview && !(job.amend && doc.history[doc.cursor - 1].transaction_id == doc.preview_tx);
  job.next_layer_id = next_layer_id_;
  if (job.park) {
    job.parked.reserve(doc.history.size() - doc.cursor);
  }
  doc.history.reserve(doc.cursor + 1);
  if (job.preview) {
    job.preview_tx = header.transaction_id;
  }
  job.header = std::move(header);
  return job;
}

void Kernel::run_commit(CommitJob &job, Interrupt *interrupt) {
  const Document &doc = *job.doc;
  {
    InterruptScope scope(interrupt);
    job.outcome =
        apply_operations(doc, (*job.tx)["operations"], job.binaries, job.next_layer_id, pool_, typeset_, job.channel);
    Interrupt::check();
  }
  job.affected =
      diff_states(doc.state, job.outcome.state, job.outcome.rects, job.outcome.mask_rects, job.outcome.touched);
  job.clock = doc.generation_clock;
  job.clock = assign_generations(job.outcome.state, job.affected, job.clock);
  job.revision = doc.revision + 1;
  job.entry.transaction_id = job.header.transaction_id;
  job.entry.label = job.header.label;
  job.entry.origin = job.header.origin;
  job.entry.revision = job.revision;
  job.entry.after = job.outcome.state;
  job.entry.pixel_rects = std::move(job.outcome.rects);
  job.entry.mask_rects = std::move(job.outcome.mask_rects);
  job.entry.touched = std::move(job.outcome.touched);
  const Json record =
      step_record(doc, "commit", job.revision, job.header.transaction_id, job.outcome.state, job.affected, job.tx);
  std::vector<PackBlob> blobs = collect_blobs(doc.state, job.outcome.state, job.affected, &doc.packed, job.fresh);
  journal_.store(doc.id, blobs);
  journal_.append(doc.id, dump_line(record));
}

CommitReceipt Kernel::finish_commit(CommitJob &job) {
  Document &doc = *job.doc;
  HistoryEntry &entry = job.entry;
  try {
    for (std::string &hex : job.fresh) {
      doc.packed.insert(std::move(hex));
    }
  } catch (...) {
  }
  static_assert(std::is_nothrow_move_assignable<DocState>::value, "commit must not throw after the journal append");
  static_assert(std::is_nothrow_move_constructible<HistoryEntry>::value,
                "commit must not throw after the journal append");
  if (job.park) {
    std::move(doc.history.begin() + static_cast<std::ptrdiff_t>(doc.cursor), doc.history.end(),
              std::back_inserter(job.parked));
  }
  if (job.amend) {
    HistoryEntry &last = doc.history[doc.cursor - 1];
    merge_rects(entry.pixel_rects, last.pixel_rects);
    merge_rects(entry.mask_rects, last.mask_rects);
    entry.touched.insert(last.touched.begin(), last.touched.end());
    entry.before = std::move(last.before);
    doc.history.resize(doc.cursor - 1);
  } else {
    entry.before = std::move(doc.state);
    if (!job.park && doc.source.set && !doc.source.snapshot && doc.source.index > doc.cursor) {
      doc.source.index = 0;
    }
    doc.history.resize(doc.cursor);
  }
  doc.history.push_back(std::move(entry));
  doc.cursor = doc.history.size();
  doc.state = std::move(job.outcome.state);
  doc.revision = job.revision;
  doc.generation_clock = job.clock;
  next_layer_id_ = std::max(next_layer_id_, job.next_layer_id);
  if (!job.preview) {
    clear_preview(doc);
  } else {
    doc.preview_tx.swap(job.preview_tx);
    if (job.park) {
      doc.preview_redo.swap(job.parked);
    }
  }
  const std::size_t trimmed = trim_history(doc, doc.cursor, doc.cursor - 1);

  checkpoint_quietly(doc);
  return CommitReceipt{job.header.transaction_id, job.amend, trimmed, job.revision, journal_id(job.revision)};
}

StepReceipt Kernel::step_history(Document &doc, std::int64_t expected, bool forward) {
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
  const Json record =
      step_record(doc, forward ? "redo" : "undo", revision, entry.transaction_id, target, affected, nullptr);
  persist(doc, doc.state, target, affected);
  journal_.append(doc.id, dump_line(record));
  doc.state = std::move(target);
  doc.cursor = forward ? doc.cursor + 1 : doc.cursor - 1;
  doc.revision = revision;
  doc.generation_clock = clock;
  checkpoint_quietly(doc);
  return StepReceipt{entry.transaction_id, revision, journal_id(revision), std::move(affected)};
}

StepReceipt Kernel::undo(Document &doc, std::int64_t expected) {
  StepReceipt step = step_history(doc, expected, false);
  clear_preview(doc);
  return step;
}

StepReceipt Kernel::redo(Document &doc, std::int64_t expected) {
  StepReceipt step = step_history(doc, expected, true);
  clear_preview(doc);
  return step;
}

StepReceipt Kernel::drop_preview(Document &doc, const std::string &tx, const Parsed<std::int64_t> &expected) {
  if (doc.preview_tx.empty() || doc.preview_tx != tx || doc.cursor == 0 ||
      doc.history[doc.cursor - 1].transaction_id != tx) {
    fail(StatusCode::InvalidArgument, "transaction " + tx + " is not the preview on top of the history");
  }
  doc.history.reserve(doc.cursor - 1 + doc.preview_redo.size());
  StepReceipt step = step_history(doc, expected.get(), false);
  doc.history.resize(doc.cursor);
  std::move(doc.preview_redo.begin(), doc.preview_redo.end(), std::back_inserter(doc.history));
  clear_preview(doc);
  return step;
}

bool Kernel::keep_preview(Document &doc, const Parsed<std::string> &transaction_id) {
  const bool kept = !doc.preview_tx.empty() && doc.preview_tx == transaction_id.get();
  if (kept) {
    clear_preview(doc);
  }
  return kept;
}

HistoryLimits Kernel::configure_history(Document *target, const HistorySettings &settings) {
  const std::size_t next_limit = settings.limit ? *settings.limit : history_limit_;
  const bool budget = settings.budget.has_value();
  const std::uint64_t next_budget = budget ? *settings.budget : 0;
  history_limit_ = next_limit;
  if (budget && target) {
    target->history_budget = next_budget;
  } else if (budget) {
    history_budget_ = next_budget;
  }
  if (settings.source) {
    target->source = *settings.source;
  }
  for (auto &kv : docs_) {
    Document &doc = *kv.second;
    if (doc.preview_tx.empty() && (!target || target == &doc)) {
      trim_history(doc, doc.cursor, doc.cursor > 0 ? doc.cursor - 1 : 0);
    }
  }
  return HistoryLimits{history_limit_, history_budget_, default_history_budget(physical_)};
}

HistoryPurge Kernel::purge_history(Document &doc) {
  if (!doc.preview_tx.empty()) {
    fail(StatusCode::InvalidArgument, "finish or cancel the open preview before purging the history");
  }
  const HistoryBytes before = measure_history(doc);
  const std::size_t purged = doc.history.size();
  if (doc.source.set && !doc.source.snapshot) {
    if (doc.source.index < doc.cursor) {
      keep_source(doc, doc.cursor);
    }
    if (!doc.source.snapshot) {
      doc.source.index = 0;
    }
  }
  std::vector<HistoryEntry>().swap(doc.history);
  doc.cursor = 0;
  std::vector<HistoryEntry>().swap(doc.preview_redo);
  const HistoryBytes after = measure_history(doc);
  const std::uint64_t held = before.document + before.snapshots + before.history();
  const std::uint64_t kept = after.document + after.snapshots + after.history();
  checkpoint(doc);
  return HistoryPurge{purged, held > kept ? held - kept : 0};
}

void Kernel::take_snapshot(Document &doc, const Parsed<std::string> &requested) {
  if (doc.snapshots.size() >= kMaxSnapshots) {
    fail(StatusCode::OutOfBudget, "a document keeps at most 64 snapshots");
  }
  std::string name = requested.get();
  if (name.empty()) {
    name = "Snapshot " + std::to_string(doc.snapshots.size() + 1);
  }
  doc.snapshots.emplace_back(std::move(name), doc.state);
}

std::uint64_t Kernel::history_budget(const Document &doc) const {
  if (doc.history_budget > 0) {
    return doc.history_budget;
  }
  return history_budget_ > 0 ? history_budget_ : default_history_budget(physical_);
}

std::size_t Kernel::keep_source(Document &doc, std::size_t drop) {
  if (!doc.source.set || doc.source.snapshot || doc.source.index >= drop) {
    return drop;
  }
  if (doc.snapshots.size() >= kMaxSnapshots) {
    return doc.source.index;
  }
  try {
    doc.snapshots.emplace_back(kSourceSnapshotName, history_state(doc, static_cast<std::int64_t>(doc.source.index)));
  } catch (const std::exception &) {
    return doc.source.index;
  }
  doc.source = HistorySource{true, true, doc.snapshots.size() - 1};
  return drop;
}

std::size_t Kernel::trim_history(Document &doc, std::size_t cap_max, std::size_t byte_max) {
  std::size_t drop = 0;
  if (history_limit_ > 0 && doc.history.size() > history_limit_) {
    drop = std::min(doc.history.size() - history_limit_, cap_max);
  }
  try {
    if (byte_max > drop) {
      drop = std::max(drop, std::min(drop_for_budget(measure_history(doc), history_budget(doc)), byte_max));
    }
  } catch (const std::bad_alloc &) {
  }
  drop = keep_source(doc, drop);
  if (drop == 0) {
    return 0;
  }
  doc.history.erase(doc.history.begin(), doc.history.begin() + static_cast<std::ptrdiff_t>(drop));
  doc.cursor -= drop;
  if (doc.source.set && !doc.source.snapshot) {
    doc.source.index -= drop;
  }
  return drop;
}

HistoryMemory Kernel::history_memory(const Document &doc) const {
  const HistoryBytes bytes = measure_history(doc);
  const char *from = doc.history_budget > 0 ? "document" : history_budget_ > 0 ? "preferences" : "automatic";
  return HistoryMemory{bytes.history(), history_budget(doc), from, bytes.snapshots, bytes.document, physical_};
}

}
