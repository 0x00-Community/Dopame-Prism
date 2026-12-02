#include "harness.hpp"

#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/transform.hpp"
#include "editor/operators/paint/brush.hpp"
#include "editor/operators/paint/gradient.hpp"
#include "editor/operators/paint/move_pixels.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/mask_lut.hpp"
#include "editor/operators/selection/mask_transform.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <random>
#include <vector>

using namespace editor;

namespace {

ThreadPool &pool() {
  static ThreadPool p(4);
  return p;
}

using Bytes = std::vector<std::uint8_t>;

std::size_t idx(int w, int x, int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x; }

MaskPtr grid_from(int w, int h, const Bytes &bytes, std::uint8_t null_value) {
  Mask m(w, h);
  for (int ty = 0; ty < m.tiles_y(); ++ty) {
    for (int tx = 0; tx < m.tiles_x(); ++tx) {
      IRect tr = m.tile_rect(tx, ty);
      auto tile = std::make_shared<MaskTile>();
      std::memset(tile->px, 0, kMaskTilePixels);
      for (int y = tr.y; y < tr.bottom(); ++y) {
        for (int x = tr.x; x < tr.right(); ++x) {
          tile->px[static_cast<std::size_t>(y - tr.y) * kTileSize + static_cast<std::size_t>(x - tr.x)] =
              bytes[idx(w, x, y)];
        }
      }
      m.set_tile(tx, ty, finish_mask_tile(std::move(tile), {0, 0, tr.w, tr.h}, null_value));
    }
  }
  return std::make_shared<const Mask>(std::move(m));
}

LayerMask mask_from(int w, int h, const Bytes &bytes, std::uint8_t value) {
  LayerMask m;
  m.value = value;
  m.grid = grid_from(w, h, bytes, value);
  return m;
}

LayerMask uniform_mask(int w, int h, std::uint8_t value) {
  LayerMask m;
  m.value = value;
  m.grid = std::make_shared<const Mask>(w, h);
  return m;
}

SelectionPtr selection_from(int w, int h, const Bytes &bytes) {
  MaskPtr g = grid_from(w, h, bytes, 0);
  return g->empty() ? nullptr : g;
}

Bytes dense(const LayerMask &m) {
  const Mask &g = *m.grid;
  Bytes out(static_cast<std::size_t>(g.width()) * static_cast<std::size_t>(g.height()));
  read_layer_mask(m, g.canvas(), out.data(), static_cast<std::size_t>(g.width()), pool());
  return out;
}

Bytes dense_sel(const Mask &m) {
  Bytes out(static_cast<std::size_t>(m.width()) * static_cast<std::size_t>(m.height()));
  read_selection(m, m.canvas(), out.data(), static_cast<std::size_t>(m.width()), pool());
  return out;
}

Raster from_pixels(int w, int h, const Bytes &data) {
  Raster r(w, h);
  write_pixels(r, 0, 0, data.data(), w, h, static_cast<std::size_t>(w) * 4, pool());
  return r;
}

Bytes dump(const Raster &r) {
  Bytes out(static_cast<std::size_t>(r.width()) * static_cast<std::size_t>(r.height()) * 4);
  read_pixels(r, r.canvas(), out.data(), static_cast<std::size_t>(r.width()) * 4, pool());
  return out;
}

Bytes solid(int w, int h, std::array<std::uint8_t, 4> c) {
  Bytes out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (std::size_t i = 0; i < out.size(); i += 4) {
    std::memcpy(out.data() + i, c.data(), 4);
  }
  return out;
}

Bytes composite(const std::vector<CompositeLayer> &layers, int w, int h) {
  Bytes out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  composite_region(layers, {0, 0, w, h}, out.data(), static_cast<std::size_t>(w) * 4, pool());
  return out;
}

int px(const Bytes &b, int w, int x, int y, int c) { return b[idx(w, x, y) * 4 + static_cast<std::size_t>(c)]; }

Bytes random_bytes(std::mt19937 &rng, std::size_t n) {
  Bytes out(n);
  for (auto &v : out) {
    v = static_cast<std::uint8_t>(rng() % 256);
  }
  return out;
}

}

