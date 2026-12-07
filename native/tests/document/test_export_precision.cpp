#include "harness.hpp"
#include "precision_env.hpp"
#include "precision_ref.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/base/endian.hpp"
#include "editor/color/color_profile.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

using namespace editor;
using precision_env::commit;
using precision_env::layer_samples;
using precision_env::op;
using precision_env::open_samples;
using precision_env::Opened;
using precision_ref::Bytes;
using precision_ref::Samples16;
using precision_ref::Stats;
using service_env::Call;
using service_env::Env;

namespace {

using Pixels = std::vector<double>;

struct Png16 {
  int width = 0;
  int height = 0;
  int depth = 0;
  std::string icc_name;
  Samples16 samples;
};

Png16 read_png(const Bytes &png) {
  Png16 out;
  if (png.size() < 33) {
    return out;
  }
  out.width = static_cast<int>(load_be32(png.data() + 16));
  out.height = static_cast<int>(load_be32(png.data() + 20));
  out.depth = png[24];
  for (std::size_t at = 8; at + 12 <= png.size();) {
    const std::size_t len = load_be32(png.data() + at);
    const std::string type(reinterpret_cast<const char *>(png.data() + at + 4), 4);
    if (type == "iCCP") {
      out.icc_name = reinterpret_cast<const char *>(png.data() + at + 8);
    }
    at += 12 + len;
  }
  const std::size_t n = static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height) * 4;
  Bytes hi(n);
  Bytes lo(n);
  auto into = [&](Bytes &plane) {
    return RowSink([&, w = out.width](int y, int rows, const std::uint8_t *px, std::size_t stride) {
      for (int r = 0; r < rows; ++r) {
        std::copy(px + static_cast<std::size_t>(r) * stride, px + static_cast<std::size_t>(r) * stride + static_cast<std::size_t>(w) * 4,
                  plane.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y + r) * static_cast<std::size_t>(w) * 4));
      }
    });
  };
  const RowSink high = into(hi);
  const RowSink low = into(lo);
  std::string error;
  if (!decode_image(png.data(), png.size(), high, error, nullptr, &low)) {
    out.depth = 0;
    return out;
  }
  out.samples.resize(n);
  for (std::size_t i = 0; i < n; ++i) {
    out.samples[i] = static_cast<std::uint16_t>(out.depth == 16 ? (hi[i] << 8) | lo[i] : hi[i] * 257);
  }
  return out;
}

Pixels unit_of(const Samples16 &s) {
  Pixels out(s.size());
  for (std::size_t i = 0; i < s.size(); ++i) {
    out[i] = s[i] / 65535.0;
  }
  return out;
}

double kernel(double t) {
  t = std::fabs(t);
  const double a = -0.5;
  if (t < 1.0) {
    return ((a + 2.0) * t - (a + 3.0)) * t * t + 1.0;
  }
  if (t < 2.0) {
    return ((a * t - 5.0 * a) * t + 8.0 * a) * t - 4.0 * a;
  }
  return 0.0;
}

std::vector<std::vector<std::pair<int, double>>> taps(int src, int dst) {
  std::vector<std::vector<std::pair<int, double>>> out(static_cast<std::size_t>(dst));
  const double scale = static_cast<double>(src) / dst;
  const double widen = scale > 2.0 ? scale : 1.0;
  for (int x = 0; x < dst; ++x) {
    const double u = (x + 0.5) * scale - 0.5;
    std::vector<double> w(static_cast<std::size_t>(src), 0.0);
    double sum = 0.0;
    for (long i = static_cast<long>(std::ceil(u - 2.0 * widen)); i <= static_cast<long>(std::floor(u + 2.0 * widen)); ++i) {
      const double k = kernel((static_cast<double>(i) - u) / widen);
      w[static_cast<std::size_t>(std::clamp<long>(i, 0, src - 1))] += k;
      sum += k;
    }
    for (int i = 0; i < src; ++i) {
      if (w[static_cast<std::size_t>(i)] != 0.0) {
        out[static_cast<std::size_t>(x)].push_back({i, w[static_cast<std::size_t>(i)] / sum});
      }
    }
  }
  return out;
}

