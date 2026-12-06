#include "editor/document/kernel/history.hpp"

#include "editor/base/status.hpp"
#include "editor/document/history_memory.hpp"

#include <algorithm>
#include <exception>
#include <new>

namespace editor {

namespace {

constexpr std::size_t kMaxSnapshots = 64;
constexpr const char *kSourceSnapshotName = "History Brush Source";

}

HistoryLimits History::configure(DocumentTable &documents, Document *target, const HistorySettings &settings) {
  const std::size_t next_limit = settings.limit ? *settings.limit : limit_;
  const bool budget = settings.budget.has_value();
  const std::uint64_t next_budget = budget ? *settings.budget : 0;
  limit_ = next_limit;
  if (budget && target) {
    target->history_budget = next_budget;
  } else if (budget) {
    budget_ = next_budget;
  }
  if (settings.source) {
    target->source = *settings.source;
  }
  documents.for_each([&](Document &doc) {
    if (doc.preview_tx.empty() && (!target || target == &doc)) {
      trim(doc, doc.cursor, doc.cursor > 0 ? doc.cursor - 1 : 0);
    }
  });
  return HistoryLimits{limit_, budget_, default_history_budget(memory_.physical)};
}

void History::take_snapshot(Document &doc, const Parsed<std::string> &requested) {
  if (doc.snapshots.size() >= kMaxSnapshots) {
    fail(StatusCode::OutOfBudget, "a document keeps at most 64 snapshots");
  }
  std::string name = requested.get();
  if (name.empty()) {
    name = "Snapshot " + std::to_string(doc.snapshots.size() + 1);
  }
  doc.snapshots.emplace_back(std::move(name), doc.state);
}

std::uint64_t History::budget(const Document &doc) const {
  if (doc.history_budget > 0) {
    return doc.history_budget;
  }
  return budget_ > 0 ? budget_ : default_history_budget(memory_.physical);
}

std::size_t History::keep_source(Document &doc, std::size_t drop) {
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

std::size_t History::trim(Document &doc, std::size_t cap_max, std::size_t byte_max) {
  std::size_t drop = 0;
  if (limit_ > 0 && doc.history.size() > limit_) {
    drop = std::min(doc.history.size() - limit_, cap_max);
  }
  try {
    if (byte_max > drop) {
      drop = std::max(drop, std::min(drop_for_budget(measure_history(doc), budget(doc)), byte_max));
    }
  } catch (const std::bad_alloc &) {
  }
  drop = keep_source(doc, drop);
  if (drop == 0) {
    return 0;
  }
  try {
    for (std::size_t i = 0; i < drop; ++i) {
      merge_precision(doc.base_precision, doc.history[i].precision);
    }
  } catch (const std::bad_alloc &) {
  }
  doc.history.erase(doc.history.begin(), doc.history.begin() + static_cast<std::ptrdiff_t>(drop));
  doc.cursor -= drop;
  if (doc.source.set && !doc.source.snapshot) {
    doc.source.index -= drop;
  }
  return drop;
}

HistoryMemory History::memory(const Document &doc) const {
  const HistoryBytes bytes = measure_history(doc);
  const char *from = doc.history_budget > 0 ? "document" : budget_ > 0 ? "preferences" : "automatic";
  return HistoryMemory{bytes.history(), budget(doc), from, bytes.snapshots, bytes.document, memory_.physical};
}

HistoryPurge History::purge(Document &doc) {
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
  doc.base_precision = precision_through(doc, doc.cursor);
  std::vector<HistoryEntry>().swap(doc.history);
  doc.cursor = 0;
  std::vector<HistoryEntry>().swap(doc.preview_redo);
  const HistoryBytes after = measure_history(doc);
  const std::uint64_t held = before.document + before.snapshots + before.history();
  const std::uint64_t kept = after.document + after.snapshots + after.history();
  return HistoryPurge{purged, held > kept ? held - kept : 0};
}

}
