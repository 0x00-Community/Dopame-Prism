#include "harness.hpp"

#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/selection/selection_refine.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

struct Scene {
  int w = 0;
  int h = 0;
  int ox = 0;
  int oy = 0;
  double cx = 0;
  double cy = 0;
  double r = 0;
  std::vector<float> alpha;
  std::vector<float> fg;
  std::vector<std::uint8_t> rgba;
  std::vector<std::uint8_t> hard;
};

Scene hair_scene(int w, int h, int ox, int oy) {
  Scene s;
  s.w = w;
  s.h = h;
  s.ox = ox;
  s.oy = oy;
  s.cx = ox + 300.0;
  s.cy = oy + 250.0;
  s.r = 120.0;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  s.alpha.assign(n, 0.0f);
  s.fg.assign(n * 3, 0.0f);
  s.rgba.assign(n * 4, 255);
  s.hard.assign(n, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const double d = std::hypot(x + 0.5 - s.cx, y + 0.5 - s.cy) - s.r;
      s.alpha[static_cast<std::size_t>(y) * w + x] = static_cast<float>(std::clamp(0.5 - d, 0.0, 1.0));
      s.hard[static_cast<std::size_t>(y) * w + x] = d <= 0.0 ? 255 : 0;
    }
  }
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> u(0.0, 1.0);
  for (int k = 0; k < 220; ++k) {
    double th = -3.1 + 3.0 * u(rng);
    double px = s.cx + (s.r - 4.0) * std::cos(th);
    double py = s.cy + (s.r - 4.0) * std::sin(th);
    double dir = th + (u(rng) - 0.5) * 0.6;
    const double bend = (u(rng) - 0.5) * 0.03;
    const double len = 14.0 + 30.0 * u(rng);
    const double width = 0.6 + 1.2 * u(rng);
    const double opacity = 0.55 + 0.45 * u(rng);
    for (double t = 0.0; t < len; t += 0.5) {
      px += 0.5 * std::cos(dir);
      py += 0.5 * std::sin(dir);
      dir += bend;
      const double fade = opacity * (1.0 - 0.6 * t / len);
      for (int y = static_cast<int>(py) - 3; y <= static_cast<int>(py) + 3; ++y) {
        for (int x = static_cast<int>(px) - 3; x <= static_cast<int>(px) + 3; ++x) {
          if (x < 0 || y < 0 || x >= w || y >= h) {
            continue;
          }
          const double d = std::hypot(x + 0.5 - px, y + 0.5 - py);
          const float a = static_cast<float>(fade * std::clamp(1.0 - d / width, 0.0, 1.0));
          float &dst = s.alpha[static_cast<std::size_t>(y) * w + x];
          dst = std::max(dst, a);
        }
      }
    }
  }
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      const double lx = x - ox;
      const double ly = y - oy;
      const double F[3] = {0.45 + 0.08 * std::sin(lx / 23.0), 0.30 + 0.05 * std::cos(ly / 31.0), 0.16};
      const double B[3] = {0.15 + 0.25 * lx / 600.0, 0.62, 0.45 + 0.3 * ly / 500.0};
      for (int c = 0; c < 3; ++c) {
        s.fg[i * 3 + static_cast<std::size_t>(c)] = static_cast<float>(F[c]);
        const double v = s.alpha[i] * F[c] + (1.0 - s.alpha[i]) * B[c];
        s.rgba[i * 4 + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(std::lround(v * 255.0));
      }
    }
  }
  return s;
}

GuideReader reader(const Scene &s) {
  return [&s](const IRect &r, std::uint8_t *dst, std::size_t stride) {
    for (int y = 0; y < r.h; ++y) {
      std::memcpy(dst + static_cast<std::size_t>(y) * stride,
                  s.rgba.data() + (static_cast<std::size_t>(r.y + y) * s.w + r.x) * 4, static_cast<std::size_t>(r.w) * 4);
    }
  };
}

MaskPtr hard_selection(const Scene &s) {
  return mask_from_bytes(s.w, s.h, 0, IRect{0, 0, s.w, s.h}, s.hard.data(), static_cast<std::size_t>(s.w), pool());
}

bool in_ring(const Scene &s, int x, int y) {
  const double d = std::hypot(x + 0.5 - s.cx, y + 0.5 - s.cy) - s.r;
  return d > -8.0 && d < 46.0 && y + 0.5 < s.cy + 20.0;
}

