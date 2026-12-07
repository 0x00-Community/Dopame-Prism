#include "editor/document/kernel/kernel.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/fault.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/history_memory.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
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

Json committed_receipt(const std::string &transaction_id, std::uint64_t revision) {
  return Json{{"transaction_id", transaction_id},
              {"revision", revision},
              {"journal_id", journal_id(revision)},
              {"committed", true},
              {"partial", true}};
}

void clear_preview(Document &doc) {
  doc.preview_tx.clear();
  doc.preview_redo.clear();
}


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
  TxOutcome outcome = apply_operations(doc, ops, binaries, documents_.layer_counter(), pool_, typeset_, tx.channel.get());
  return std::move(outcome.warnings);
}

CommitJob Kernel::begin_commit(Document &doc, const TxRequest &request, const std::vector<std::uint8_t> &binary) {
  const Json &tx = *request.body;
  TxHeader header = request.header;
  check_revision(doc, header);
  persistence_.require_writable(doc);
  CommitJob job;
  job.doc = &doc;
  job.tx = &tx;
  job.binaries = binaries_for(tx["operations"], binary, job.mapped);
  admit_places(tx["operations"], job.binaries);
  job.channel = request.channel.get();
  job.preview = request.preview.get();
  job.amend = amends_top(doc, tx, header);
  job.park = job.preview && !(job.amend && doc.history[doc.cursor - 1].transaction_id == doc.preview_tx);
  job.next_layer_id = documents_.layer_counter();
  if (job.park) {
    job.parked.reserve(doc.history.size() - doc.cursor);
  }
  doc.history.reserve(doc.cursor + 1);
  if (job.preview) {
    job.preview_tx = header.transaction_id;
  }
  job.request = request_;
  // The receipt is allocated here, so it is published without anything that can fail once the record is on disk.
  job.staged = persistence_.stage_receipt(doc.id, request_, header.transaction_id);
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
  assign_content(job.outcome.state, job.affected);
  job.revision = doc.revision + 1;
  job.entry.transaction_id = job.header.transaction_id;
  job.entry.label = job.header.label;
  job.entry.origin = job.header.origin;
  job.entry.revision = job.revision;
  job.entry.after = job.outcome.state;
  job.entry.pixel_rects = std::move(job.outcome.rects);
  job.entry.mask_rects = std::move(job.outcome.mask_rects);
  job.entry.touched = std::move(job.outcome.touched);
  job.entry.precision = job.outcome.precision;
  if (job.amend) {
    // The merges allocate, so they are done before the record is written; finish_commit only moves.
    const HistoryEntry &last = doc.history[doc.cursor - 1];
    merge_precision(job.entry.precision, last.precision);
    merge_rects(job.entry.pixel_rects, last.pixel_rects);
    merge_rects(job.entry.mask_rects, last.mask_rects);
    job.entry.touched.insert(last.touched.begin(), last.touched.end());
  }
  Json record =
      persistence_.step_record(doc, "commit", job.revision, job.header.transaction_id, job.outcome.state, job.affected, job.tx, job.request);
  if (!job.entry.precision.empty()) {
    record["precision"] = precision_json(job.entry.precision);
  }
  std::vector<PrecisionNote> in_effect = precision_through(doc, job.amend ? doc.cursor - 1 : doc.cursor);
  merge_precision(in_effect, job.entry.precision);
  persistence_.add_precision_state(record, in_effect);
  std::vector<PackBlob> blobs = persistence_.collect_blobs(doc.state, job.outcome.state, job.affected, &doc.packed, job.fresh);
  job.receipt = committed_receipt(job.header.transaction_id, job.revision);
  job.receipt["amended"] = job.amend;
  job.journal = journal_id(job.revision);
  job.time_ms = record["time_ms"].get<std::int64_t>();
  (void)EDITOR_FAULT("commit.applied");
  persistence_.write(doc, blobs, record);
}

CommitReceipt Kernel::finish_commit(CommitJob &job) {
  Document &doc = *job.doc;
  HistoryEntry &entry = job.entry;
  persistence_.publish_receipt(job.staged, job.revision, job.time_ms);
  try {
    persistence_.remember(doc, job.fresh);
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
    entry.before = std::move(doc.history[doc.cursor - 1].before);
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
  documents_.raise_layer_counter(job.next_layer_id);
  if (!job.preview) {
    clear_preview(doc);
  } else {
    doc.preview_tx.swap(job.preview_tx);
    if (job.park) {
      doc.preview_redo.swap(job.parked);
    }
  }
  (void)EDITOR_FAULT("commit.published");
  const std::size_t trimmed = history_.trim(doc, doc.cursor, doc.cursor - 1);
  persistence_.checkpoint_quietly(doc);
  return CommitReceipt{std::move(job.header.transaction_id), job.amend, trimmed, job.revision, std::move(job.journal)};
}

StepReceipt Kernel::step_history(Document &doc, std::int64_t expected, bool forward) {
  if (expected < 0 || static_cast<std::uint64_t>(expected) != doc.revision) {
    fail(StatusCode::RevisionConflict,
         "expected_revision " + std::to_string(expected) + " but document is at " + std::to_string(doc.revision));
  }
  if (forward ? doc.cursor >= doc.history.size() : doc.cursor == 0) {
    fail(StatusCode::InvalidArgument, forward ? "nothing to redo" : "nothing to undo");
  }
  persistence_.require_writable(doc);
  HistoryEntry &entry = doc.history[forward ? doc.cursor : doc.cursor - 1];
  DocState target = forward ? entry.after : entry.before;
  Affected affected = diff_states(doc.state, target, entry.pixel_rects, entry.mask_rects, entry.touched);
  std::uint64_t clock = assign_generations(target, affected, doc.generation_clock);
  std::uint64_t revision = doc.revision + 1;
  Json record =
      persistence_.step_record(doc, forward ? "redo" : "undo", revision, entry.transaction_id, target, affected, nullptr, request_);
  persistence_.add_precision_state(record, precision_through(doc, forward ? doc.cursor + 1 : doc.cursor - 1));
  std::string transaction_id = entry.transaction_id;
  std::string journal = journal_id(revision);
  Json receipt = committed_receipt(transaction_id, revision);
  const std::int64_t time = record["time_ms"].get<std::int64_t>();
  StagedReceipt staged = persistence_.stage_receipt(doc.id, request_, transaction_id);
  persistence_.persist(doc, doc.state, target, affected);
  persistence_.append(doc, record);
  persistence_.publish_receipt(staged, revision, time);
  doc.state = std::move(target);
  doc.cursor = forward ? doc.cursor + 1 : doc.cursor - 1;
  doc.revision = revision;
  doc.generation_clock = clock;
  (void)EDITOR_FAULT("commit.published");
  persistence_.checkpoint_quietly(doc);
  return StepReceipt{std::move(transaction_id), revision, std::move(journal), std::move(affected), std::move(receipt)};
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

HistoryPurge Kernel::purge_history(Document &doc) {
  HistoryPurge purge = history_.purge(doc);
  persistence_.checkpoint(doc);
  return purge;
}

}
