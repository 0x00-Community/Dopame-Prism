#pragma once

#include "editor/base/geometry.hpp"

#include <cstddef>
#include <cstdint>

namespace editor {

class ThreadPool;

constexpr int kEdgeHalo = 2;
constexpr std::uint8_t kEdgeNoRidge = 0x80;

IRect edge_source_rect(const IRect &area, const IRect &canvas);
void edge_features(const std::uint8_t *rgba, const IRect &source, const IRect &area, std::uint8_t *out,
                   ThreadPool &pool);

}
