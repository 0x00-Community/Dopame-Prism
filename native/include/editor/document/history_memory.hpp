#pragma once

#include "editor/document/document.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

struct HistoryBytes {
  std::uint64_t document = 0;
  std::uint64_t snapshots = 0;
  std::uint64_t parked = 0;
  std::vector<std::uint64_t> entries;

  std::uint64_t history() const;
  std::uint64_t freed_by(std::size_t drop) const;
};

HistoryBytes measure_history(const Document &doc);
std::size_t drop_for_budget(const HistoryBytes &bytes, std::uint64_t budget);
std::uint64_t default_history_budget(std::uint64_t physical);

}