TEST(mask_composite_half_value_and_disabled) {
  const int w = 300;
  const int h = 280;
  Raster white = from_pixels(w, h, solid(w, h, {255, 255, 255, 255}));
  Raster red = from_pixels(w, h, solid(w, h, {255, 0, 0, 255}));
  LayerMask half = uniform_mask(w, h, 128);
  CompositeLayer bottom{&white, 1.0f, BlendMode::Normal};
  CompositeLayer top{&red, 1.0f, BlendMode::Normal, half.grid.get(), half.value};
  Bytes masked = composite({bottom, top}, w, h);
  CHECK_EQ(px(masked, w, 10, 10, 0), 255);
  CHECK_EQ(px(masked, w, 10, 10, 1), 127);
  CHECK_EQ(px(masked, w, 10, 10, 2), 127);
  CHECK_EQ(px(masked, w, 299, 279, 3), 255);
  top.opacity = 0.5f;
  Bytes halfop = composite({bottom, top}, w, h);
  CHECK_EQ(px(halfop, w, 150, 150, 1), 191);
  CompositeLayer plain{&red, 1.0f, BlendMode::Normal};
  Bytes disabled = composite({bottom, plain}, w, h);
  CHECK_EQ(px(disabled, w, 10, 10, 1), 0);
  LayerMask full = uniform_mask(w, h, 255);
  CompositeLayer reveal{&red, 1.0f, BlendMode::Normal, full.grid.get(), 255};
  CHECK(composite({bottom, reveal}, w, h) == disabled);
  LayerMask none = uniform_mask(w, h, 0);
  CompositeLayer hide{&red, 1.0f, BlendMode::Normal, none.grid.get(), 0};
  CHECK(composite({bottom, hide}, w, h) == composite({bottom}, w, h));

  std::mt19937 rng(5);
  const int rw = 600;
  const int rh = 520;
  Bytes base = random_bytes(rng, static_cast<std::size_t>(rw) * rh * 4);
  Bytes upper = random_bytes(rng, static_cast<std::size_t>(rw) * rh * 4);
  for (std::size_t i = 0; i < upper.size(); i += 4) {
    if (rng() % 5 == 0) {
      upper[i + 3] = 0;
    }
  }
  Bytes values(static_cast<std::size_t>(rw) * rh, 77);
  for (int y = 0; y < rh; ++y) {
    for (int x = 0; x < 300; ++x) {
      values[idx(rw, x, y)] = static_cast<std::uint8_t>(rng() % 3 == 0 ? 0 : (rng() % 2 ? 255 : rng() % 256));
    }
  }
  LayerMask rm = mask_from(rw, rh, values, 77);
  CHECK(rm.grid->tile(2, 1) == nullptr);
  Raster lower = from_pixels(rw, rh, base);
  Raster top_raster = from_pixels(rw, rh, upper);
  for (BlendMode mode : {BlendMode::Normal, BlendMode::Multiply, BlendMode::Screen}) {
    CompositeLayer l0{&lower, 1.0f, BlendMode::Normal};
    CompositeLayer l1{&top_raster, 0.8f, mode, rm.grid.get(), rm.value};
    Bytes got = composite({l0, l1}, rw, rh);
    int wrong = 0;
    for (int y = 0; y < rh; ++y) {
      for (int x = 0; x < rw; ++x) {
        const std::uint8_t *b = base.data() + idx(rw, x, y) * 4;
        const std::uint8_t *s = upper.data() + idx(rw, x, y) * 4;
        float rgb[3] = {0.0f, 0.0f, 0.0f};
        float a = 0.0f;
        float cb[3] = {unorm8(b[0]), unorm8(b[1]), unorm8(b[2])};
        if (b[3] != 0) {
          composite_pixel(BlendMode::Normal, rgb, a, cb, unorm8(b[3]) * 1.0f);
        }
        float as = unorm8(s[3]) * unorm8(values[idx(rw, x, y)]) * 0.8f;
        float cs[3] = {unorm8(s[0]), unorm8(s[1]), unorm8(s[2])};
        if (as != 0.0f) {
          composite_pixel(mode, rgb, a, cs, as);
        }
        const std::uint8_t expect[4] = {quantize8(rgb[0]), quantize8(rgb[1]), quantize8(rgb[2]), quantize8(a)};
        wrong += std::memcmp(expect, got.data() + idx(rw, x, y) * 4, 4) != 0 ? 1 : 0;
      }
    }
    CHECK_EQ(wrong, 0);
  }
}

TEST(mask_add_from_sources) {
  const int w = 600;
  const int h = 300;
  Bytes sel(static_cast<std::size_t>(w) * h, 0);
  for (int y = 40; y < 200; ++y) {
    for (int x = 100; x < 520; ++x) {
      sel[idx(w, x, y)] = static_cast<std::uint8_t>(x < 300 ? 255 : (x * 7 + y) % 256);
    }
  }
  SelectionPtr s = selection_from(w, h, sel);
  LayerMask reveal = make_layer_mask(MaskSource::RevealAll, s, w, h, pool());
  CHECK_EQ(static_cast<int>(reveal.value), 255);
  CHECK(dense(reveal) == Bytes(sel.size(), 255));
  LayerMask hide = make_layer_mask(MaskSource::HideAll, s, w, h, pool());
  CHECK_EQ(static_cast<int>(hide.value), 0);
  CHECK(dense(hide) == Bytes(sel.size(), 0));
  LayerMask from_sel = make_layer_mask(MaskSource::Selection, s, w, h, pool());
  CHECK_EQ(static_cast<int>(from_sel.value), 0);
  CHECK(from_sel.grid == s);
  CHECK(dense(from_sel) == sel);
  LayerMask inverse = make_layer_mask(MaskSource::SelectionInverse, s, w, h, pool());
  CHECK_EQ(static_cast<int>(inverse.value), 255);
  Bytes inv = dense(inverse);
  bool all = true;
  for (std::size_t i = 0; i < sel.size(); ++i) {
    all = all && inv[i] == 255 - sel[i];
  }
  CHECK(all);
  CHECK(inverse.grid->tile(0, 0) != nullptr);
  CHECK(inverse.grid->tile(0, 1) == nullptr || inverse.grid->tile(0, 1)->uniform != 255);
  CHECK_EQ(layer_mask_at(inverse, 150, 100), 0);
  CHECK_EQ(layer_mask_at(inverse, 5, 5), 255);
  LayerMask no_sel = make_layer_mask(MaskSource::Selection, nullptr, w, h, pool());
  CHECK_EQ(static_cast<int>(no_sel.value), 255);
  CHECK(stored_bounds(*no_sel.grid).empty());
  LayerMask no_sel_inv = make_layer_mask(MaskSource::SelectionInverse, nullptr, w, h, pool());
  CHECK_EQ(static_cast<int>(no_sel_inv.value), 0);
  CHECK(dense(no_sel_inv) == Bytes(sel.size(), 0));
}

