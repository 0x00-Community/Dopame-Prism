#include "harness.hpp"
#include "precision_ref.hpp"
#include "service_env.hpp"

#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

using namespace editor;
using precision_ref::Samples16;
using precision_ref::Stats;
using service_env::Call;
using service_env::Env;

namespace {

constexpr int kW = 300;
constexpr int kH = 200;

struct Planes {
  Raster hi;
  Raster lo;
};

Planes rasters_of(const Samples16 &s, int w, int h, ThreadPool &pool) {
  const precision_ref::Bytes p = precision_ref::planes(s);
  Planes out{Raster(w, h), Raster(w, h)};
  write_pixels(out.hi, 0, 0, p.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  write_plane(out.lo, 0, 0, p.data() + s.size(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return out;
}

Samples16 layer_samples(const Layer &l) {
  const int w = l.raster.width();
  const int h = l.raster.height();
  Samples16 out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
  const bool deep = l.low.width() == w && l.low.height() == h;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::uint8_t *hp = l.raster.pixel(x, y);
      const std::uint8_t *lp = deep ? l.low.pixel(x, y) : nullptr;
      for (int c = 0; c < 4; ++c) {
        const unsigned hi = hp ? hp[c] : 0u;
        const unsigned lo = lp ? lp[c] : hi;
        out[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4 +
            static_cast<std::size_t>(c)] = static_cast<std::uint16_t>((hi << 8) | lo);
      }
    }
  }
  return out;
}

const char *const kModes[] = {"normal", "multiply", "screen", "darken", "lighten", "difference"};

BlendMode mode_of(const std::string &name) {
  BlendMode m = BlendMode::Normal;
  parse_blend_mode(name, m);
  return m;
}

struct Opened {
  std::string id;
  std::string layer;
  std::uint64_t rev = 0;
};

Opened open_samples(Env &env, int w, int h, const Samples16 &s) {
  Call c = env.call("document.open", {{"asset_id", env.upload(precision_ref::pam16(w, h, s))}});
  Opened o;
  if (c.ok()) {
    o.id = c.result()["document_id"];
    o.layer = c.result()["nodes"][0]["id"];
    o.rev = c.result()["revision"];
  }
  return o;
}

bool commit(Env &env, Opened &o, Json ops, const precision_ref::Bytes &bin = {}) {
  Call c = env.commit(o.id, o.rev, std::move(ops), Json::object(), bin);
  if (c.ok()) {
    o.rev = c.result()["revision"];
  }
  return c.ok();
}

Json op(const char *name, const std::string &target, Json args) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

}

TEST(precision_composite_sixteen_bit_matches_float64) {
  ThreadPool pool(4);
  for (bool opaque : {true, false}) {
    const Samples16 bottom = precision_ref::noise(kW, kH, opaque ? 11u : 12u, !opaque);
    const Samples16 top = precision_ref::noise(kW, kH, 13u, true);
    const Planes b = rasters_of(bottom, kW, kH, pool);
    const Planes t = rasters_of(top, kW, kH, pool);
    for (const char *mode : kModes) {
      CompositeLayer lb{&b.hi, 1.0f, BlendMode::Normal};
      lb.low = &b.lo;
      CompositeLayer lt{&t.hi, 0.7f, mode_of(mode)};
      lt.low = &t.lo;
      std::vector<std::uint8_t> out(static_cast<std::size_t>(kW) * kH * 8);
      composite_region_deep({lb, lt}, {0, 0, kW, kH}, out.data(), static_cast<std::size_t>(kW) * 8, pool);
      Stats s;
      s.tolerance = 1.0;
      for (std::size_t p = 0; p < static_cast<std::size_t>(kW) * kH; ++p) {
        const auto want = precision_ref::over(mode, precision_ref::pixel(bottom, p), precision_ref::pixel(top, p), 0.7);
        for (std::size_t c = 0; c < 4; ++c) {
          const double got = (out[p * 8 + c] << 8) | out[p * 8 + 4 + c];
          if (want[3] * 65535.0 < 0.5 && c < 3) {
            continue;
          }
          s.add(got, want[c] * 65535.0);
        }
      }
      const std::string what = std::string("16-bit compositor, ") + mode + (opaque ? ", opaque base" : ", translucent base");
      s.print(what.c_str(), "LSB16");
      CHECK_EQ(s.over, std::size_t{0});
    }
  }
}

TEST(precision_eight_bit_exit_rounds_sixteen_bit_layers) {
  ThreadPool pool(4);
  const Samples16 bottom = precision_ref::noise(kW, kH, 21u, false);
  const Samples16 top = precision_ref::noise(kW, kH, 22u, true);
  const Planes b = rasters_of(bottom, kW, kH, pool);
  const Planes t = rasters_of(top, kW, kH, pool);
  for (const char *mode : {"normal", "multiply"}) {
    CompositeLayer lb{&b.hi, 1.0f, BlendMode::Normal};
    lb.low = &b.lo;
    CompositeLayer lt{&t.hi, 0.7f, mode_of(mode)};
    lt.low = &t.lo;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(kW) * kH * 4);
    composite_region({lb, lt}, {0, 0, kW, kH}, out.data(), static_cast<std::size_t>(kW) * 4, pool);
    Stats s;
    s.tolerance = 0.5 + 1e-3;
    std::size_t rounded = 0;
    for (std::size_t p = 0; p < static_cast<std::size_t>(kW) * kH; ++p) {
      const auto want = precision_ref::over(mode, precision_ref::pixel(bottom, p), precision_ref::pixel(top, p), 0.7);
      for (std::size_t c = 0; c < 4; ++c) {
        s.add(out[p * 4 + c], want[c] * 255.0);
        rounded += std::lround(want[c] * 255.0) == out[p * 4 + c] ? 1 : 0;
      }
    }
    const std::string what = std::string("8-bit exit of a 16-bit composite, ") + mode;
    s.print(what.c_str(), "LSB8");
    std::printf("    %zu of %zu samples equal round(reference * 255)\n", rounded, s.n);
    CHECK_EQ(s.over, std::size_t{0});
    CHECK(std::fabs(s.bias()) < 0.01);
  }
}

