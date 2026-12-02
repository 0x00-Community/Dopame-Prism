#include "editor/operators/adjust/match_color.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace editor {

namespace {

struct Stats {
  double mean[3] = {0, 0, 0};
  double sd[3] = {1, 1, 1};
  bool ok = false;
};

void to_ycc(const std::uint8_t *p, double *o) {
  const double r = p[0];
  const double g = p[1];
  const double b = p[2];
  o[0] = luma601_double(r, g, b);
  o[1] = -0.168736 * r - 0.331264 * g + 0.5 * b;
  o[2] = 0.5 * r - 0.418688 * g - 0.081312 * b;
}

Stats stats_of(const std::vector<std::uint8_t> &px) {
  Stats s;
  double sum[3] = {0, 0, 0};
  double sq[3] = {0, 0, 0};
  std::size_t n = 0;
  for (std::size_t i = 0; i < px.size(); i += 4) {
    if (px[i + 3] == 0) {
      continue;
    }
    double v[3];
    to_ycc(&px[i], v);
    for (int c = 0; c < 3; ++c) {
      sum[c] += v[c];
      sq[c] += v[c] * v[c];
    }
    ++n;
  }
  if (n == 0) {
    return s;
  }
  for (int c = 0; c < 3; ++c) {
    s.mean[c] = sum[c] / static_cast<double>(n);
    s.sd[c] = std::sqrt(std::max(1e-6, sq[c] / static_cast<double>(n) - s.mean[c] * s.mean[c]));
  }
  s.ok = true;
  return s;
}

std::vector<std::uint8_t> pixels(const Raster &r, ThreadPool &pool) {
  const IRect c = r.canvas();
  std::vector<std::uint8_t> px(static_cast<std::size_t>(c.w) * static_cast<std::size_t>(c.h) * 4);
  read_pixels(r, c, px.data(), static_cast<std::size_t>(c.w) * 4, pool);
  return px;
}

}

IRect match_color(Raster &target, const Raster &source, const MatchColorParams &params, ThreadPool &pool,
                  const Mask *selection) {
  const IRect canvas = target.canvas();
  std::vector<std::uint8_t> px = pixels(target, pool);
  const Stats t = stats_of(px);
  const Stats s = stats_of(pixels(source, pool));
  if (!t.ok || !s.ok) {
    return {};
  }
  double gain[3];
  double centre[3];
  for (int c = 0; c < 3; ++c) {
    gain[c] = s.sd[c] / t.sd[c];
    centre[c] = params.neutralize && c > 0 ? 0.0 : s.mean[c];
  }
  const double keep = std::clamp(params.fade, 0.0, 1.0);
  const int w = canvas.w;
  pool.parallel_for(static_cast<std::size_t>(canvas.h), [&](std::size_t yy) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (yy * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
      if (p[3] == 0) {
        continue;
      }
      double k = 1.0 - keep;
      if (selection) {
        k *= unorm8(selection->at(x, static_cast<int>(yy)));
      }
      if (k <= 0.0) {
        continue;
      }
      double v[3];
      to_ycc(p, v);
      const double y = ((v[0] - t.mean[0]) * gain[0] + centre[0]) * params.luminance;
      const double cb = ((v[1] - t.mean[1]) * gain[1] + centre[1]) * params.intensity;
      const double cr = ((v[2] - t.mean[2]) * gain[2] + centre[2]) * params.intensity;
      const double out[3] = {y + 1.402 * cr, y - 0.344136 * cb - 0.714136 * cr, y + 1.772 * cb};
      for (int c = 0; c < 3; ++c) {
        const double o = std::clamp(out[c], 0.0, 255.0);
        p[c] = static_cast<std::uint8_t>(std::lround(p[c] + (o - p[c]) * k));
      }
    }
  });
  write_pixels(target, 0, 0, px.data(), canvas.w, canvas.h, static_cast<std::size_t>(canvas.w) * 4, pool);
  return target.bounds();
}

}
