#include "editor/selection_modify.hpp"

#include "editor/layer_mask.hpp"
#include "editor/layer_style.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace editor {

namespace {

constexpr float kFar = 1e20f;

struct Grid {
  IRect r; // the region in canvas pixels (may extend past the canvas)
  std::vector<float> a;
};

// The selection over `bounds` grown by `pad`, values beyond the canvas copied from the
// nearest canvas pixel.
Grid read_grid(const Mask &sel, int pad, ThreadPool &pool) {
  const IRect canvas = sel.canvas();
  const IRect b = sel.bounds();
  Grid g;
  g.r = IRect{b.x - pad, b.y - pad, b.w + 2 * pad, b.h + 2 * pad};
  const IRect inside = intersect(g.r, canvas);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(inside.w) * static_cast<std::size_t>(inside.h));
  read_selection(sel, inside, bytes.data(), static_cast<std::size_t>(inside.w), pool);
  g.a.resize(static_cast<std::size_t>(g.r.w) * static_cast<std::size_t>(g.r.h));
  pool.parallel_for(static_cast<std::size_t>(g.r.h), [&](std::size_t row) {
    const int y = g.r.y + static_cast<int>(row);
    const int cy = std::clamp(y, inside.y, inside.y + inside.h - 1) - inside.y;
    for (int x = 0; x < g.r.w; ++x) {
      const int cx = std::clamp(g.r.x + x, inside.x, inside.x + inside.w - 1) - inside.x;
      g.a[row * static_cast<std::size_t>(g.r.w) + static_cast<std::size_t>(x)] =
          static_cast<float>(
              bytes[static_cast<std::size_t>(cy) * static_cast<std::size_t>(inside.w) + static_cast<std::size_t>(cx)]) /
          255.0f;
    }
  });
  return g;
}

std::vector<float> distance_to(const Grid &g, bool to_selected, ThreadPool &pool) {
  std::vector<float> d(g.a.size());
  for (std::size_t i = 0; i < g.a.size(); ++i) {
    d[i] = (g.a[i] >= 0.5f) == to_selected ? 0.0f : kFar;
  }
  squared_distance_transform(d, g.r.w, g.r.h, pool);
  for (float &v : d) {
    v = std::sqrt(v);
  }
  return d;
}

// Coverage of the grid's canvas part as a selection (null when empty).
MaskPtr to_mask(const Grid &g, const std::vector<float> &cov, const IRect &canvas, ThreadPool &pool) {
  const IRect inside = intersect(g.r, canvas);
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(inside.w) * static_cast<std::size_t>(inside.h));
  bool any = false;
  for (int y = 0; y < inside.h; ++y) {
    for (int x = 0; x < inside.w; ++x) {
      const float v = cov[static_cast<std::size_t>(y + inside.y - g.r.y) * static_cast<std::size_t>(g.r.w) +
                          static_cast<std::size_t>(x + inside.x - g.r.x)];
      const std::uint8_t q = static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
      bytes[static_cast<std::size_t>(y) * static_cast<std::size_t>(inside.w) + static_cast<std::size_t>(x)] = q;
      any = any || q != 0;
    }
  }
  if (!any) {
    return nullptr;
  }
  MaskPtr m = mask_from_bytes(canvas.w, canvas.h, 0, inside, bytes.data(), static_cast<std::size_t>(inside.w), pool);
  return m->empty() ? nullptr : m;
}

}

bool parse_modify_kind(const std::string &name, ModifyKind &kind) {
  if (name == "expand") {
    kind = ModifyKind::Expand;
  } else if (name == "contract") {
    kind = ModifyKind::Contract;
  } else if (name == "border") {
    kind = ModifyKind::Border;
  } else if (name == "smooth") {
    kind = ModifyKind::Smooth;
  } else {
    return false;
  }
  return true;
}

