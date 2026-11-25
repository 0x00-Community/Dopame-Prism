#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace editor {

using Rgba8 = std::array<std::uint8_t, 4>;

struct IRect {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;

  bool empty() const { return w <= 0 || h <= 0; }
  int right() const { return x + w; }
  int bottom() const { return y + h; }
};

inline bool operator==(const IRect &a, const IRect &b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

inline bool operator!=(const IRect &a, const IRect &b) { return !(a == b); }

inline IRect intersect(const IRect &a, const IRect &b) {
  if (a.empty() || b.empty()) {
    return {};
  }
  int x0 = std::max(a.x, b.x);
  int y0 = std::max(a.y, b.y);
  int x1 = std::min(a.right(), b.right());
  int y1 = std::min(a.bottom(), b.bottom());
  if (x1 <= x0 || y1 <= y0) {
    return {};
  }
  return {x0, y0, x1 - x0, y1 - y0};
}

inline IRect unite(const IRect &a, const IRect &b) {
  if (a.empty()) {
    return b.empty() ? IRect{} : b;
  }
  if (b.empty()) {
    return a;
  }
  int x0 = std::min(a.x, b.x);
  int y0 = std::min(a.y, b.y);
  int x1 = std::max(a.right(), b.right());
  int y1 = std::max(a.bottom(), b.bottom());
  return {x0, y0, x1 - x0, y1 - y0};
}

inline IRect clip_rect64(std::int64_t x, std::int64_t y, std::int64_t w, std::int64_t h, const IRect &canvas) {
  if (w <= 0 || h <= 0) {
    return {};
  }
  std::int64_t x0 = std::max<std::int64_t>(x, canvas.x);
  std::int64_t y0 = std::max<std::int64_t>(y, canvas.y);
  std::int64_t x1 = std::min<std::int64_t>(x + w, canvas.right());
  std::int64_t y1 = std::min<std::int64_t>(y + h, canvas.bottom());
  if (x1 <= x0 || y1 <= y0) {
    return {};
  }
  return {static_cast<int>(x0), static_cast<int>(y0), static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
}

inline IRect level_canvas(int width, int height, int level) {
  const int n = 1 << level;
  return {0, 0, (width + n - 1) / n, (height + n - 1) / n};
}

inline IRect expand(const IRect &r, int by) {
  if (r.empty()) {
    return {};
  }
  return {r.x - by, r.y - by, r.w + 2 * by, r.h + 2 * by};
}

}