TEST(mask_brush_golden_selection_and_reference) {
  const int w = 300;
  const int h = 300;
  StrokeParams p;
  p.color = {{0, 0, 0}};
  p.size = 20;
  p.hardness = 0.0f;
  p.dabs = {100.5f, 100.5f};
  LayerMask m = uniform_mask(w, h, 255);
  IRect r = apply_stroke_mask(m, p, pool());
  CHECK(r == (IRect{90, 90, 21, 21}));
  CHECK_EQ(layer_mask_at(m, 100, 100), 0);
  CHECK_EQ(layer_mask_at(m, 105, 100), 128);
  CHECK_EQ(layer_mask_at(m, 110, 100), 255);
  CHECK_EQ(layer_mask_at(m, 5, 5), 255);
  CHECK(m.grid->tile(1, 1) == nullptr);

  p.color = {{200, 100, 50}};
  p.hardness = 1.0f;
  LayerMask grey = uniform_mask(w, h, 255);
  apply_stroke_mask(grey, p, pool());
  CHECK_EQ(layer_mask_at(grey, 100, 100), 124);

  p.color = {{0, 0, 0}};
  SelectionPtr k128 = selection_from(w, h, Bytes(static_cast<std::size_t>(w) * h, 128));
  LayerMask sel = uniform_mask(w, h, 255);
  apply_stroke_mask(sel, p, pool(), k128.get());
  CHECK_EQ(layer_mask_at(sel, 100, 100), 127);

  Bytes left(static_cast<std::size_t>(w) * h, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < 100; ++x) {
      left[idx(w, x, y)] = 255;
    }
  }
  SelectionPtr ls = selection_from(w, h, left);
  LayerMask clipped = uniform_mask(w, h, 255);
  IRect cr = apply_stroke_mask(clipped, p, pool(), ls.get());
  CHECK(cr == (IRect{90, 90, 10, 21}));
  CHECK_EQ(layer_mask_at(clipped, 99, 100), 0);
  CHECK_EQ(layer_mask_at(clipped, 100, 100), 255);

  StrokeParams e = p;
  e.eraser = true;
  LayerMask erased = uniform_mask(w, h, 255);
  apply_stroke_mask(erased, e, pool());
  LayerMask brushed = uniform_mask(w, h, 255);
  apply_stroke_mask(brushed, p, pool());
  CHECK(dense(erased) == dense(brushed));

  std::mt19937 rng(23);
  const int rw = 600;
  const int rh = 560;
  Bytes values = random_bytes(rng, static_cast<std::size_t>(rw) * rh);
  for (int y = 0; y < rh; ++y) {
    for (int x = 300; x < rw; ++x) {
      values[idx(rw, x, y)] = 200;
    }
  }
  Bytes km(static_cast<std::size_t>(rw) * rh);
  for (auto &v : km) {
    v = static_cast<std::uint8_t>(rng() % 3 == 0 ? 0 : rng() % 256);
  }
  SelectionPtr rsel = selection_from(rw, rh, km);
  for (int pass = 0; pass < 2; ++pass) {
    LayerMask rm = mask_from(rw, rh, values, 200);
    StrokeParams q;
    q.color = {{30, 200, 90}};
    q.size = 90;
    q.hardness = 0.4f;
    q.opacity = 0.8f;
    q.flow = 0.6f;
    for (int i = 0; i < 14; ++i) {
      q.dabs.push_back(static_cast<float>(rng() % 6000) / 10.0f);
      q.dabs.push_back(static_cast<float>(rng() % 5600) / 10.0f);
    }
    const Mask *selm = pass == 0 ? nullptr : rsel.get();
    apply_stroke_mask(rm, q, pool(), selm);
    Bytes got = dense(rm);
    float r0 = brush_radius(q.size);
    float inner = brush_inner(r0, q.hardness);
    float g = mask_grey(30, 200, 90);
    int wrong = 0;
    for (int y = 0; y < rh; ++y) {
      for (int x = 0; x < rw; ++x) {
        float prod = 1.0f;
        for (std::size_t i = 0; i < q.dabs.size(); i += 2) {
          float dx = (static_cast<float>(x) + 0.5f) - q.dabs[i];
          float dy = (static_cast<float>(y) + 0.5f) - q.dabs[i + 1];
          float d = std::sqrt(dx * dx + dy * dy) / r0;
          prod = prod * (1.0f - q.flow * brush_falloff(d, inner));
        }
        float s = (1.0f - prod) * q.opacity;
        if (selm) {
          s = s * unorm8(km[idx(rw, x, y)]);
        }
        std::uint8_t n = values[idx(rw, x, y)];
        std::uint8_t expect = s == 0.0f ? n : quantize8(mask_paint(unorm8(n), g, s));
        wrong += expect != got[idx(rw, x, y)] ? 1 : 0;
      }
    }
    CHECK_EQ(wrong, 0);
  }
}