TEST(precision_eight_bit_exit_rounds_the_sixteen_bit_adjustment_result) {
  ThreadPool pool(4);
  const Samples16 bottom = precision_ref::noise(kW, kH, 23u, false);
  const Planes b = rasters_of(bottom, kW, kH, pool);
  AdjustParams curves;
  curves.kind = AdjustKind::Curves;
  for (int i = 0; i < 256; ++i) {
    curves.lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(std::lround(255.0 * std::sqrt(i / 255.0)));
  }
  AdjustParams levels;
  levels.kind = AdjustKind::Levels;
  levels.in_black = 20;
  levels.in_white = 60;
  for (const AdjustParams *adjust : {&curves, &levels}) {
    CompositeLayer lb{&b.hi, 1.0f, BlendMode::Normal};
    lb.low = &b.lo;
    CompositeLayer la;
    la.op = CompositeOp::Adjust;
    la.adjust = adjust;
    const std::vector<CompositeLayer> layers = {lb, la};
    std::vector<std::uint8_t> eight(static_cast<std::size_t>(kW) * kH * 4);
    composite_region(layers, {0, 0, kW, kH}, eight.data(), static_cast<std::size_t>(kW) * 4, pool);
    std::vector<std::uint8_t> wide(static_cast<std::size_t>(kW) * kH * 8);
    composite_region_deep(layers, {0, 0, kW, kH}, wide.data(), static_cast<std::size_t>(kW) * 8, pool);
    Stats s;
    s.tolerance = 0.5 + 0.5 / 257.0 + 1e-3;
    for (std::size_t p = 0; p < static_cast<std::size_t>(kW) * kH; ++p) {
      for (std::size_t c = 0; c < 4; ++c) {
        s.add(eight[p * 4 + c], ((wide[p * 8 + c] << 8) | wide[p * 8 + 4 + c]) / 257.0);
      }
    }
    const std::string what = std::string("8-bit exit against the 16-bit compositor, ") +
                             (adjust == &curves ? "square-root Curves" : "Levels 20..60");
    s.print(what.c_str(), "LSB8");
    CHECK_EQ(s.over, std::size_t{0});
  }
}

