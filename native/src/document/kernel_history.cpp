#include "editor/kernel.hpp"

#include "editor/args.hpp"
#include "editor/frame.hpp"
#include "editor/image_codec.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"
#include "editor/png_codec.hpp"
#include "editor/psd_codec.hpp"
#include "editor/psd_document.hpp"
#include "editor/raster_ops.hpp"
#include "editor/sha256.hpp"
#include "editor/thread_pool.hpp"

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
  record["nodes"] = nodes_json(target);
  return record;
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
  const Json record = step_record(doc, "commit", revision, header.transaction_id, outcome.state, affected, &tx);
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
  const Json record =
      step_record(doc, forward ? "redo" : "undo", revision, entry.transaction_id, target, affected, nullptr);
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
  Json snapshots = Json::array();
  for (std::size_t i = 0; i < doc.snapshots.size(); ++i) {
    snapshots.push_back(Json{{"index", i}, {"name", doc.snapshots[i].first}});
  }
  return {Json{{"entries", std::move(entries)}, {"cursor", doc.cursor}, {"snapshots", std::move(snapshots)}}, {}};
}

Reply Kernel::history_snapshot(const Json &payload) {
  Document &doc = document_for(payload);
  if (doc.snapshots.size() >= 64) {
    fail(StatusCode::OutOfBudget, "a document keeps at most 64 snapshots");
  }
  std::string name = get_string_or(payload, "name", "");
  if (name.empty()) {
    name = "Snapshot " + std::to_string(doc.snapshots.size() + 1);
  }
  doc.snapshots.emplace_back(std::move(name), doc.state);
  return history(payload);
}

}