TEST(mask_fill_gradient_invert_goldens) {
  const int w = 300;
  const int h = 260;
  const IRect canvas{0, 0, w, h};
  LayerMask black = uniform_mask(w, h, 255);
  IRect r = apply_mask_lut(black, canvas, fill_mask_lut({0, 0, 0, 255}), nullptr, true, pool());
  CHECK(r == canvas);
  CHECK_EQ(static_cast<int>(black.value), 0);
  CHECK(stored_bounds(*black.grid).empty());

  LayerMask hidden = uniform_mask(w, h, 0);
  apply_mask_lut(hidden, canvas, fill_mask_lut({255, 255, 255, 128}), nullptr, true, pool());
  CHECK_EQ(static_cast<int>(hidden.value), 128);

  LayerMask part = uniform_mask(w, h, 0);
  IRect pr = apply_mask_lut(part, {10, 20, 30, 40}, fill_mask_lut({255, 255, 255, 255}), nullptr, false, pool());
  CHECK(pr == (IRect{10, 20, 30, 40}));
  CHECK_EQ(static_cast<int>(part.value), 0);
  CHECK_EQ(layer_mask_at(part, 10, 20), 255);
  CHECK_EQ(layer_mask_at(part, 39, 59), 255);
  CHECK_EQ(layer_mask_at(part, 40, 59), 0);
  CHECK_EQ(layer_mask_at(part, 9, 20), 0);

  Bytes km(static_cast<std::size_t>(w) * h, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 100; x < 200; ++x) {
      km[idx(w, x, y)] = 128;
    }
  }
  SelectionPtr half = selection_from(w, h, km);
  LayerMask sel_fill = uniform_mask(w, h, 0);
  IRect sr = apply_mask_lut(sel_fill, canvas, fill_mask_lut({255, 255, 255, 128}), half.get(), false, pool());
  CHECK(sr == (IRect{100, 0, 100, h}));
  CHECK_EQ(layer_mask_at(sel_fill, 150, 10), 64);
  CHECK_EQ(layer_mask_at(sel_fill, 99, 10), 0);
  CHECK_EQ(static_cast<int>(sel_fill.value), 0);
  LayerMask sel_black = uniform_mask(w, h, 255);
  apply_mask_lut(sel_black, canvas, fill_mask_lut({0, 0, 0, 255}), half.get(), false, pool());
  CHECK_EQ(layer_mask_at(sel_black, 150, 10), 127);
  CHECK_EQ(layer_mask_at(sel_black, 250, 10), 255);

  AdjustParams inv;
  inv.kind = AdjustKind::Invert;
  LayerMask painted = uniform_mask(w, h, 255);
  apply_mask_lut(painted, {0, 0, 50, 50}, fill_mask_lut({0, 0, 0, 255}), nullptr, false, pool());
  apply_mask_lut(painted, canvas, adjust_mask_lut(inv, pool()), nullptr, true, pool());
  CHECK_EQ(static_cast<int>(painted.value), 0);
  CHECK_EQ(layer_mask_at(painted, 10, 10), 255);
  CHECK_EQ(layer_mask_at(painted, 60, 60), 0);
  CHECK(painted.grid->tile(1, 0) == nullptr);
  LayerMask inv_sel = uniform_mask(w, h, 255);
  apply_mask_lut(inv_sel, canvas, adjust_mask_lut(inv, pool()), half.get(), false, pool());
  CHECK_EQ(layer_mask_at(inv_sel, 150, 10), 127);
  CHECK_EQ(layer_mask_at(inv_sel, 50, 10), 255);
  AdjustParams thr;
  thr.kind = AdjustKind::Threshold;
  thr.level = 100;
  Bytes ramp(static_cast<std::size_t>(w) * h);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      ramp[idx(w, x, y)] = static_cast<std::uint8_t>(x % 256);
    }
  }
  LayerMask th = mask_from(w, h, ramp, 0);
  apply_mask_lut(th, canvas, adjust_mask_lut(thr, pool()), nullptr, true, pool());
  CHECK_EQ(layer_mask_at(th, 99, 0), 0);
  CHECK_EQ(layer_mask_at(th, 100, 0), 255);

  GradientParams gp;
  gp.x0 = 10.5f;
  gp.y0 = 1.0f;
  gp.x1 = 210.5f;
  gp.y1 = 1.0f;
  gp.from = {0, 0, 0, 255};
  gp.to = {255, 255, 255, 255};
  LayerMask gm = uniform_mask(w, h, 255);
  apply_gradient_mask(gm, gp, pool());
  CHECK_EQ(layer_mask_at(gm, 0, 5), 0);
  CHECK_EQ(layer_mask_at(gm, 60, 5), 64);
  CHECK_EQ(layer_mask_at(gm, 110, 5), 128);
  CHECK_EQ(layer_mask_at(gm, 299, 5), 255);
  gp.from = {255, 0, 0, 255};
  gp.to = {0, 0, 255, 255};
  LayerMask cm = uniform_mask(w, h, 255);
  apply_gradient_mask(cm, gp, pool());
  CHECK_EQ(layer_mask_at(cm, 0, 5), 76);
  CHECK_EQ(layer_mask_at(cm, 110, 5), 53);
  CHECK_EQ(layer_mask_at(cm, 299, 5), 29);
  gp.from = {0, 0, 0, 255};
  gp.to = {0, 0, 0, 0};
  gp.opacity = 0.5f;
  gp.has_clip = true;
  gp.clip = {0, 0, 300, 10};
  LayerMask fade = uniform_mask(w, h, 255);
  apply_gradient_mask(fade, gp, pool(), half.get());
  float t = ((105.5f - 10.5f) * 200.0f + (5.5f - 1.0f) * 0.0f) / (200.0f * 200.0f + 0.0f * 0.0f);
  float cover = (1.0f * (1.0f - t) + 0.0f * t) * 0.5f;
  cover = cover * unorm8(128);
  CHECK_EQ(layer_mask_at(fade, 105, 5), quantize8(mask_paint(1.0f, 0.0f, cover)));
  CHECK(layer_mask_at(fade, 105, 5) > 128 && layer_mask_at(fade, 105, 5) < 255);
  CHECK_EQ(layer_mask_at(fade, 50, 5), 255);
  CHECK_EQ(layer_mask_at(fade, 150, 20), 255);
}

