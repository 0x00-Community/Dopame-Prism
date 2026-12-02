#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/png_codec.hpp"
#include "editor/document/args/adjust_args.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/blend.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr int kW = 72;
constexpr int kH = 24;

Json op(const char *name, const std::string &target, Json args) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

float hsl_part(float n, float h, float s, float l) {
  const float k = std::fmod(n + h / 30.0f, 12.0f);
  const float a = s * std::min(l, 1.0f - l);
  return l - a * std::max(-1.0f, std::min({k - 3.0f, 9.0f - k, 1.0f}));
}

Bytes colourful() {
  Bytes px(static_cast<std::size_t>(kW) * kH * 4);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const float h = static_cast<float>(x) * 360.0f / kW;
      const float s = y % 6 == 5 ? 0.0f : 1.0f - static_cast<float>(y % 6) * 0.18f;
      const float l = 0.15f + static_cast<float>(y / 6) * 0.22f;
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * kW + x) * 4;
      p[0] = quantize8(hsl_part(0.0f, h, s, l));
      p[1] = quantize8(hsl_part(8.0f, h, s, l));
      p[2] = quantize8(hsl_part(4.0f, h, s, l));
      p[3] = 255;
    }
  }
  return px;
}

Bytes png_of(const Bytes &px) {
  ByteBuffer png = encode_png(px.data(), kW, kH, static_cast<std::size_t>(kW) * 4, nullptr);
  return Bytes(png.data(), png.data() + png.size());
}

Json lut_json(int (*f)(int)) {
  Json out = Json::array();
  for (int i = 0; i < 256; ++i) {
    out.push_back(f(i));
  }
  return out;
}

std::vector<std::pair<std::string, Json>> cases() {
  return {
      {"curves",
       {{"kind", "curves"},
        {"lut", lut_json([](int v) { return std::min(255, v + 25); })},
        {"lut_red", lut_json([](int v) { return 255 - v; })},
        {"lut_blue", lut_json([](int v) { return v * v / 255; })}}},
      {"levels",
       {{"kind", "levels"},
        {"gamma", 1.2},
        {"red_in_black", 30},
        {"red_in_white", 220},
        {"red_gamma", 0.8},
        {"green_out_black", 40},
        {"blue_out_white", 180}}},
      {"hue_ranges",
       {{"kind", "hue_saturation"},
        {"hue", 10},
        {"reds_saturation", -70},
        {"greens_hue", 60},
        {"blues_lightness", 45},
        {"magentas_lightness", -40},
        {"cyans_from", 140},
        {"cyans_start", 170},
        {"cyans_end", 190},
        {"cyans_to", 230},
        {"cyans_saturation", 50}}},
      {"colorize", {{"kind", "hue_saturation"}, {"colorize", 1}, {"hue", 200}, {"saturation", 55}, {"lightness", 10}}},
      {"bw_tint", {{"kind", "black_white"}, {"tint", 1}, {"tint_r", 210}, {"tint_g", 150}, {"tint_b", 90}}},
  };
}

struct Doc {
  Env &env;
  std::string id;
  std::uint64_t rev = 0;

  Call commit(Json ops, const Bytes &binary = {}) {
    Call c = binary.empty() ? env.commit(id, rev, std::move(ops))
                            : env.commit(id, rev, std::move(ops), Json::object(), binary);
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }
  Json nodes() { return env.call("document.snapshot", {{"document_id", id}}).result()["nodes"]; }
  Bytes read(const char *method, Json payload) {
    payload["document_id"] = id;
    Call c = env.call(method, payload);
    return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  }
};

Bytes expected_rgb(const Bytes &base, const AdjustParams &p) {
  Bytes out = base;
  for (std::size_t i = 0; i < out.size(); i += 4) {
    float t[3];
    adjust_target(p, out.data() + i, t);
    for (std::size_t c = 0; c < 3; ++c) {
      out[i + c] = quantize8(t[c]);
    }
  }
  return out;
}

Bytes expected_grey(const Bytes &base, const AdjustParams &p) {
  const AdjustParams grey = composite_channel_only(p);
  Bytes out = base;
  for (std::uint8_t &v : out) {
    const std::uint8_t rgb[3] = {v, v, v};
    float t[3];
    adjust_target(grey, rgb, t);
    v = quantize8(t[0]);
  }
  return out;
}