double alpha_error(const Scene &s, const Mask &m) {
  double sum = 0.0;
  std::size_t count = 0;
  for (int y = 0; y < s.h; ++y) {
    for (int x = 0; x < s.w; ++x) {
      if (!in_ring(s, x, y)) {
        continue;
      }
      sum += std::fabs(m.at(x, y) / 255.0 - s.alpha[static_cast<std::size_t>(y) * s.w + x]);
      ++count;
    }
  }
  return sum / static_cast<double>(count);
}

double color_error(const Scene &s, const std::vector<std::uint8_t> &rgba, const std::vector<char> &have) {
  double sum = 0.0;
  std::size_t count = 0;
  for (int y = 0; y < s.h; ++y) {
    for (int x = 0; x < s.w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * s.w + x;
      if (!in_ring(s, x, y) || s.alpha[i] < 0.15f || s.alpha[i] > 0.9f || !have[i]) {
        continue;
      }
      for (int c = 0; c < 3; ++c) {
        sum += std::fabs(rgba[i * 4 + static_cast<std::size_t>(c)] / 255.0 - s.fg[i * 3 + static_cast<std::size_t>(c)]);
      }
      count += 3;
    }
  }
  return sum / static_cast<double>(std::max<std::size_t>(count, 1));
}

RefineStroke arc_stroke(const Scene &s, RefineStrokeKind kind, double size) {
  RefineStroke st;
  st.kind = kind;
  st.size = size;
  for (int k = 0; k <= 40; ++k) {
    const double th = -3.1 + 3.0 * k / 40.0;
    st.points.push_back(s.cx + (s.r + 22.0) * std::cos(th));
    st.points.push_back(s.cy + (s.r + 22.0) * std::sin(th));
  }
  return st;
}

}

TEST(matting_radius_and_refine_brush_recover_hair_alpha) {
  const Scene s = hair_scene(620, 420, 0, 0);
  const MaskPtr hard = hard_selection(s);
  const GuideReader guide = reader(s);
  const double before = alpha_error(s, *hard);
  RefineParams p;
  p.radius = 30;
  const double radius = alpha_error(s, *refine_selection(*hard, p, guide, s.w, s.h, pool()));
  p.smart_radius = true;
  const double smart = alpha_error(s, *refine_selection(*hard, p, guide, s.w, s.h, pool()));
  RefineParams brush;
  brush.radius = 4;
  brush.strokes.push_back(arc_stroke(s, RefineStrokeKind::Refine, 70.0));
  const double brushed = alpha_error(s, *refine_selection(*hard, brush, guide, s.w, s.h, pool()));
  std::printf("  hair alpha MAE: hard %.4f, radius 30 %.4f, smart %.4f, refine brush %.4f\n", before, radius, smart,
              brushed);
  CHECK(before > 0.08);
  CHECK(radius < before * 0.5);
  CHECK(smart < before * 0.5);
  CHECK(brushed < before * 0.5);
}

TEST(matting_smart_radius_keeps_a_hard_edge_hard) {
  Scene s = hair_scene(620, 420, 0, 0);
  for (std::size_t i = 0; i < s.alpha.size(); ++i) {
    s.alpha[i] = s.hard[i] / 255.0f;
    for (int c = 0; c < 3; ++c) {
      const std::size_t k = i * 4 + static_cast<std::size_t>(c);
      s.rgba[k] = s.hard[i] ? static_cast<std::uint8_t>(c == 0 ? 120 : 70) : static_cast<std::uint8_t>(c == 1 ? 160 : 90);
    }
  }
  for (std::size_t i = 0; i < s.alpha.size(); ++i) {
    for (int c = 0; c < 3; ++c) {
      const std::uint32_t hsh = static_cast<std::uint32_t>((i * 3 + static_cast<std::size_t>(c)) * 2654435761u) >> 24;
      std::uint8_t &v = s.rgba[i * 4 + static_cast<std::size_t>(c)];
      v = static_cast<std::uint8_t>(std::clamp(static_cast<int>(v) + static_cast<int>(hsh % 17) - 8, 0, 255));
    }
  }
  const MaskPtr hard = hard_selection(s);
  const GuideReader guide = reader(s);
  RefineParams p;
  p.radius = 40;
  const MaskPtr plain = refine_selection(*hard, p, guide, s.w, s.h, pool());
  p.smart_radius = true;
  const MaskPtr smart = refine_selection(*hard, p, guide, s.w, s.h, pool());
  auto softness = [&](const Mask &m) {
    std::size_t soft = 0;
    for (int y = 0; y < s.h; ++y) {
      for (int x = 0; x < s.w; ++x) {
        const std::uint8_t v = m.at(x, y);
        soft += v > 12 && v < 243 ? 1 : 0;
      }
    }
    return soft;
  };
  const std::size_t soft_plain = softness(*plain);
  const std::size_t soft_smart = softness(*smart);
  std::printf("  hard edge soft pixels: radius 40 %zu, smart %zu; MAE %.4f -> %.4f\n", soft_plain, soft_smart,
              alpha_error(s, *plain), alpha_error(s, *smart));
  CHECK(soft_smart * 2 < soft_plain);
  CHECK(alpha_error(s, *smart) <= alpha_error(s, *plain));
}