TEST(mask_apply_multiplies_alpha) {
  const int w = 520;
  const int h = 300;
  std::mt19937 rng(9);
  Bytes base = random_bytes(rng, static_cast<std::size_t>(w) * h * 4);
  Bytes values(static_cast<std::size_t>(w) * h, 255);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < 200; ++x) {
      values[idx(w, x, y)] = static_cast<std::uint8_t>(rng() % 256);
    }
  }
  values[idx(w, 10, 10)] = 128;
  base[idx(w, 10, 10) * 4 + 3] = 200;
  values[idx(w, 11, 10)] = 128;
  base[idx(w, 11, 10) * 4 + 3] = 255;
  LayerMask m = mask_from(w, h, values, 255);
  Raster layer = from_pixels(w, h, base);
  Raster original = layer;
  IRect r = apply_mask_to_alpha(layer, m, pool());
  CHECK(r == (IRect{0, 0, 256, 256}) || r == (IRect{0, 0, 256, 300}));
  Bytes got = dump(layer);
  CHECK_EQ(px(got, w, 10, 10, 3), 100);
  CHECK_EQ(px(got, w, 11, 10, 3), 128);
  int wrong = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::uint8_t *s = base.data() + idx(w, x, y) * 4;
      std::uint8_t n = values[idx(w, x, y)];
      std::uint8_t a = s[3] == 0 || n == 255 ? s[3] : quantize8(unorm8(s[3]) * unorm8(n));
      const std::uint8_t *g = got.data() + idx(w, x, y) * 4;
      wrong += g[0] != s[0] || g[1] != s[1] || g[2] != s[2] || g[3] != a ? 1 : 0;
    }
  }
  CHECK_EQ(wrong, 0);
  CHECK(layer.shares_tile(original, 1, 0));
  CHECK(layer.shares_tile(original, 2, 1));
  CHECK(!layer.shares_tile(original, 0, 0));
  LayerMask reveal = uniform_mask(w, h, 255);
  Raster untouched = original;
  CHECK(apply_mask_to_alpha(untouched, reveal, pool()).empty());
  CHECK(dump(untouched) == base);
}

TEST(mask_shift_translate_and_canvas_resize) {
  const int w = 600;
  const int h = 520;
  std::mt19937 rng(3);
  Bytes values(static_cast<std::size_t>(w) * h, 255);
  for (int y = 100; y < 300; ++y) {
    for (int x = 150; x < 420; ++x) {
      values[idx(w, x, y)] = static_cast<std::uint8_t>(rng() % 256);
    }
  }
  LayerMask m = mask_from(w, h, values, 255);
  const int shifts[][4] = {{40, -30, w, h}, {-170, 77, w, h}, {256, 256, w, h}, {0, 0, 900, 700}, {131, 7, 400, 410}};
  for (const auto &s : shifts) {
    MaskPtr out = shift_mask(*m.grid, m.value, s[2], s[3], s[0], s[1], pool());
    LayerMask o{out, m.value, true, 0};
    Bytes got = dense(o);
    int wrong = 0;
    for (int y = 0; y < s[3]; ++y) {
      for (int x = 0; x < s[2]; ++x) {
        int sx = x - s[0];
        int sy = y - s[1];
        std::uint8_t expect = sx < 0 || sy < 0 || sx >= w || sy >= h ? 255 : values[idx(w, sx, sy)];
        wrong += got[idx(s[2], x, y)] != expect ? 1 : 0;
      }
    }
    CHECK_EQ(wrong, 0);
    if (s[0] == 256) {
      CHECK(out->tile_ptr(1, 1) == m.grid->tile_ptr(0, 0));
    }
  }
  LayerMask hidden = mask_from(w, h, values, 255);
  hidden.value = 9;
  MaskPtr grown = shift_mask(*hidden.grid, 9, 700, 600, 50, 40, pool());
  LayerMask g{grown, 9, true, 0};
  CHECK_EQ(layer_mask_at(g, 10, 10), 9);
  CHECK_EQ(layer_mask_at(g, 690, 590), 9);
  CHECK_EQ(layer_mask_at(g, 60, 50), 255);
}