Pixels resize(const Pixels &in, int sw, int sh, int dw, int dh) {
  const auto tx = taps(sw, dw);
  const auto ty = taps(sh, dh);
  Pixels out(static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4);
  for (int y = 0; y < dh; ++y) {
    for (int x = 0; x < dw; ++x) {
      std::array<double, 4> acc{};
      for (const auto &vy : ty[static_cast<std::size_t>(y)]) {
        for (const auto &vx : tx[static_cast<std::size_t>(x)]) {
          const double *p = &in[(static_cast<std::size_t>(vy.first) * static_cast<std::size_t>(sw) + static_cast<std::size_t>(vx.first)) * 4];
          const double w = vy.second * vx.second;
          for (int c = 0; c < 3; ++c) {
            acc[static_cast<std::size_t>(c)] += w * p[c] * p[3];
          }
          acc[3] += w * p[3];
        }
      }
      double *o = &out[(static_cast<std::size_t>(y) * static_cast<std::size_t>(dw) + static_cast<std::size_t>(x)) * 4];
      const double a = std::clamp(acc[3], 0.0, 1.0);
      if (std::floor(a * 65535.0 + 0.5) == 0.0) {
        o[0] = o[1] = o[2] = o[3] = 0.0;
        continue;
      }
      for (int c = 0; c < 3; ++c) {
        o[c] = std::clamp(acc[static_cast<std::size_t>(c)] / acc[3], 0.0, 1.0);
      }
      o[3] = a;
    }
  }
  return out;
}

void matte(Pixels &px, const std::array<int, 3> &m) {
  for (std::size_t i = 0; i < px.size(); i += 4) {
    for (std::size_t c = 0; c < 3; ++c) {
      px[i + c] = px[i + c] * px[i + 3] + m[c] / 255.0 * (1.0 - px[i + 3]);
    }
    px[i + 3] = 1.0;
  }
}

double inverse(const ToneCurve &curve, double linear) {
  double lo = 0.0;
  double hi = 1.0;
  if (linear <= curve.linear(0.0)) {
    return 0.0;
  }
  if (linear >= curve.linear(1.0)) {
    return 1.0;
  }
  for (int i = 0; i < 60; ++i) {
    const double mid = (lo + hi) / 2;
    (curve.linear(mid) < linear ? lo : hi) = mid;
  }
  return (lo + hi) / 2;
}

void convert(Pixels &px, const ColorProfile &src, const ColorProfile &dst) {
  Matrix3 inv{};
  invert(dst.to_pcs, inv);
  const Matrix3 m = multiply(inv, src.to_pcs);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    if (px[i + 3] * 65535.0 < 0.5) {
      continue;
    }
    std::array<double, 3> lin{};
    for (std::size_t c = 0; c < 3; ++c) {
      lin[c] = src.trc[c].linear(px[i + c]);
    }
    for (std::size_t c = 0; c < 3; ++c) {
      const double v = m[c * 3] * lin[0] + m[c * 3 + 1] * lin[1] + m[c * 3 + 2] * lin[2];
      px[i + c] = inverse(dst.trc[c], std::clamp(v, 0.0, 1.0));
    }
  }
}

Stats compare(const Samples16 &got, const Pixels &want, double tolerance) {
  Stats s;
  s.tolerance = tolerance;
  for (std::size_t i = 0; i < got.size(); ++i) {
    if (want[i - i % 4 + 3] * 65535.0 < 0.5) {
      continue;
    }
    s.add(got[i], want[i] * 65535.0);
  }
  return s;
}

Opened open_p3(Env &env, int w, int h, const Samples16 &s) {
  Opened o = open_samples(env, w, h, s);
  if (!o.id.empty() && !commit(env, o, {{{"op", "image.assign_profile"}, {"args", {{"profile", "display-p3"}}}}})) {
    o.id.clear();
  }
  return o;
}

}

TEST(precision_export_resize_matte_and_convert_match_float64) {
  Env env;
  constexpr int kW = 96;
  constexpr int kH = 64;
  const Samples16 source = precision_ref::noise(kW, kH, 83u, true);
  Opened o = open_p3(env, kW, kH, source);
  REQUIRE(!o.id.empty());
  const Samples16 layer = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
  REQUIRE(layer == source);
  const std::array<int, 3> back{{255, 128, 0}};
  for (int k = 0; k < 8; ++k) {
    const bool scaled = (k & 1) != 0;
    const bool matted = (k & 2) != 0;
    const bool converted = (k & 4) != 0;
    Json payload{{"document_id", o.id}, {"format", "png"}, {"convert_srgb", converted}};
    if (scaled) {
      payload["width"] = 37;
      payload["height"] = 29;
    }
    if (matted) {
      payload["matte"] = {back[0], back[1], back[2]};
    }
    Call e = env.call("document.export", payload);
    REQUIRE(e.ok());
    const Json &result = e.result();
    CHECK_EQ(result["written"]["bits_per_channel"].get<int>(), 16);
    CHECK_EQ(result["written"]["channels"].get<std::string>(), std::string("RGBA"));
    CHECK_EQ(result["export_report"]["preserved"][0].get<std::string>(), std::string("16 bits per channel"));
    CHECK(result["export_report"]["degraded"].empty());
    CHECK_EQ(result["written"]["converted_from"].is_null(), !converted);
    const Png16 png = read_png(env.download(result));
    REQUIRE(png.depth == 16);
    CHECK_EQ(png.icc_name, converted ? srgb_profile()->name : builtin_profile("display-p3")->name);
    CHECK_EQ(png.width, scaled ? 37 : kW);
    CHECK_EQ(png.height, scaled ? 29 : kH);
    Pixels want = unit_of(source);
    if (scaled) {
      want = resize(want, kW, kH, 37, 29);
    }
    if (matted) {
      matte(want, back);
    }
    if (converted) {
      convert(want, *builtin_profile("display-p3"), *srgb_profile());
    }
    const Stats s = compare(png.samples, want, 0.6);
    char what[96];
    std::snprintf(what, sizeof what, "16-bit PNG export%s%s%s against float64", scaled ? ", resized 96x64 to 37x29" : "",
                  matted ? ", matte" : "", converted ? ", Display P3 to sRGB" : "");
    s.print(what, "LSB16");
    CHECK(s.n > 0);
    CHECK(s.max <= 0.6);
  }
}