SelectionPtr modify_selection(const Mask &selection, ModifyKind kind, int radius, ThreadPool &pool) {
  const Grid g = read_grid(selection, radius + 2, pool);
  const std::size_t n = g.a.size();
  std::vector<float> cov(n, 0.0f);
  const float r = static_cast<float>(radius);
  if (kind == ModifyKind::Expand || kind == ModifyKind::Border) {
    const std::vector<float> out = distance_to(g, true, pool);
    for (std::size_t i = 0; i < n; ++i) {
      cov[i] = std::max(g.a[i], std::clamp(r + 1.0f - out[i], 0.0f, 1.0f));
    }
  }
  if (kind == ModifyKind::Contract || kind == ModifyKind::Border) {
    const std::vector<float> in = distance_to(g, false, pool);
    for (std::size_t i = 0; i < n; ++i) {
      const float kept =
          g.a[i] >= 0.5f ? std::min(g.a[i] < 1.0f ? g.a[i] : 1.0f, std::clamp(in[i] - r, 0.0f, 1.0f)) : 0.0f;
      cov[i] = kind == ModifyKind::Contract ? kept : std::min(cov[i], 1.0f - kept);
    }
  }
  if (kind == ModifyKind::Smooth) {
    // Selected where more than half the (2r+1)^2 neighbourhood is (Photoshop's Smooth).
    const int w = g.r.w;
    const int h = g.r.h;
    std::vector<int> sum(static_cast<std::size_t>(w + 1) * static_cast<std::size_t>(h + 1), 0);
    for (int y = 0; y < h; ++y) {
      int run = 0;
      for (int x = 0; x < w; ++x) {
        run += g.a[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] >= 0.5f;
        sum[static_cast<std::size_t>(y + 1) * static_cast<std::size_t>(w + 1) + static_cast<std::size_t>(x + 1)] =
            sum[static_cast<std::size_t>(y) * static_cast<std::size_t>(w + 1) + static_cast<std::size_t>(x + 1)] + run;
      }
    }
    auto at = [&](int x, int y) {
      return sum[static_cast<std::size_t>(y) * static_cast<std::size_t>(w + 1) + static_cast<std::size_t>(x)];
    };
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const int x0 = std::max(0, x - radius);
        const int y0 = std::max(0, y - radius);
        const int x1 = std::min(w, x + radius + 1);
        const int y1 = std::min(h, y + radius + 1);
        const int count = at(x1, y1) - at(x0, y1) - at(x1, y0) + at(x0, y0);
        cov[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] =
            2 * count > (x1 - x0) * (y1 - y0) ? 1.0f : 0.0f;
      }
    }
  }
  return to_mask(g, cov, selection.canvas(), pool);
}

MaskPtr selection_stroke(const Mask &selection, int width, int location, double opacity, ThreadPool &pool) {
  const Grid g = read_grid(selection, width + 2, pool);
  const std::size_t n = g.a.size();
  const std::vector<float> out = distance_to(g, true, pool);
  const std::vector<float> in = distance_to(g, false, pool);
  const float outer = location == 0 ? 0.0f : location == 1 ? width / 2.0f : static_cast<float>(width);
  const float inner = location == 2 ? 0.0f : location == 1 ? width / 2.0f : static_cast<float>(width);
  std::vector<float> cov(n, 0.0f);
  for (std::size_t i = 0; i < n; ++i) {
    const float a = g.a[i];
    float c = 0.0f;
    if (outer > 0.0f) {
      c = a >= 0.5f ? 1.0f - a : std::clamp(outer - out[i] + 1.0f, 0.0f, 1.0f) * (1.0f - a);
    }
    if (inner > 0.0f && a >= 0.5f) {
      c = std::max(c, std::clamp(inner - in[i] + 1.0f, 0.0f, 1.0f) * a);
    }
    cov[i] = c * static_cast<float>(opacity);
  }
  return to_mask(g, cov, selection.canvas(), pool);
}

}