TEST(mask_resample_and_transform) {
  Bytes two(static_cast<std::size_t>(2) * 2);
  two = {0, 255, 0, 255};
  LayerMask small = mask_from(2, 2, two, 0);
  MaskPtr up = resample_mask(*small.grid, 0, 4, 4, Resample::Bilinear, pool());
  LayerMask u{up, 0, true, 0};
  CHECK_EQ(layer_mask_at(u, 0, 0), 0);
  CHECK_EQ(layer_mask_at(u, 1, 0), 64);
  CHECK_EQ(layer_mask_at(u, 2, 3), 191);
  CHECK_EQ(layer_mask_at(u, 3, 1), 255);
  Bytes four = {10, 20, 30, 40};
  LayerMask row = mask_from(4, 1, four, 0);
  MaskPtr down = resample_mask(*row.grid, 0, 2, 1, Resample::Nearest, pool());
  LayerMask d{down, 0, true, 0};
  CHECK_EQ(layer_mask_at(d, 0, 0), 20);
  CHECK_EQ(layer_mask_at(d, 1, 0), 40);

  const int w = 700;
  const int h = 530;
  Bytes values(static_cast<std::size_t>(w) * h, 200);
  for (int y = 300; y < 420; ++y) {
    for (int x = 400; x < 600; ++x) {
      values[idx(w, x, y)] = 30;
    }
  }
  LayerMask m = mask_from(w, h, values, 200);
  for (Resample mode : {Resample::Nearest, Resample::Bilinear, Resample::Bicubic}) {
    MaskPtr rs = resample_mask(*m.grid, 200, 350, 265, mode, pool());
    LayerMask r{rs, 200, true, 0};
    CHECK_EQ(layer_mask_at(r, 10, 10), 200);
    CHECK_EQ(layer_mask_at(r, 250, 180), 30);
    CHECK(rs->tile(1, 1) == nullptr);
  }

  Bytes cols(static_cast<std::size_t>(64) * 64, 0);
  for (int y = 0; y < 64; ++y) {
    for (int x = 20; x < 40; ++x) {
      cols[idx(64, x, y)] = 255;
    }
  }
  LayerMask c = mask_from(64, 64, cols, 0);
  MaskPtr half = transform_mask(*c.grid, 0, {1, 0, 0, 1, 0.5, 0}, Resample::Bilinear, pool());
  LayerMask hm{half, 0, true, 0};
  CHECK_EQ(layer_mask_at(hm, 19, 5), 0);
  CHECK_EQ(layer_mask_at(hm, 20, 5), 128);
  CHECK_EQ(layer_mask_at(hm, 21, 5), 255);
  CHECK_EQ(layer_mask_at(hm, 39, 5), 255);
  CHECK_EQ(layer_mask_at(hm, 40, 5), 128);
  CHECK_EQ(layer_mask_at(hm, 41, 5), 0);

  Bytes left(static_cast<std::size_t>(64) * 64, 255);
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 10; ++x) {
      left[idx(64, x, y)] = 0;
    }
  }
  LayerMask l = mask_from(64, 64, left, 255);
  MaskPtr shifted = transform_mask(*l.grid, 255, {1, 0, 0, 1, -0.5, 0}, Resample::Bilinear, pool());
  LayerMask sm{shifted, 255, true, 0};
  CHECK_EQ(layer_mask_at(sm, 8, 5), 0);
  CHECK_EQ(layer_mask_at(sm, 9, 5), 128);
  CHECK_EQ(layer_mask_at(sm, 63, 5), 255);
  CHECK_EQ(layer_mask_at(sm, 63, 63), 255);

  Bytes asym(static_cast<std::size_t>(300) * 280, 0);
  for (int y = 0; y < 280; ++y) {
    for (int x = 0; x < 300; ++x) {
      asym[idx(300, x, y)] = static_cast<std::uint8_t>((x * 3 + y * 5) % 256);
    }
  }
  LayerMask a = mask_from(300, 280, asym, 0);
  a.value = 77;
  a.grid = grid_from(300, 280, asym, 77);
  MaskPtr rot = transform_mask(*a.grid, 77, {0, 1, -1, 0, 280, 0}, Resample::Nearest, pool());
  LayerMask ro{rot, 77, true, 0};
  Bytes got = dense(ro);
  int wrong = 0;
  for (int y = 0; y < 280; ++y) {
    for (int x = 0; x < 300; ++x) {
      int sx = y;
      int sy = 279 - x;
      std::uint8_t expect = sx >= 0 && sx < 300 && sy >= 0 && sy < 280 ? asym[idx(300, sx, sy)] : 77;
      wrong += got[idx(300, x, y)] != expect ? 1 : 0;
    }
  }
  CHECK_EQ(wrong, 0);
}

TEST(mask_merge_and_composite_with_masked_tiles) {
  const int w = 300;
  const int h = 300;
  Raster lower = from_pixels(w, h, solid(w, h, {255, 255, 255, 255}));
  Raster upper = from_pixels(w, h, solid(w, h, {0, 0, 255, 200}));
  Bytes values(static_cast<std::size_t>(w) * h, 255);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < 100; ++x) {
      values[idx(w, x, y)] = static_cast<std::uint8_t>(x * 2);
    }
  }
  LayerMask m = mask_from(w, h, values, 255);
  Bytes expected =
      composite({{&lower, 1.0f, BlendMode::Normal}, {&upper, 0.7f, BlendMode::Multiply, m.grid.get(), m.value}}, w, h);
  Raster merged = lower;
  merge_onto(merged, upper, 0.7f, BlendMode::Multiply, pool(), m.grid.get(), m.value);
  CHECK(dump(merged) == expected);
  CHECK_EQ(px(expected, w, 0, 0, 0), 255);
}