TEST(precision_sixteen_bit_threshold_matches_photoshop_on_fifteen_bit_values) {
  ThreadPool pool(1);
  struct Case {
    std::uint16_t rgb[3];
    int level;
    bool white;
  };
  const Case cases[] = {
      {{28014, 29042, 36493}, 115, false}, {{27756, 29042, 37265}, 115, true},
      {{12336, 16448, 18248}, 60, false},  {{20560, 13622, 11052}, 60, true},
      {{44203, 44203, 44203}, 172, true},  {{43947, 43947, 43947}, 172, false},
      {{48059, 65535, 59109}, 232, false}, {{65535, 57825, 53199}, 232, true},
  };
  int wrong = 0;
  for (const Case &k : cases) {
    Samples16 one(4, 65535);
    for (int c = 0; c < 3; ++c) {
      one[static_cast<std::size_t>(c)] = k.rgb[c];
    }
    const Planes b = rasters_of(one, 1, 1, pool);
    AdjustParams threshold;
    threshold.kind = AdjustKind::Threshold;
    threshold.level = k.level;
    CompositeLayer lb{&b.hi, 1.0f, BlendMode::Normal};
    lb.low = &b.lo;
    CompositeLayer la;
    la.op = CompositeOp::Adjust;
    la.adjust = &threshold;
    std::uint8_t wide[8] = {};
    composite_region_deep({lb, la}, {0, 0, 1, 1}, wide, 8, pool);
    std::uint8_t eight[4] = {};
    composite_region({lb, la}, {0, 0, 1, 1}, eight, 4, pool);
    const bool white16 = wide[0] == 255 && wide[4] == 255;
    const bool white8 = eight[0] == 255;
    wrong += white16 != k.white ? 1 : 0;
    wrong += white8 != k.white ? 1 : 0;
  }
  CHECK_EQ(wrong, 0);
}

TEST(precision_sixteen_bit_posterize_matches_photoshop_on_sixteen_bit_values) {
  ThreadPool pool(1);
  int wrong = 0;
  int cases = 0;
  for (const int levels : {3, 4, 7, 21}) {
    for (int k = 1; k < levels; ++k) {
      const int edge = (k * 65536 + levels - 1) / levels;
      for (const int v : {edge - 1, edge}) {
        Samples16 one(4, 65535);
        for (int c = 0; c < 3; ++c) {
          one[static_cast<std::size_t>(c)] = static_cast<std::uint16_t>(v);
        }
        const Planes b = rasters_of(one, 1, 1, pool);
        AdjustParams posterize;
        posterize.kind = AdjustKind::Posterize;
        posterize.posterize = levels;
        CompositeLayer lb{&b.hi, 1.0f, BlendMode::Normal};
        lb.low = &b.lo;
        CompositeLayer la;
        la.op = CompositeOp::Adjust;
        la.adjust = &posterize;
        std::uint8_t wide[8] = {};
        composite_region_deep({lb, la}, {0, 0, 1, 1}, wide, 8, pool);
        std::uint8_t eight[4] = {};
        composite_region({lb, la}, {0, 0, 1, 1}, eight, 4, pool);
        const int t = std::min(v * levels / 65536, levels - 1);
        const double want = 65535.0 * t / (levels - 1);
        const int got = (wide[0] << 8) | wide[4];
        wrong += std::abs(got - want) > 1.0 ? 1 : 0;
        wrong += std::abs(eight[0] - want / 257.0) > 0.5 + 1e-6 ? 1 : 0;
        ++cases;
      }
    }
  }
  std::printf("  %d posterize edges on 16-bit values: %d outputs off Photoshop's rule\n", cases, wrong);
  CHECK_EQ(wrong, 0);
}

TEST(precision_adjust_invert_and_levels_match_float64) {
  Env env;
  const int side = 256;
  const Samples16 source = precision_ref::noise(side, side, 31u, false);
  struct Case {
    const char *name;
    Json args;
    double (*ref)(double);
  };
  const Case cases[] = {
      {"invert", {{"kind", "invert"}}, [](double v) { return 1.0 - v; }},
      {"levels 20..230, gamma 1.6",
       {{"kind", "levels"}, {"in_black", 20}, {"in_white", 230}, {"gamma", 1.6}, {"out_black", 10}, {"out_white", 245}},
       [](double v) {
         double t = std::clamp((v - 20.0 / 255.0) / (210.0 / 255.0), 0.0, 1.0);
         t = t > 0.0 ? std::pow(t, 1.0 / 1.6) : 0.0;
         return 10.0 / 255.0 + (235.0 / 255.0) * t;
       }},
  };
  for (const Case &k : cases) {
    Opened o = open_samples(env, side, side, source);
    REQUIRE(!o.id.empty());
    REQUIRE(commit(env, o, {op("adjust.apply", o.layer, k.args)}));
    const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
    Stats s;
    s.tolerance = 2.0;
    for (std::size_t i = 0; i < got.size(); ++i) {
      const double want = i % 4 == 3 ? source[i] : k.ref(source[i] / 65535.0) * 65535.0;
      s.add(got[i], want);
    }
    s.print((std::string("adjust.apply ") + k.name).c_str(), "LSB16");
    CHECK_EQ(s.over, std::size_t{0});
  }
}

