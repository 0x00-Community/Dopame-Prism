#include "editor/operators/segment/find_photos.hpp"

#include "editor/base/color_math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

namespace editor {

namespace {

struct Pt {
  double x;
  double y;
};

double cross(const Pt &o, const Pt &a, const Pt &b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }

std::vector<Pt> hull(std::vector<Pt> pts) {
  std::sort(pts.begin(), pts.end(), [](const Pt &a, const Pt &b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
  pts.erase(std::unique(pts.begin(), pts.end(), [](const Pt &a, const Pt &b) { return a.x == b.x && a.y == b.y; }), pts.end());
  if (pts.size() < 3) {
    return pts;
  }
  std::vector<Pt> h(pts.size() * 2);
  std::size_t k = 0;
  for (const Pt &p : pts) {
    while (k >= 2 && cross(h[k - 2], h[k - 1], p) <= 0) {
      --k;
    }
    h[k++] = p;
  }
  for (std::size_t i = pts.size() - 1, t = k + 1; i > 0; --i) {
    const Pt &p = pts[i - 1];
    while (k >= t && cross(h[k - 2], h[k - 1], p) <= 0) {
      --k;
    }
    h[k++] = p;
  }
  h.resize(k - 1);
  return h;
}

FoundPhoto min_rect(const std::vector<Pt> &h) {
  FoundPhoto best;
  double best_area = -1;
  for (std::size_t i = 0; i < h.size(); ++i) {
    const Pt &a = h[i];
    const Pt &b = h[(i + 1) % h.size()];
    const double len = std::hypot(b.x - a.x, b.y - a.y);
    if (len <= 0) {
      continue;
    }
    const double ux = (b.x - a.x) / len;
    const double uy = (b.y - a.y) / len;
    double u0 = 1e300, u1 = -1e300, v0 = 1e300, v1 = -1e300;
    for (const Pt &p : h) {
      const double u = p.x * ux + p.y * uy;
      const double v = -p.x * uy + p.y * ux;
      u0 = std::min(u0, u);
      u1 = std::max(u1, u);
      v0 = std::min(v0, v);
      v1 = std::max(v1, v);
    }
    const double area = (u1 - u0) * (v1 - v0);
    if (best_area < 0 || area < best_area) {
      best_area = area;
      const double cu = (u0 + u1) / 2;
      const double cv = (v0 + v1) / 2;
      best.cx = cu * ux - cv * uy;
      best.cy = cu * uy + cv * ux;
      best.width = u1 - u0;
      best.height = v1 - v0;
      best.angle = std::atan2(uy, ux) * 180.0 / kPi;
    }
  }
  while (best.angle > 45) {
    best.angle -= 90;
    std::swap(best.width, best.height);
  }
  while (best.angle <= -45) {
    best.angle += 90;
    std::swap(best.width, best.height);
  }
  return best;
}

}

std::vector<FoundPhoto> find_photos(const std::uint8_t *rgba, int width, int height, int threshold) {
  const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  std::array<std::vector<int>, 3> border;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      if (x > 1 && y > 1 && x < width - 2 && y < height - 2) {
        continue;
      }
      const std::uint8_t *p = rgba + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
      for (int c = 0; c < 3; ++c) {
        border[static_cast<std::size_t>(c)].push_back(p[3] == 0 ? 255 : p[c]);
      }
    }
  }
  std::array<int, 3> bg{255, 255, 255};
  for (int c = 0; c < 3; ++c) {
    std::vector<int> &v = border[static_cast<std::size_t>(c)];
    if (!v.empty()) {
      std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
      bg[static_cast<std::size_t>(c)] = v[v.size() / 2];
    }
  }
  std::vector<std::uint8_t> mask(n, 0);
  for (std::size_t i = 0; i < n; ++i) {
    const std::uint8_t *p = rgba + i * 4;
    if (p[3] < 128) {
      continue;
    }
    int d = 0;
    for (int c = 0; c < 3; ++c) {
      d = std::max(d, std::abs(static_cast<int>(p[c]) - bg[static_cast<std::size_t>(c)]));
    }
    mask[i] = d > threshold ? 1 : 0;
  }
  std::vector<int> label(n, 0);
  std::vector<FoundPhoto> out;
  const std::size_t min_area = std::max<std::size_t>(64, n / 400);
  std::vector<std::size_t> stack;
  std::vector<std::size_t> members;
  int next = 0;
  for (std::size_t start = 0; start < n; ++start) {
    if (!mask[start] || label[start]) {
      continue;
    }
    ++next;
    members.clear();
    stack.push_back(start);
    label[start] = next;
    while (!stack.empty()) {
      const std::size_t i = stack.back();
      stack.pop_back();
      members.push_back(i);
      const int x = static_cast<int>(i % static_cast<std::size_t>(width));
      const int y = static_cast<int>(i / static_cast<std::size_t>(width));
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          const int nx = x + dx;
          const int ny = y + dy;
          if ((dx == 0 && dy == 0) || nx < 0 || ny < 0 || nx >= width || ny >= height) {
            continue;
          }
          const std::size_t j = static_cast<std::size_t>(ny) * static_cast<std::size_t>(width) + static_cast<std::size_t>(nx);
          if (mask[j] && !label[j]) {
            label[j] = next;
            stack.push_back(j);
          }
        }
      }
    }
    if (members.size() < min_area) {
      continue;
    }
    std::vector<Pt> edge;
    for (std::size_t i : members) {
      const int x = static_cast<int>(i % static_cast<std::size_t>(width));
      const int y = static_cast<int>(i / static_cast<std::size_t>(width));
      const bool inner = x > 0 && y > 0 && x < width - 1 && y < height - 1 && label[i - 1] == next && label[i + 1] == next &&
                         label[i - static_cast<std::size_t>(width)] == next && label[i + static_cast<std::size_t>(width)] == next;
      if (inner) {
        continue;
      }
      edge.push_back({static_cast<double>(x), static_cast<double>(y)});
      edge.push_back({x + 1.0, static_cast<double>(y)});
      edge.push_back({static_cast<double>(x), y + 1.0});
      edge.push_back({x + 1.0, y + 1.0});
    }
    const std::vector<Pt> h = hull(std::move(edge));
    if (h.size() < 3) {
      continue;
    }
    FoundPhoto f = min_rect(h);
    if (f.width * f.height < static_cast<double>(min_area)) {
      continue;
    }
    out.push_back(f);
  }
  std::sort(out.begin(), out.end(), [](const FoundPhoto &a, const FoundPhoto &b) {
    const double band = std::min(a.height, b.height) / 2;
    if (std::abs(a.cy - b.cy) > band) {
      return a.cy < b.cy;
    }
    return a.cx < b.cx;
  });
  return out;
}

}