TEST(move_pixels_goldens) {
  const int w = 100;
  const int h = 60;
  Bytes base = solid(w, h, {0, 0, 255, 255});
  for (int y = 10; y < 20; ++y) {
    for (int x = 10; x < 20; ++x) {
      std::uint8_t *p = base.data() + idx(w, x, y) * 4;
      p[0] = 255;
      p[2] = 0;
    }
  }
  Bytes km(static_cast<std::size_t>(w) * h, 0);
  for (int y = 10; y < 20; ++y) {
    for (int x = 10; x < 20; ++x) {
      km[idx(w, x, y)] = 255;
    }
  }
  SelectionPtr sel = selection_from(w, h, km);
  Raster layer = from_pixels(w, h, base);
  IRect r = move_pixels(layer, *sel, 30, 0, nullptr, pool());
  CHECK(r == (IRect{10, 10, 40, 10}));
  Bytes got = dump(layer);
  CHECK_EQ(px(got, w, 15, 15, 3), 0);
  CHECK_EQ(px(got, w, 15, 15, 0), 255);
  CHECK_EQ(px(got, w, 45, 15, 0), 255);
  CHECK_EQ(px(got, w, 45, 15, 2), 0);
  CHECK_EQ(px(got, w, 45, 15, 3), 255);
  CHECK_EQ(px(got, w, 39, 15, 2), 255);
  CHECK_EQ(px(got, w, 50, 15, 2), 255);
  CHECK(std::equal(got.begin(), got.begin() + static_cast<std::ptrdiff_t>(idx(w, 0, 10) * 4), base.begin()));

  Raster filled = from_pixels(w, h, base);
  const Rgba8 white{{255, 255, 255, 255}};
  move_pixels(filled, *sel, 30, 0, &white, pool());
  Bytes fg = dump(filled);
  CHECK_EQ(px(fg, w, 15, 15, 0), 255);
  CHECK_EQ(px(fg, w, 15, 15, 1), 255);
  CHECK_EQ(px(fg, w, 15, 15, 2), 255);
  CHECK_EQ(px(fg, w, 15, 15, 3), 255);
  CHECK_EQ(px(fg, w, 45, 15, 1), 0);

  Bytes k128(static_cast<std::size_t>(w) * h, 0);
  for (int y = 10; y < 20; ++y) {
    for (int x = 10; x < 30; ++x) {
      k128[idx(w, x, y)] = 128;
    }
  }
  SelectionPtr soft = selection_from(w, h, k128);
  Bytes blue = solid(w, h, {0, 0, 255, 255});
  Bytes redblock = blue;
  for (int y = 10; y < 20; ++y) {
    for (int x = 10; x < 20; ++x) {
      std::uint8_t *p = redblock.data() + idx(w, x, y) * 4;
      p[0] = 255;
      p[2] = 0;
    }
  }
  Raster s1 = from_pixels(w, h, blue);
  move_pixels(s1, *soft, 15, 0, nullptr, pool());
  Bytes g1 = dump(s1);
  CHECK_EQ(px(g1, w, 11, 15, 3), 127);
  CHECK_EQ(px(g1, w, 11, 15, 2), 255);
  Raster s2 = from_pixels(w, h, redblock);
  move_pixels(s2, *soft, 15, 0, nullptr, pool());
  Bytes g2 = dump(s2);
  CHECK_EQ(px(g2, w, 27, 15, 0), 171);
  CHECK_EQ(px(g2, w, 27, 15, 1), 0);
  CHECK_EQ(px(g2, w, 27, 15, 2), 84);
  CHECK_EQ(px(g2, w, 27, 15, 3), 191);
  CHECK_EQ(px(g2, w, 31, 15, 0), 128);
  CHECK_EQ(px(g2, w, 31, 15, 2), 127);
  CHECK_EQ(px(g2, w, 31, 15, 3), 255);
  Raster s3 = from_pixels(w, h, redblock);
  move_pixels(s3, *soft, 15, 0, &white, pool());
  Bytes g3 = dump(s3);
  CHECK_EQ(px(g3, w, 27, 15, 0), 192);
  CHECK_EQ(px(g3, w, 27, 15, 1), 64);
  CHECK_EQ(px(g3, w, 27, 15, 2), 127);
  CHECK_EQ(px(g3, w, 27, 15, 3), 255);

  Raster off = from_pixels(w, h, base);
  IRect ro = move_pixels(off, *sel, -15, 0, nullptr, pool());
  CHECK(ro == (IRect{0, 10, 20, 10}));
  Bytes go = dump(off);
  CHECK_EQ(px(go, w, 4, 15, 0), 255);
  CHECK_EQ(px(go, w, 4, 15, 2), 0);
  CHECK_EQ(px(go, w, 5, 15, 2), 255);
  CHECK_EQ(px(go, w, 12, 15, 3), 0);

  std::mt19937 rng(41);
  const int rw = 620;
  const int rh = 540;
  Bytes noise = random_bytes(rng, static_cast<std::size_t>(rw) * rh * 4);
  for (std::size_t i = 0; i < noise.size(); i += 4) {
    if (rng() % 6 == 0) {
      noise[i + 3] = 0;
    }
  }
  SelectionShape shape;
  shape.kind = ShapeKind::Ellipse;
  shape.x = 120;
  shape.y = 90;
  shape.w = 330;
  shape.h = 260;
  SelectionPtr feathered =
      apply_coverage(nullptr, rasterize_shape(shape, true, rw, rh, pool()), 12.0, SelectMode::Replace, pool());
  Bytes fk = dense_sel(*feathered);
  const int moves[][2] = {{37, -21}, {-300, 260}, {500, 0}};
  for (const auto &mv : moves) {
    for (int with_fill = 0; with_fill < 2; ++with_fill) {
      const Rgba8 fill{{12, 200, 99, 230}};
      Raster layer2 = from_pixels(rw, rh, noise);
      move_pixels(layer2, *feathered, mv[0], mv[1], with_fill ? &fill : nullptr, pool());
      Bytes res = dump(layer2);
      int wrong = 0;
      for (int y = 0; y < rh; ++y) {
        for (int x = 0; x < rw; ++x) {
          const std::uint8_t *d = noise.data() + idx(rw, x, y) * 4;
          int sx = x - mv[0];
          int sy = y - mv[1];
          bool in = sx >= 0 && sy >= 0 && sx < rw && sy < rh;
          const std::uint8_t zero[4] = {0, 0, 0, 0};
          const std::uint8_t *s = in ? noise.data() + idx(rw, sx, sy) * 4 : zero;
          std::uint8_t kp = fk[idx(rw, x, y)];
          std::uint8_t ks = in ? fk[idx(rw, sx, sy)] : 0;
          std::uint8_t expect[4];
          std::memcpy(expect, d, 4);
          float k = unorm8(kp);
          float af = unorm8(s[3]) * unorm8(ks);
          if (!(kp == 0 && af == 0.0f)) {
            float al = unorm8(d[3]);
            float ch[3];
            float ah;
            if (with_fill) {
              float fa = unorm8(fill[3]);
              ah = al + (fa - al) * k;
              for (int ci = 0; ci < 3; ++ci) {
                ch[ci] =
                    ah > 0.0f
                        ? (unorm8(d[ci]) * al * (1.0f - k) + unorm8(fill[static_cast<std::size_t>(ci)]) * fa * k) / ah
                        : 0.0f;
              }
            } else {
              ah = al * (1.0f - k);
              for (int ci = 0; ci < 3; ++ci) {
                ch[ci] = unorm8(d[ci]);
              }
            }
            if (af == 0.0f) {
              for (int ci = 0; ci < 3; ++ci) {
                expect[ci] = with_fill ? quantize8(ch[ci]) : d[ci];
              }
              expect[3] = quantize8(ah);
            } else {
              float a = af + ah * (1.0f - af);
              for (int ci = 0; ci < 3; ++ci) {
                expect[ci] = quantize8(a > 0.0f ? (unorm8(s[ci]) * af + ch[ci] * ah * (1.0f - af)) / a : 0.0f);
              }
              expect[3] = quantize8(a);
            }
          }
          wrong += std::memcmp(expect, res.data() + idx(rw, x, y) * 4, 4) != 0 ? 1 : 0;
        }
      }
      CHECK_EQ(wrong, 0);
    }
  }
}