TEST(precision_levels_keep_the_ramp_on_a_sixteen_bit_band) {
  Env env;
  const int w = 4096;
  const Samples16 source = precision_ref::ramp(w, 1, 0x2000);
  Opened o = open_samples(env, w, 1, source);
  REQUIRE(!o.id.empty());
  const Json levels{{"kind", "levels"}, {"in_black", 32}, {"in_white", 47}};
  REQUIRE(commit(env, o, {op("adjust.apply", o.layer, levels)}));
  const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
  std::vector<long> mine;
  std::vector<long> reference;
  for (int x = 0; x < w; ++x) {
    mine.push_back(got[static_cast<std::size_t>(x) * 4]);
    const double t = std::clamp((source[static_cast<std::size_t>(x) * 4] / 65535.0 - 32.0 / 255.0) / (15.0 / 255.0), 0.0, 1.0);
    reference.push_back(std::lround(t * 65535.0));
  }
  const std::size_t have = precision_ref::distinct(mine);
  const std::size_t want = precision_ref::distinct(reference);
  std::printf("    levels on a 4096-value 16-bit ramp: %zu distinct outputs, float64 reference %zu (%.1f %%)\n", have, want,
              100.0 * static_cast<double>(have) / static_cast<double>(want));
  CHECK(have * 10 >= want * 9);
}

TEST(precision_merge_matches_float64) {
  Env env;
  const int side = 256;
  const Samples16 bottom = precision_ref::noise(side, side, 41u, false);
  const Samples16 top = precision_ref::noise(side, side, 42u, true);
  Opened o = open_samples(env, side, side, bottom);
  REQUIRE(!o.id.empty());
  const Json rect{{"x", 0}, {"y", 0}, {"w", side}, {"h", side}};
  REQUIRE(commit(env, o, {{{"op", "pixels.paste"}, {"args", {{"rect", rect}, {"name", "Top"}, {"index", 1}, {"depth", 16}}}}},
                 precision_ref::planes(top)));
  const std::string top_id = env.kernel.documents().get(o.id)->state.layers[1].id;
  REQUIRE(commit(env, o, {op("layer.blend.set", top_id, {{"mode", "screen"}}), op("layer.opacity.set", top_id, {{"opacity", 0.7}})}));
  REQUIRE(commit(env, o, {op("layer.merge", top_id, {{"with", {o.layer}}})}));
  const auto &layers = env.kernel.documents().get(o.id)->state.layers;
  REQUIRE(layers.size() == 1);
  const Samples16 got = layer_samples(layers[0]);
  Stats s;
  s.tolerance = 1.0;
  for (std::size_t p = 0; p < static_cast<std::size_t>(side) * side; ++p) {
    const auto want = precision_ref::over("screen", precision_ref::pixel(bottom, p), precision_ref::pixel(top, p), 0.7);
    for (std::size_t c = 0; c < 4; ++c) {
      s.add(got[p * 4 + c], want[c] * 65535.0);
    }
  }
  s.print("layer.merge, screen at 0.7", "LSB16");
  CHECK_EQ(s.over, std::size_t{0});
}

