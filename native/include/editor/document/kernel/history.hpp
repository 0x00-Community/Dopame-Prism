#pragma once

#include "editor/base/memory.hpp"
#include "editor/base/parsed.hpp"
#include "editor/document/document.hpp"
#include "editor/document/kernel/document_table.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace editor {

struct MemoryProbe {
  std::uint64_t physical = physical_memory();
  std::uint64_t (*footprint)() = process_footprint;
};

struct HistoryMemory {
  std::uint64_t history_bytes = 0;
  std::uint64_t budget_bytes = 0;
  const char *budget_from = "";
  std::uint64_t snapshot_bytes = 0;
  std::uint64_t document_bytes = 0;
  std::uint64_t physical_bytes = 0;
};

struct HistorySettings {
  std::optional<std::size_t> limit;
  std::optional<std::uint64_t> budget;
  std::optional<HistorySource> source;
};

struct HistoryLimits {
  std::size_t limit = 0;
  std::uint64_t budget_bytes = 0;
  std::uint64_t automatic_budget_bytes = 0;
};

struct HistoryPurge {
  std::size_t purged = 0;
  std::uint64_t freed_bytes = 0;
};

class History {
public:
  explicit History(const MemoryProbe &memory) : memory_(memory) {}

  std::uint64_t budget(const Document &doc) const;
  HistoryMemory memory(const Document &doc) const;
  std::size_t trim(Document &doc, std::size_t cap_max, std::size_t byte_max);
  void take_snapshot(Document &doc, const Parsed<std::string> &name);
  HistoryLimits configure(DocumentTable &documents, Document *target, const HistorySettings &settings);
  HistoryPurge purge(Document &doc);

private:
  std::size_t keep_source(Document &doc, std::size_t drop);

  const MemoryProbe &memory_;
  std::size_t limit_ = 50;
  std::uint64_t budget_ = 0;
};

}