TEST(mask_transform_matches_naive_reference) {
  const int w = 900;
  const int h = 800;
  Bytes values(static_cast<std::size_t>(w) * h, 0);
  for (int y = 100; y < 700; ++y) {
    for (int x = 100; x < 800; ++x) {
      values[idx(w, x, y)] = static_cast<std::uint8_t>(x < 760 ? 255 : (x * 13 + y * 7) % 256);
    }
  }
  LayerMask m = mask_from(w, h, values, 0);
  const double r = 10.0 * 3.14159265358979323846 / 180.0;
  Affine a;
  a.a = std::cos(r) * 0.9;
  a.b = std::sin(r) * 0.9;
  a.c = -std::sin(r) * 0.9;
  a.d = std::cos(r) * 0.9;
  a.e = 120.0;
  a.f = -40.0;
  for (Resample mode : {Resample::Bilinear, Resample::Bicubic}) {
    MaskPtr out = transform_mask(*m.grid, 0, a, mode, pool());
    LayerMask o{out, 0, true, 0};
    Bytes got = dense(o);
    CHECK(out->tile_ptr(1, 1) == full_mask_tile());
    InverseAffine inv = invert_affine(a);
    const double radius = mode == Resample::Bicubic ? 2.0 : 1.0;
    int off_by_one = 0;
    int worse = 0;
    for (int y = 0; y < h; y += 3) {
      for (int x = 0; x < w; x += 3) {
        double qx = inv.xx * (x + 0.5) + inv.xy * (y + 0.5) + inv.tx - 0.5;
        double qy = inv.yx * (x + 0.5) + inv.yy * (y + 0.5) + inv.ty - 0.5;
        double sx = 0.0;
        double sy = 0.0;
        double acc = 0.0;
        for (int j = static_cast<int>(std::ceil(qy - radius)); j <= static_cast<int>(std::floor(qy + radius)); ++j) {
          double wy = resample_kernel(mode, j - qy);
          sy += wy;
          for (int i = static_cast<int>(std::ceil(qx - radius)); i <= static_cast<int>(std::floor(qx + radius)); ++i) {
            double wx = resample_kernel(mode, i - qx);
            double v = i < 0 || j < 0 || i >= w || j >= h ? 0.0 : values[idx(w, i, j)] / 255.0;
            acc += wx * wy * v;
          }
        }
        for (int i = static_cast<int>(std::ceil(qx - radius)); i <= static_cast<int>(std::floor(qx + radius)); ++i) {
          sx += resample_kernel(mode, i - qx);
        }
        double v = acc / (sx * sy);
        int expect = static_cast<int>(std::floor(std::min(1.0, std::max(0.0, v)) * 255.0 + 0.5));
        int diff = std::abs(expect - static_cast<int>(got[idx(w, x, y)]));
        off_by_one += diff == 1 ? 1 : 0;
        worse += diff > 1 ? 1 : 0;
      }
    }
    CHECK_EQ(worse, 0);
    CHECK(off_by_one < 20);
  }
}

TEST(feathered_mask_that_blurs_to_nothing_shows_as_all_hidden) {
  ThreadPool pool(2);
  for (const double density : {1.0, 0.6}) {
    LayerMask mask;
    mask.grid = std::make_shared<const Mask>(40, 30);
    mask.value = 0;
    mask.feather = 3.0;
    mask.density = density;
    refresh_mask_display(mask, 40, 30, pool);
    REQUIRE(mask.shown != nullptr);
    LayerMask shown;
    shown.grid = mask.shown;
    shown.value = mask.shown_value;
    std::vector<std::uint8_t> bytes(40 * 30, 7);
    read_layer_mask(shown, {0, 0, 40, 30}, bytes.data(), 40, pool);
    const std::uint8_t expect = static_cast<std::uint8_t>(std::lround(255.0 - density * 255.0));
    CHECK(std::all_of(bytes.begin(), bytes.end(), [expect](std::uint8_t v) { return v == expect; }));
  }
}