TEST(precision_mode_sixteen_to_eight_rounds) {
  Env env;
  const int side = 256;
  const Samples16 source = precision_ref::noise(side, side, 51u, true);
  Opened o = open_samples(env, side, side, source);
  REQUIRE(!o.id.empty());
  REQUIRE(commit(env, o, {{{"op", "image.mode"}, {"args", {{"depth", 8}}}}}));
  const Layer &l = env.kernel.documents().get(o.id)->state.layers[0];
  Stats s;
  s.tolerance = 0.5 + 1e-9;
  for (int y = 0; y < side; ++y) {
    for (int x = 0; x < side; ++x) {
      const std::uint8_t *p = l.raster.pixel(x, y);
      for (int c = 0; c < 4; ++c) {
        const std::size_t i = (static_cast<std::size_t>(y) * side + static_cast<std::size_t>(x)) * 4 + static_cast<std::size_t>(c);
        s.add(p ? p[c] : 0, source[i] / 65535.0 * 255.0);
      }
    }
  }
  s.print("image.mode 16 -> 8", "LSB8");
  CHECK_EQ(s.over, std::size_t{0});
}

namespace {

precision_ref::Bytes gray16_tiff_big_endian(int w, int h, const Samples16 &gray) {
  precision_ref::Bytes o = {'M', 'M', 0, 42, 0, 0, 0, 8};
  const auto u16 = [&](unsigned v) {
    o.push_back(static_cast<std::uint8_t>(v >> 8));
    o.push_back(static_cast<std::uint8_t>(v & 255u));
  };
  const auto u32 = [&](std::uint32_t v) {
    u16(v >> 16);
    u16(v & 0xFFFFu);
  };
  const std::uint32_t entries = 9;
  const std::uint32_t data_at = 8 + 2 + entries * 12 + 4;
  const std::uint32_t bytes = static_cast<std::uint32_t>(w * h * 2);
  u16(entries);
  const auto tag = [&](unsigned t, unsigned type, std::uint32_t count, std::uint32_t value) {
    u16(t);
    u16(type);
    u32(count);
    if (type == 3) {
      u16(value);
      u16(0);
    } else {
      u32(value);
    }
  };
  tag(256, 4, 1, static_cast<std::uint32_t>(w));
  tag(257, 4, 1, static_cast<std::uint32_t>(h));
  tag(258, 3, 1, 16);
  tag(259, 3, 1, 1);
  tag(262, 3, 1, 1);
  tag(273, 4, 1, data_at);
  tag(277, 3, 1, 1);
  tag(278, 4, 1, static_cast<std::uint32_t>(h));
  tag(279, 4, 1, bytes);
  u32(0);
  for (std::uint16_t v : gray) {
    u16(v);
  }
  return o;
}

std::vector<std::string> report_lines(const Json &report, const char *key) {
  std::vector<std::string> out;
  if (report.is_object() && report.contains(key)) {
    for (const Json &line : report[key]) {
      out.push_back(line.get<std::string>());
    }
  }
  return out;
}

bool has_line(const std::vector<std::string> &lines, const std::string &prefix) {
  return std::any_of(lines.begin(), lines.end(), [&](const std::string &l) { return l.rfind(prefix, 0) == 0; });
}

}

TEST(precision_tiff_sixteen_bit_round_trips_both_bytes) {
  Env env;
  const int side = 257;
  const Samples16 source = precision_ref::noise(side, side, 61u, true);
  Opened o = open_samples(env, side, side, source);
  REQUIRE(!o.id.empty());
  Call exported = env.call("document.export", {{"document_id", o.id}, {"format", "tiff"}});
  REQUIRE(exported.ok());
  CHECK(has_line(report_lines(exported.result()["export_report"], "preserved"), "16 bits per channel"));
  CHECK(report_lines(exported.result()["export_report"], "degraded").empty());
  const precision_ref::Bytes tiff = env.download(exported.result());
  Call reopened = env.call("document.open", {{"asset_id", env.upload(tiff)}});
  REQUIRE(reopened.ok());
  CHECK_EQ(reopened.result()["bit_depth"].get<int>(), 16);
  const Samples16 back = layer_samples(env.kernel.documents().get(reopened.result()["document_id"])->state.layers[0]);
  std::size_t off = 0;
  for (std::size_t i = 0; i < source.size(); ++i) {
    off += back[i] != source[i] ? 1 : 0;
  }
  std::printf("    16-bit TIFF export and open: %zu of %zu samples differ\n", off, source.size());
  CHECK_EQ(off, std::size_t{0});
  Call scaled = env.call("document.export", {{"document_id", o.id}, {"format", "tiff"}, {"scale", 0.5}});
  REQUIRE(scaled.ok());
  CHECK(has_line(report_lines(scaled.result()["export_report"], "degraded"), "16 bits per channel saved as 8 (the export is resized)"));

  Samples16 gray(static_cast<std::size_t>(side) * side);
  for (std::size_t i = 0; i < gray.size(); ++i) {
    gray[i] = source[i * 4];
  }
  Call g = env.call("document.open", {{"asset_id", env.upload(gray16_tiff_big_endian(side, side, gray))}});
  REQUIRE(g.ok());
  CHECK_EQ(g.result()["bit_depth"].get<int>(), 16);
  const Samples16 gback = layer_samples(env.kernel.documents().get(g.result()["document_id"])->state.layers[0]);
  std::size_t goff = 0;
  for (std::size_t i = 0; i < gray.size(); ++i) {
    goff += gback[i * 4] != gray[i] || gback[i * 4 + 1] != gray[i] || gback[i * 4 + 3] != 0xFFFF ? 1 : 0;
  }
  CHECK_EQ(goff, std::size_t{0});
}

