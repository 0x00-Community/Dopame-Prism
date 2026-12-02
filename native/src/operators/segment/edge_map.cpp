// Ported from PhotoCraft crates/algo/src/magnetic.rs (e22facf45), Field::new.
// Copyright (c) 2026 ArtCraft Team and the PhotoCraft contributors. MIT OR Apache-2.0; see NOTICE.

#include "editor/operators/segment/edge_map.hpp"

#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace editor {

namespace {

constexpr float kPi = 3.14159265358979f;

std::uint8_t signed_byte(float v) {
  const long q = std::clamp(std::lround(v * 254.0f), -127L, 127L);
  return static_cast<std::uint8_t>(q < 0 ? q + 256 : q);
}

}

IRect edge_source_rect(const IRect &area, const IRect &canvas) {
  return intersect(IRect{area.x - kEdgeHalo, area.y - kEdgeHalo, area.w + 2 * kEdgeHalo, area.h + 2 * kEdgeHalo},
                   canvas);
}

void edge_features(const std::uint8_t *rgba, const IRect &source, const IRect &area, std::uint8_t *out,
                   ThreadPool &pool) {
  const int sw = source.w;
  const int sh = source.h;
  std::vector<float> ch(static_cast<std::size_t>(sw) * sh * 4);
  for (std::size_t i = 0; i < static_cast<std::size_t>(sw) * sh; ++i) {
    const float a = rgba[i * 4 + 3] / 255.0f;
    ch[i * 4] = rgba[i * 4] / 255.0f * a;
    ch[i * 4 + 1] = rgba[i * 4 + 1] / 255.0f * a;
    ch[i * 4 + 2] = rgba[i * 4 + 2] / 255.0f * a;
    ch[i * 4 + 3] = a;
  }
  auto at = [&](int x, int y) {
    const int cx = std::clamp(x - source.x, 0, sw - 1);
    const int cy = std::clamp(y - source.y, 0, sh - 1);
    return ch.data() + (static_cast<std::size_t>(cy) * sw + cx) * 4;
  };
  const IRect ring = intersect(IRect{area.x - 1, area.y - 1, area.w + 2, area.h + 2}, source);
  const int gw = ring.w;
  std::vector<float> strength(static_cast<std::size_t>(ring.w) * ring.h, 0.0f);
  std::vector<float> gx(strength.size(), 0.0f);
  std::vector<float> gy(strength.size(), 0.0f);
  pool.parallel_for(static_cast<std::size_t>(ring.h), [&](std::size_t row) {
    const int y = ring.y + static_cast<int>(row);
    for (int x = ring.x; x < ring.right(); ++x) {
      const float *nw = at(x - 1, y - 1);
      const float *n = at(x, y - 1);
      const float *ne = at(x + 1, y - 1);
      const float *w = at(x - 1, y);
      const float *e = at(x + 1, y);
      const float *sw2 = at(x - 1, y + 1);
      const float *s = at(x, y + 1);
      const float *se = at(x + 1, y + 1);
      float best = 0.0f;
      float bx = 0.0f;
      float by = 0.0f;
      for (int c = 0; c < 4; ++c) {
        const float dx = (ne[c] + 2.0f * e[c] + se[c]) - (nw[c] + 2.0f * w[c] + sw2[c]);
        const float dy = (sw2[c] + 2.0f * s[c] + se[c]) - (nw[c] + 2.0f * n[c] + ne[c]);
        const float m2 = dx * dx + dy * dy;
        if (m2 > best) {
          best = m2;
          bx = dx;
          by = dy;
        }
      }
      const float mag = std::sqrt(best);
      const std::size_t i = row * static_cast<std::size_t>(gw) + static_cast<std::size_t>(x - ring.x);
      strength[i] = std::min(mag / 4.0f, 1.0f);
      if (mag > 1e-6f) {
        gx[i] = bx / mag;
        gy[i] = by / mag;
      }
    }
  });
  auto s_at = [&](int x, int y) -> float {
    if (x < ring.x || y < ring.y || x >= ring.right() || y >= ring.bottom()) {
      return 0.0f;
    }
    return strength[static_cast<std::size_t>(y - ring.y) * gw + static_cast<std::size_t>(x - ring.x)];
  };
  auto q = [](float v, float other) { return std::abs(v) >= 0.4142f * std::abs(other) ? (v > 0.0f ? 1 : -1) : 0; };
  pool.parallel_for(static_cast<std::size_t>(area.h), [&](std::size_t row) {
    const int y = area.y + static_cast<int>(row);
    for (int x = area.x; x < area.right(); ++x) {
      const std::size_t gi = static_cast<std::size_t>(y - ring.y) * gw + static_cast<std::size_t>(x - ring.x);
      std::uint8_t *o = out + (row * static_cast<std::size_t>(area.w) + static_cast<std::size_t>(x - area.x)) * 4;
      const float s0 = strength[gi];
      const float ux = gx[gi];
      const float uy = gy[gi];
      float angle = std::atan2(uy, ux);
      if (angle < 0.0f) {
        angle += kPi;
      }
      o[0] = static_cast<std::uint8_t>(std::lround(s0 * 255.0f));
      o[1] = static_cast<std::uint8_t>(std::lround(angle / kPi * 256.0f) & 255);
      o[2] = kEdgeNoRidge;
      o[3] = kEdgeNoRidge;
      if (ux == 0.0f && uy == 0.0f) {
        continue;
      }
      const int dx = q(ux, uy);
      const int dy = q(uy, ux);
      const float sm = s_at(x - dx, y - dy);
      const float sp = s_at(x + dx, y + dy);
      if (s0 > 0.0f && s0 >= sm && s0 >= sp) {
        const float denom = sm - 2.0f * s0 + sp;
        const float t = denom < -1e-6f ? std::clamp(0.5f * (sm - sp) / denom, -0.5f, 0.5f) : 0.0f;
        o[2] = signed_byte(t * static_cast<float>(dx));
        o[3] = signed_byte(t * static_cast<float>(dy));
      }
    }
  });
}

}