TEST(matting_decontaminate_restores_foreground_color) {
  const Scene s = hair_scene(620, 420, 0, 0);
  const MaskPtr hard = hard_selection(s);
  const GuideReader guide = reader(s);
  RefineParams p;
  p.radius = 30;
  p.decontaminate = 100.0;
  const RefineOutput out = refine_selection_tiles(*hard, p, guide, &guide, s.w, s.h, pool());
  std::vector<std::uint8_t> after = s.rgba;
  std::vector<char> have(s.alpha.size(), 0);
  for (const RefineColorTile &t : out.colors) {
    for (int y = 0; y < kTileSize; ++y) {
      for (int x = 0; x < kTileSize; ++x) {
        const int gx = t.tx * kTileSize + x;
        const int gy = t.ty * kTileSize + y;
        if (gx >= s.w || gy >= s.h) {
          continue;
        }
        const std::size_t gi = static_cast<std::size_t>(gy) * s.w + gx;
        std::memcpy(after.data() + gi * 4, t.rgba.data() + (static_cast<std::size_t>(y) * kTileSize + x) * 4, 4);
        have[gi] = 1;
      }
    }
  }
  const double before = color_error(s, s.rgba, have);
  const double decon = color_error(s, after, have);
  p.decontaminate = 50.0;
  const RefineOutput half = refine_selection_tiles(*hard, p, guide, &guide, s.w, s.h, pool());
  std::vector<std::uint8_t> mid = s.rgba;
  for (const RefineColorTile &t : half.colors) {
    for (int y = 0; y < kTileSize; ++y) {
      for (int x = 0; x < kTileSize; ++x) {
        const int gx = t.tx * kTileSize + x;
        const int gy = t.ty * kTileSize + y;
        if (gx < s.w && gy < s.h) {
          std::memcpy(mid.data() + (static_cast<std::size_t>(gy) * s.w + gx) * 4,
                      t.rgba.data() + (static_cast<std::size_t>(y) * kTileSize + x) * 4, 4);
        }
      }
    }
  }
  const double halfway = color_error(s, mid, have);
  std::printf("  fringe color MAE: original %.4f, decontaminate 50 %.4f, 100 %.4f\n", before, halfway, decon);
  CHECK(!out.colors.empty());
  CHECK(decon < before * 0.5);
  CHECK(decon < 0.04);
  CHECK(halfway < before && halfway > decon);
}