int max_diff(const Bytes &a, const Bytes &b) {
  if (a.size() != b.size() || a.empty()) {
    return 999;
  }
  int worst = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    worst = std::max(worst, std::abs(int(a[i]) - int(b[i])));
  }
  return worst;
}

int run_case(const Json &adjust, const std::string &target, int depth) {
  Env env;
  Json snap = env.create(kW, kH);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  const Bytes base = colourful();
  if (!d.commit({op("pixels.clear", bg, Json::object())}).ok()) {
    return 901;
  }
  if (!d.commit({{{"op", "image.place"}, {"args", {{"name", "Photo"}, {"x", 0}, {"y", 0}, {"binary_index", 0}}}}},
                png_of(base))
           .ok()) {
    return 902;
  }
  const std::string photo = d.nodes().back()["id"];
  if (depth == 16 && !d.commit({op("image.mode", "", {{"depth", 16}})}).ok()) {
    return 903;
  }
  const Json whole{{"x", 0}, {"y", 0}, {"w", kW}, {"h", kH}};
  const AdjustParams p = parse_adjust(adjust);
  if (target == "layer" || target == "adjustment_layer") {
    const Bytes before = d.read("composite.read", Json::object());
    if (max_diff(before, base) > 1) {
      return 904;
    }
    Json args = adjust;
    const char *name = target == "layer" ? "adjust.apply" : "adjustment.create";
    const Call c = target == "layer" ? d.commit({op(name, photo, args)}) : d.commit({{{"op", name}, {"args", args}}});
    if (!c.ok()) {
      return 905;
    }
    return max_diff(d.read("composite.read", Json::object()), expected_rgb(base, p));
  }
  Json ramp{{"kind", "linear"}, {"x0", 0},        {"y0", 0}, {"x1", kW}, {"y1", 0}, {"from", {0, 0, 0, 255}},
            {"to", {255, 255, 255, 255}}, {"opacity", 1}};
  Bytes before;
  if (target == "mask") {
    ramp["channel"] = "mask";
    if (!d.commit({op("mask.add", photo, {{"from", "reveal_all"}}), op("gradient.apply", photo, ramp)}).ok()) {
      return 906;
    }
    before = d.read("mask.read", {{"layer_id", photo}, {"rect", whole}});
  } else {
    if (!d.commit({op("channel.create", "", {{"name", "Alpha 1"}})}).ok()) {
      return 907;
    }
    const std::string channel = env.call("document.snapshot", {{"document_id", d.id}}).result()["channels"][0]["id"];
    ramp["channel"] = "alpha";
    ramp["channel_id"] = channel;
    if (!d.commit({op("gradient.apply", photo, ramp)}).ok()) {
      return 908;
    }
    before = d.read("channel.read", {{"channel_id", channel}});
    Json args = adjust;
    args["channel"] = "alpha";
    args["channel_id"] = channel;
    if (!d.commit({op("adjust.apply", photo, args)}).ok()) {
      return 909;
    }
    return max_diff(d.read("channel.read", {{"channel_id", channel}}), expected_grey(before, p));
  }
  Json args = adjust;
  args["channel"] = "mask";
  if (!d.commit({op("adjust.apply", photo, args)}).ok()) {
    return 910;
  }
  return max_diff(d.read("mask.read", {{"layer_id", photo}, {"rect", whole}}), expected_grey(before, p));
}

}

TEST(adjust_channel_features_across_targets_and_depths) {
  const char *targets[] = {"layer", "adjustment_layer", "mask", "alpha"};
  int runs = 0;
  for (const auto &[name, adjust] : cases()) {
    for (const char *target : targets) {
      for (int depth : {8, 16}) {
        const int diff = run_case(adjust, target, depth);
        if (diff > 1) {
          std::fprintf(stderr, "%s x %s x %d-bit: max diff %d\n", name.c_str(), target, depth, diff);
        }
        CHECK(diff <= 1);
        ++runs;
      }
    }
  }
  CHECK_EQ(runs, 40);
}