TEST(precision_export_keeps_the_levels_of_a_sixteen_bit_ramp) {
  Env env;
  constexpr int kW = 4096;
  constexpr int kH = 2;
  Samples16 source = precision_ref::ramp(kW, kH, 0x2000);
  for (std::size_t i = 3; i < source.size(); i += 4) {
    source[i] = 0xC0A5;
  }
  Opened o = open_p3(env, kW, kH, source);
  REQUIRE(!o.id.empty());
  struct Case {
    int width;
    std::array<int, 3> matte;
    bool matted;
    bool converted;
  };
  const Case cases[] = {{2048, {}, false, false}, {kW, {{255, 255, 255}}, true, false}, {kW, {}, false, true}, {2048, {{0, 0, 0}}, true, true}};
  for (const Case &c : cases) {
    Json payload{{"document_id", o.id}, {"format", "png"}, {"convert_srgb", c.converted}, {"width", c.width}, {"height", kH}};
    if (c.matted) {
      payload["matte"] = {c.matte[0], c.matte[1], c.matte[2]};
    }
    Call e = env.call("document.export", payload);
    REQUIRE(e.ok());
    const Png16 png = read_png(env.download(e.result()));
    REQUIRE(png.depth == 16);
    Pixels want = unit_of(source);
    if (c.width != kW) {
      want = resize(want, kW, kH, c.width, kH);
    }
    if (c.matted) {
      matte(want, c.matte);
    }
    if (c.converted) {
      convert(want, *builtin_profile("display-p3"), *srgb_profile());
    }
    std::set<std::uint16_t> levels;
    std::set<long> reference;
    for (int x = 0; x < png.width; ++x) {
      levels.insert(png.samples[static_cast<std::size_t>(x) * 4]);
      reference.insert(std::lround(want[static_cast<std::size_t>(x) * 4] * 65535.0));
    }
    std::printf("    ramp 0x2000..0x2FFF, alpha 0xC0A5, %d px wide%s%s: %zu levels, float64 reference %zu (8-bit exit: at most 17)\n",
                c.width, c.matted ? ", matte" : "", c.converted ? ", Display P3 to sRGB" : "", levels.size(), reference.size());
    CHECK(levels.size() * 10 >= reference.size() * 9);
    CHECK(reference.size() > 900);
  }
}

TEST(precision_export_tiff_pnm_and_raw_follow_the_sixteen_bit_chain) {
  Env env;
  constexpr int kW = 40;
  constexpr int kH = 30;
  const Samples16 source = precision_ref::noise(kW, kH, 97u, false);
  Opened o = open_p3(env, kW, kH, source);
  REQUIRE(!o.id.empty());
  for (const char *format : {"tiff", "ppm", "pam", "raw"}) {
    Call e = env.call("document.export", {{"document_id", o.id}, {"format", format}, {"scale", 0.5}, {"matte", {10, 20, 30}}, {"convert_srgb", true}});
    REQUIRE(e.ok());
    CHECK_EQ(e.result()["written"]["bits_per_channel"].get<int>(), 16);
    const Json &report = e.result()["export_report"];
    bool narrowed = false;
    for (const Json &line : report["degraded"]) {
      narrowed = narrowed || line.get<std::string>().rfind("16 bits per channel saved as 8", 0) == 0;
    }
    CHECK(!narrowed);
  }
  for (const char *format : {"jpeg", "gif", "bmp", "tga"}) {
    Call e = env.call("document.export", {{"document_id", o.id}, {"format", format}, {"convert_srgb", true}});
    REQUIRE(e.ok());
    CHECK_EQ(e.result()["written"]["bits_per_channel"].get<int>(), 8);
    bool narrowed = false;
    for (const Json &line : e.result()["export_report"]["degraded"]) {
      narrowed = narrowed || line.get<std::string>().rfind("16 bits per channel saved as 8", 0) == 0;
    }
    CHECK(narrowed);
  }
}