TEST(matting_tiles_have_no_seams_and_bounded_memory) {
  const Scene a = hair_scene(700, 560, 0, 0);
  const Scene b = hair_scene(700 + 300, 560 + 300, 137, 201);
  RefineParams p;
  p.radius = 24;
  p.smart_radius = true;
  p.smooth = 20;
  p.feather = 2;
  p.contrast = 10;
  p.shift = -10;
  const MaskPtr ma = refine_selection(*hard_selection(a), p, reader(a), a.w, a.h, pool());
  const RefineOutput ob =
      refine_selection_tiles(*hard_selection(b), p, reader(b), nullptr, b.w, b.h, pool(), std::size_t{1} << 20);
  int worst = 0;
  std::size_t off = 0;
  for (int y = 0; y < 560; ++y) {
    for (int x = 0; x < 700; ++x) {
      const int d = std::abs(ma->at(x, y) - ob.alpha->at(x + 137, y + 201));
      worst = std::max(worst, d);
      off += d > 0 ? 1 : 0;
    }
  }
  std::printf("  shifted tiling: max diff %d, %zu pixels differ; batch %zu, %zu active tiles of %zu\n", worst, off,
              ob.batch, ob.active_tiles, ob.alpha->tile_count());
  CHECK(worst <= 1);
  CHECK(off < 200);
  CHECK_EQ(ob.batch, std::size_t{1});

  const Scene c = hair_scene(620, 420, 0, 0);
  const MaskPtr bigp = mask_from_bytes(4000, 3000, 0, IRect{1024, 1024, 620, 420}, c.hard.data(), 620, pool());
  const Mask &big = *bigp;
  RefineParams q;
  q.radius = 10;
  const GuideReader flat = [](const IRect &r, std::uint8_t *dst, std::size_t stride) {
    for (int y = 0; y < r.h; ++y) {
      std::memset(dst + static_cast<std::size_t>(y) * stride, 128, static_cast<std::size_t>(r.w) * 4);
    }
  };
  const RefineOutput far = refine_selection_tiles(big, q, flat, nullptr, 4000, 3000, pool());
  std::printf("  4000x3000, 240 px selection: %zu of %zu tiles active\n", far.active_tiles, far.alpha->tile_count());
  CHECK(far.active_tiles <= 42);
  CHECK(far.alpha->tile_ptr(0, 0) == big.tile_ptr(0, 0));

  std::vector<std::uint8_t> left(1024 * 3000, 255);
  const MaskPtr half = mask_from_bytes(4000, 3000, 0, IRect{0, 0, 1024, 3000}, left.data(), 1024, pool());
  RefineParams wide;
  wide.feather = 120;
  const RefineOutput soft = refine_selection_tiles(*half, wide, flat, nullptr, 4000, 3000, pool());
  std::printf("  feather 120 across a tile edge: %d at +300 px, %d at -300 px\n", soft.alpha->at(1324, 1500),
              soft.alpha->at(724, 1500));
  CHECK(soft.alpha->at(1324, 1500) > 0);
  CHECK(soft.alpha->at(724, 1500) < 255);
  CHECK(soft.alpha->at(3000, 1500) == 0);
}

TEST(matting_brush_strokes_add_and_subtract_before_refining) {
  const Scene s = hair_scene(620, 420, 0, 0);
  const MaskPtr hard = hard_selection(s);
  RefineParams p;
  RefineStroke add;
  add.kind = RefineStrokeKind::Add;
  add.size = 40;
  add.points = {560.0, 60.0, 600.0, 60.0};
  RefineStroke sub;
  sub.kind = RefineStrokeKind::Subtract;
  sub.size = 20;
  sub.points = {300.0, 250.0};
  p.strokes = {add, sub};
  const MaskPtr out = refine_selection(*hard, p, reader(s), s.w, s.h, pool());
  CHECK_EQ(+out->at(580, 60), 255);
  CHECK_EQ(+out->at(580, 85), 0);
  CHECK_EQ(+out->at(300, 250), 0);
  CHECK_EQ(+out->at(300, 270), 255);
  CHECK(out->at(300, 259) > 0 && out->at(300, 259) < 255);
}

TEST(matting_single_layer_guide_equals_the_composite) {
  Raster r(300, 200);
  std::vector<std::uint8_t> px(300 * 200 * 4);
  std::mt19937 rng(3);
  for (auto &v : px) {
    v = static_cast<std::uint8_t>(rng() & 0xff);
  }
  for (std::size_t i = 0; i < px.size(); i += 4 * 7) {
    px[i + 3] = 0;
  }
  write_pixels(r, 0, 0, px.data(), 300, 200, 300 * 4, pool());
  CompositeLayer layer;
  layer.raster = &r;
  const IRect rect{13, 7, 260, 180};
  std::vector<std::uint8_t> a(static_cast<std::size_t>(rect.w) * rect.h * 4);
  std::vector<std::uint8_t> b(a.size());
  composite_region({layer}, rect, a.data(), static_cast<std::size_t>(rect.w) * 4, pool());
  read_pixels(r, rect, b.data(), static_cast<std::size_t>(rect.w) * 4, pool());
  int worst = 0;
  for (std::size_t i = 0; i < b.size(); i += 4) {
    if (b[i + 3] == 0) {
      std::memset(b.data() + i, 0, 4);
    }
    for (int c = 0; c < 4; ++c) {
      worst = std::max(worst, std::abs(a[i + static_cast<std::size_t>(c)] - b[i + static_cast<std::size_t>(c)]));
    }
  }
  std::printf("  single-layer guide vs composite: max diff %d\n", worst);
  CHECK(worst <= 1);
}