TEST(precision_reports_declare_eight_bit_masks_channels_and_conversions) {
  Env env;
  const int side = 128;
  Opened o = open_samples(env, side, side, precision_ref::noise(side, side, 71u, false));
  REQUIRE(!o.id.empty());
  const std::string saved = "layer masks and alpha channels written at 16 bits from 8-bit values";
  REQUIRE(commit(env, o, {op("mask.add", o.layer, {{"from", "reveal_all"}})}));
  Call uniform = env.call("document.export", {{"document_id", o.id}, {"format", "psd"}});
  REQUIRE(uniform.ok());
  CHECK(!has_line(report_lines(uniform.result()["export_report"], "degraded"), saved));
  REQUIRE(commit(env, o, {op("mask.delete", o.layer, Json::object())}));
  REQUIRE(commit(env, o,
                 {{{"op", "selection.set"},
                   {"args", {{"mode", "replace"}, {"shape", {{"kind", "ellipse"}, {"x", 10}, {"y", 12}, {"w", 70}, {"h", 50}}}, {"antialias", true}}}}}));
  REQUIRE(commit(env, o, {op("mask.add", o.layer, {{"from", "selection"}})}));
  Call painted = env.call("document.export", {{"document_id", o.id}, {"format", "psd"}});
  REQUIRE(painted.ok());
  CHECK(has_line(report_lines(painted.result()["export_report"], "degraded"), saved));
  REQUIRE(commit(env, o, {{{"op", "channel.create"}, {"args", {{"name", "Alpha 1"}}}}}));
  Call psd = env.call("document.export", {{"document_id", o.id}, {"format", "psd"}});
  REQUIRE(psd.ok());
  CHECK(has_line(report_lines(psd.result()["export_report"], "degraded"), saved));
  Call reopened = env.call("document.open", {{"asset_id", env.upload(env.download(psd.result()))}});
  REQUIRE(reopened.ok());
  CHECK(has_line(report_lines(reopened.result()["import_report"], "degraded"),
                 "16-bit layer masks and alpha channels rounded to 8 bits per channel"));
  Call raw = env.call("document.export", {{"document_id", o.id}, {"format", "raw"}, {"alpha_channels", true}});
  REQUIRE(raw.ok());
  CHECK(has_line(report_lines(raw.result()["export_report"], "degraded"), "alpha channels written from 8-bit values"));

  REQUIRE(commit(env, o, {{{"op", "image.assign_profile"}, {"args", {{"profile", "adobe-rgb"}}}}}));
  Call png = env.call("document.export", {{"document_id", o.id}, {"format", "png"}, {"convert_srgb", false}});
  REQUIRE(png.ok());
  Call converted = env.call("document.open", {{"asset_id", env.upload(env.download(png.result()))}, {"profile_policy", "convert"}});
  REQUIRE(converted.ok());
  CHECK(has_line(report_lines(converted.result()["import_report"], "degraded"), "colors converted to sRGB at 8 bits per channel"));
  const Layer &l = env.kernel.documents().get(converted.result()["document_id"])->state.layers[0];
  const Samples16 got = layer_samples(l);
  std::size_t split = 0;
  for (std::uint16_t v : got) {
    split += (v >> 8) != (v & 255u) ? 1 : 0;
  }
  CHECK_EQ(split, std::size_t{0});
}
