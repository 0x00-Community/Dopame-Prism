#include "editor/document/kernel.hpp"

#include "editor/assets/image_codec.hpp"
#include "editor/assets/png_codec.hpp"
#include "editor/assets/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd_document.hpp"
#include "editor/host/frame.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/raster_ops.hpp"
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

bool amends_top(const Document &doc, const Json &tx, const HistoryEntry &entry) {
  auto it = tx.find("amend");
  if (doc.cursor == 0 || it == tx.end()) {
    return false;
  }
  const HistoryEntry &top = doc.history[doc.cursor - 1];
  if (it->is_string()) {
    return top.transaction_id == it->get_ref<const std::string &>();
  }
  return it->is_boolean() && it->get<bool>() && top.label == entry.label && top.origin == entry.origin;
}

void clear_preview(Document &doc) {
  doc.preview_tx.clear();
  doc.preview_redo.clear();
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
  TxOutcome outcome = apply_operations(doc, ops, binaries, next_layer_id_, pool_, parse_tx_channel(tx));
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
  TxOutcome outcome = apply_operations(doc, ops, binaries, next_layer_id_, pool_, parse_tx_channel(tx));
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
  const bool preview = get_bool_or(tx, "preview", false);
  const bool amend = amends_top(doc, tx, entry);
  const bool park = preview && !(amend && doc.history[doc.cursor - 1].transaction_id == doc.preview_tx);
  std::vector<HistoryEntry> parked;
  if (park) {
    parked.reserve(doc.history.size() - doc.cursor);
  }
  std::string preview_tx = preview ? entry.transaction_id : std::string();
  doc.history.reserve(doc.cursor + 1);
  persist(doc, doc.state, outcome.state, affected);
  journal_.append(doc.id, dump_line(record));

  static_assert(std::is_nothrow_move_assignable<DocState>::value, "commit must not throw after the journal append");
  static_assert(std::is_nothrow_move_constructible<HistoryEntry>::value,
                "commit must not throw after the journal append");
  if (park) {
    std::move(doc.history.begin() + static_cast<std::ptrdiff_t>(doc.cursor), doc.history.end(),
              std::back_inserter(parked));
  }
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
  std::size_t trimmed = 0;
  if (history_limit_ > 0 && doc.history.size() > history_limit_) {
    trimmed = doc.history.size() - history_limit_;
    doc.history.erase(doc.history.begin(), doc.history.begin() + static_cast<std::ptrdiff_t>(trimmed));
    doc.cursor -= trimmed;
  }
  doc.state = std::move(outcome.state);
  doc.revision = revision;
  doc.generation_clock = clock;
  if (!preview) {
    clear_preview(doc);
  } else {
    doc.preview_tx.swap(preview_tx);
    if (park) {
      doc.preview_redo.swap(parked);
    }
  }

  checkpoint_quietly(doc);
  Json receipt{{"transaction_id", header.transaction_id},
               {"amended", amend},
               {"history_trimmed", trimmed},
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

Reply Kernel::undo(const Json &payload) {
  Reply reply = step_history(payload, false);
  clear_preview(document_for(payload));
  return reply;
}

Reply Kernel::redo(const Json &payload) {
  Reply reply = step_history(payload, true);
  clear_preview(document_for(payload));
  return reply;
}

Reply Kernel::drop_preview(const Json &payload) {
  Document &doc = document_for(payload);
  const std::string tx = get_string(payload, "transaction_id");
  if (doc.preview_tx.empty() || doc.preview_tx != tx || doc.cursor == 0 ||
      doc.history[doc.cursor - 1].transaction_id != tx) {
    fail(StatusCode::InvalidArgument, "transaction " + tx + " is not the preview on top of the history");
  }
  doc.history.reserve(doc.cursor - 1 + doc.preview_redo.size());
  Reply reply = step_history(payload, false);
  doc.history.resize(doc.cursor);
  std::move(doc.preview_redo.begin(), doc.preview_redo.end(), std::back_inserter(doc.history));
  clear_preview(doc);
  return reply;
}

Reply Kernel::keep_preview(const Json &payload) {
  Document &doc = document_for(payload);
  const bool kept = !doc.preview_tx.empty() && doc.preview_tx == get_string(payload, "transaction_id");
  if (kept) {
    clear_preview(doc);
  }
  return {Json{{"kept", kept}}, {}};
}

Reply Kernel::history(const Json &payload) {
  Document &doc = document_for(payload);
  auto entry_json = [](const HistoryEntry &e) {
    return Json{{"transaction_id", e.transaction_id}, {"label", e.label}, {"revision", e.revision}, {"origin", e.origin}};
  };
  Json entries = Json::array();
  for (const HistoryEntry &e : doc.history) {
    entries.push_back(entry_json(e));
  }
  Json snapshots = Json::array();
  for (std::size_t i = 0; i < doc.snapshots.size(); ++i) {
    snapshots.push_back(Json{{"index", i}, {"name", doc.snapshots[i].first}});
  }
  Json out{{"entries", std::move(entries)}, {"cursor", doc.cursor}, {"snapshots", std::move(snapshots)}};
  if (!doc.preview_tx.empty() && doc.cursor > 0 && doc.history[doc.cursor - 1].transaction_id == doc.preview_tx) {
    Json parked = Json::array();
    for (const HistoryEntry &e : doc.preview_redo) {
      parked.push_back(entry_json(e));
    }
    out["preview"] = Json{{"transaction_id", doc.preview_tx}, {"parked", std::move(parked)}};
  }
  return {std::move(out), {}};
}

Reply Kernel::history_configure(const Json &payload) {
  history_limit_ = static_cast<std::size_t>(get_int_in(payload, "limit", 1, 1000));
  for (auto &kv : docs_) {
    Document &doc = *kv.second;
    if (doc.history.size() > history_limit_ && doc.preview_tx.empty()) {
      const std::size_t drop = std::min(doc.history.size() - history_limit_, doc.cursor);
      doc.history.erase(doc.history.begin(), doc.history.begin() + static_cast<std::ptrdiff_t>(drop));
      doc.cursor -= drop;
    }
  }
  return {Json{{"limit", history_limit_}}, {}};
}

Reply Kernel::history_purge(const Json &payload) {
  Document &doc = document_for(payload);
  if (!doc.preview_tx.empty()) {
    fail(StatusCode::InvalidArgument, "finish or cancel the open preview before purging the history");
  }
  const std::size_t purged = doc.history.size();
  std::vector<HistoryEntry>().swap(doc.history);
  doc.cursor = 0;
  std::vector<HistoryEntry>().swap(doc.preview_redo);
  checkpoint(doc);
  return {Json{{"purged", purged}}, {}};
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
