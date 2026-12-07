#include "harness.hpp"
#include "precision_env.hpp"
#include "precision_ref.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/base/endian.hpp"
#include "editor/color/color_profile.hpp"

#include <algorithm>
#include <array>
#include <iterator>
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
    const long lo = static_cast<long>(std::ceil(u - 2.0 * widen));
    const long hi = static_cast<long>(std::floor(u + 2.0 * widen));
    const long first = std::clamp<long>(lo, 0, src - 1);
    std::vector<double> w(static_cast<std::size_t>(std::clamp<long>(hi, 0, src - 1) - first + 1), 0.0);
    double sum = 0.0;
    for (long i = lo; i <= hi; ++i) {
      const double k = kernel((static_cast<double>(i) - u) / widen);
      w[static_cast<std::size_t>(std::clamp<long>(i, 0, src - 1) - first)] += k;
      sum += k;
    }
    for (std::size_t i = 0; i < w.size(); ++i) {
      if (w[i] != 0.0) {
        out[static_cast<std::size_t>(x)].push_back({static_cast<int>(first + static_cast<long>(i)), w[i] / sum});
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
      if (!(acc[3] > 0.0)) {
        o[0] = o[1] = o[2] = o[3] = 0.0;
        continue;
      }
      for (int c = 0; c < 3; ++c) {
        o[c] = std::clamp(acc[static_cast<std::size_t>(c)] / acc[3], 0.0, 1.0);
      }
      o[3] = std::clamp(acc[3], 0.0, 1.0);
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
    if (i % 4 != 3 && want[i - i % 4 + 3] * 65535.0 < 0.5) {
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
    const Stats s = compare(png.samples, want, 0.51);
    char what[96];
    std::snprintf(what, sizeof what, "16-bit PNG export%s%s%s against float64", scaled ? ", resized 96x64 to 37x29" : "",
                  matted ? ", matte" : "", converted ? ", Display P3 to sRGB" : "");
    s.print(what, "LSB16");
    CHECK(s.n > 0);
    CHECK(s.max <= 0.51);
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

namespace {

struct Read16 {
  int width = 0;
  int height = 0;
  bool deep = false;
  Samples16 samples;
  Bytes icc;
};

Read16 read16(const Bytes &file) {
  Read16 out;
  if (!oriented_dimensions(file.data(), file.size(), out.width, out.height)) {
    return out;
  }
  const std::size_t n = static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height) * 4;
  Bytes hi(n);
  Bytes lo(n);
  bool low_seen = false;
  auto into = [&](Bytes &plane, bool low) {
    return RowSink([&, low, w = out.width](int y, int rows, const std::uint8_t *px, std::size_t stride) {
      low_seen = low_seen || low;
      for (int r = 0; r < rows; ++r) {
        std::copy(px + static_cast<std::size_t>(r) * stride, px + static_cast<std::size_t>(r) * stride + static_cast<std::size_t>(w) * 4,
                  plane.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y + r) * static_cast<std::size_t>(w) * 4));
      }
    });
  };
  const RowSink high = into(hi, false);
  const RowSink low = into(lo, true);
  std::string error;
  if (!decode_image(file.data(), file.size(), high, error, nullptr, &low)) {
    out.width = out.height = 0;
    return out;
  }
  out.deep = low_seen;
  out.samples.resize(n);
  for (std::size_t i = 0; i < n; ++i) {
    out.samples[i] = static_cast<std::uint16_t>(low_seen ? (hi[i] << 8) | lo[i] : hi[i] * 257);
  }
  out.icc = embedded_icc(file.data(), file.size());
  return out;
}

Samples16 read_raw(const Bytes &file, int w, int h, int channels, bool interleaved, bool little) {
  const std::size_t pixels = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  Samples16 out(pixels * 4, 0xFFFF);
  if (file.size() != pixels * static_cast<std::size_t>(channels) * 2) {
    return {};
  }
  for (std::size_t i = 0; i < pixels; ++i) {
    for (int c = 0; c < 3; ++c) {
      const int from = std::min(c, channels - 1);
      const std::size_t at = (interleaved ? i * static_cast<std::size_t>(channels) + static_cast<std::size_t>(from)
                                          : static_cast<std::size_t>(from) * pixels + i) *
                             2;
      out[i * 4 + static_cast<std::size_t>(c)] =
          static_cast<std::uint16_t>(little ? file[at] | (file[at + 1] << 8) : (file[at] << 8) | file[at + 1]);
    }
  }
  return out;
}

void luminance(Pixels &px) {
  for (std::size_t i = 0; i < px.size(); i += 4) {
    const double l = 0.30 * px[i] + 0.59 * px[i + 1] + 0.11 * px[i + 2];
    px[i] = px[i + 1] = px[i + 2] = l;
  }
}

struct Step {
  bool scaled = false;
  const std::array<int, 3> *matte = nullptr;
  bool converted = false;
};

Pixels reference(const Samples16 &source, int sw, int sh, int dw, int dh, const Step &step, const ColorProfile &from, bool gray) {
  Pixels want = unit_of(source);
  if (dw != sw || dh != sh) {
    want = resize(want, sw, sh, dw, dh);
  }
  if (step.matte) {
    matte(want, *step.matte);
  }
  if (step.converted) {
    convert(want, from, *srgb_profile());
  }
  if (gray) {
    luminance(want);
  }
  return want;
}

}

TEST(precision_export_upscale_crosses_png_band_seams) {
  Env env;
  constexpr int kW = 16200;
  const Samples16 source = precision_ref::noise(kW, 3, 211u, true);
  Opened o = open_samples(env, kW, 3, source);
  REQUIRE(!o.id.empty());
  Call e = env.call("document.export", {{"document_id", o.id}, {"format", "png"}, {"width", kW}, {"height", 257}});
  REQUIRE(e.ok());
  const Png16 png = read_png(env.download(e.result()));
  REQUIRE(png.depth == 16);
  CHECK_EQ(png.width, kW);
  CHECK_EQ(png.height, 257);
  const Stats s = compare(png.samples, resize(unit_of(source), kW, 3, kW, 257), 0.51);
  s.print("16-bit PNG 16200x3 to 16200x257 across 129-row encoder bands", "LSB16");
  CHECK(s.n > 0);
  CHECK(s.max <= 0.51);
}

TEST(precision_export_planar_raw_reads_each_source_row_once) {
  Env env;
  for (const int side : {8, 40}) {
    const Samples16 source = precision_ref::noise(side, side, 223u, true);
    Opened o = open_p3(env, side, side, source);
    REQUIRE(!o.id.empty());
    const int half = side / 2;
    const std::array<int, 3> white{{255, 255, 255}};
    Samples16 first;
    for (const bool interleaved : {true, false}) {
      for (const char *order : {"mac", "ibm"}) {
        Call e = env.call("document.export", {{"document_id", o.id}, {"format", "raw"}, {"scale", 0.5}, {"interleaved", interleaved},
                                              {"byte_order", order}, {"convert_srgb", side == 40}});
        REQUIRE(e.ok());
        CHECK_EQ(e.result()["written"]["bits_per_channel"].get<int>(), 16);
        CHECK_EQ(e.result()["written"]["channels"].get<std::string>(), std::string("RGB"));
        const Samples16 got = read_raw(env.download(e.result()), half, half, 3, interleaved, std::string(order) == "ibm");
        REQUIRE(!got.empty());
        if (first.empty()) {
          first = got;
        }
        CHECK(got == first);
        Step step;
        step.matte = &white;
        step.converted = side == 40;
        const Stats s = compare(got, reference(source, side, side, half, half, step, *builtin_profile("display-p3"), false), 0.51);
        CHECK(s.max <= 0.51);
      }
    }
  }
}

TEST(precision_export_keeps_colour_under_low_alpha) {
  Env env;
  const Samples16 cancel{32769, 0, 0, 65529, 32769, 0, 0, 7282, 0, 0, 0, 0, 0, 0, 0, 0};
  Opened o = open_samples(env, 4, 1, cancel);
  REQUIRE(!o.id.empty());
  Call e = env.call("document.export", {{"document_id", o.id}, {"format", "png"}, {"width", 3}, {"height", 1}});
  REQUIRE(e.ok());
  const Png16 png = read_png(env.download(e.result()));
  REQUIRE(png.depth == 16);
  const Stats low = compare(png.samples, resize(unit_of(cancel), 4, 1, 3, 1), 0.51);
  low.print("4x1 to 3x1 with alpha cancelling to near zero", "LSB16");
  CHECK(low.n > 0);
  CHECK(low.max <= 0.51);
  constexpr int kN = 650;
  Samples16 faint(static_cast<std::size_t>(kN) * 4, 0);
  faint[static_cast<std::size_t>(kN / 2) * 4] = 65535;
  faint[static_cast<std::size_t>(kN / 2) * 4 + 3] = 300;
  Opened f = open_p3(env, kN, 1, faint);
  REQUIRE(!f.id.empty());
  const std::array<int, 3> black{{0, 0, 0}};
  e = env.call("document.export", {{"document_id", f.id}, {"format", "png"}, {"width", 1}, {"height", 1}, {"matte", {0, 0, 0}}, {"convert_srgb", true}});
  REQUIRE(e.ok());
  const Png16 matted = read_png(env.download(e.result()));
  REQUIRE(matted.depth == 16);
  const Pixels resized = resize(unit_of(faint), kN, 1, 1, 1);
  CHECK(resized[3] > 0.0 && resized[3] * 65535.0 < 0.5);
  Step step;
  step.matte = &black;
  step.converted = true;
  const Pixels want = reference(faint, kN, 1, 1, 1, step, *builtin_profile("display-p3"), false);
  CHECK(want[0] * 65535.0 > 0.51);
  const Stats sub = compare(matted.samples, want, 0.51);
  std::printf("    %d x 1 to 1 x 1, alpha %.3f LSB16, black matte, Display P3 to sRGB: red %u, float64 %.3f\n", kN, resized[3] * 65535.0,
              matted.samples[0], want[0] * 65535.0);
  CHECK(sub.max <= 0.51);
}

TEST(precision_export_meets_half_an_lsb_per_sample_in_every_sixteen_bit_format) {
  Env env;
  constexpr int kW = 40;
  constexpr int kH = 30;
  const Samples16 source = precision_ref::noise(kW, kH, 229u, true);
  Opened o = open_p3(env, kW, kH, source);
  REQUIRE(!o.id.empty());
  const ColorProfile &p3 = *builtin_profile("display-p3");
  const std::array<int, 3> back{{10, 20, 30}};
  const std::array<int, 3> white{{255, 255, 255}};
  struct Format {
    const char *name;
    const char *channels;
    bool flattens;
    bool gray;
    bool icc;
  };
  const Format formats[] = {{"png", "RGBA", false, false, true}, {"tiff", "RGBA", false, false, true}, {"ppm", "RGB", true, false, false},
                            {"pgm", "Gray", true, true, false},  {"pam", "RGBA", false, false, false}, {"raw", "RGB", true, false, false}};
  double worst = 0.0;
  std::size_t compared = 0;
  for (const Format &f : formats) {
    double format_worst = 0.0;
    for (int k = 0; k < 8; ++k) {
      Step step;
      step.scaled = (k & 1) != 0;
      step.matte = (k & 2) != 0 ? &back : f.flattens ? &white : nullptr;
      step.converted = (k & 4) != 0;
      Json payload{{"document_id", o.id}, {"format", f.name}, {"convert_srgb", step.converted}};
      if (step.scaled) {
        payload["width"] = 23;
        payload["height"] = 17;
      }
      if ((k & 2) != 0) {
        payload["matte"] = {back[0], back[1], back[2]};
      }
      Call e = env.call("document.export", payload);
      REQUIRE(e.ok());
      const Json &written = e.result()["written"];
      CHECK_EQ(written["bits_per_channel"].get<int>(), 16);
      CHECK_EQ(written["channels"].get<std::string>(), std::string(f.channels));
      const int dw = step.scaled ? 23 : kW;
      const int dh = step.scaled ? 17 : kH;
      const Bytes file = env.download(e.result());
      env.call("asset.release", {{"asset_id", e.result()["asset_id"]}});
      Read16 got;
      if (std::string(f.name) == "raw") {
        got.samples = read_raw(file, dw, dh, 3, true, false);
        got.width = dw;
        got.height = dh;
        got.deep = true;
      } else {
        got = read16(file);
      }
      CHECK(got.deep);
      CHECK_EQ(got.width, dw);
      CHECK_EQ(got.height, dh);
      const ColorProfile &target = step.converted ? *srgb_profile() : p3;
      if (f.icc) {
        CHECK(got.icc == target.icc);
        CHECK_EQ(written["profile"].get<std::string>(), target.name);
      } else {
        CHECK(written["profile"].is_null());
      }
      REQUIRE(got.samples.size() == static_cast<std::size_t>(dw) * static_cast<std::size_t>(dh) * 4);
      const Stats s = compare(got.samples, reference(source, kW, kH, dw, dh, step, p3, f.gray), 0.51);
      CHECK(s.n > 0);
      CHECK(s.max <= 0.51);
      worst = std::max(worst, s.max);
      format_worst = std::max(format_worst, s.max);
      compared += s.n;
    }
    std::printf("    16-bit %s, 8 combinations of resize 40x30 to 23x17, matte, Display P3 to sRGB: max %.3f LSB16 against float64\n", f.name,
                format_worst);
  }
  std::printf("    16-bit PNG, TIFF, PPM, PGM, PAM, Raw x {resize, matte, Display P3 to sRGB}: %zu samples, max %.3f LSB16 against float64\n",
              compared, worst);
  Call implicit = env.call("document.export", {{"document_id", o.id}, {"format", "ppm"}});
  Call explicit_white = env.call("document.export", {{"document_id", o.id}, {"format", "ppm"}, {"matte", {255, 255, 255}}});
  REQUIRE(implicit.ok() && explicit_white.ok());
  CHECK(env.download(implicit.result()) == env.download(explicit_white.result()));
}

TEST(precision_export_converts_near_srgb_profiles_instead_of_relabelling) {
  Env env;
  constexpr int kW = 24;
  constexpr int kH = 16;
  const Samples16 source = precision_ref::noise(kW, kH, 233u, false);
  Opened o = open_samples(env, kW, kH, source);
  REQUIRE(!o.id.empty());
  ProfileSpec spec{"Nearly sRGB", {0.6401, 0.3300}, {0.3000, 0.6000}, {0.1500, 0.0600}, {0.3127, 0.3290}, ToneCurve{}};
  spec.curve.function = 3;
  spec.curve.params = {{2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045, 0, 0}};
  const std::vector<std::uint8_t> icc = write_icc(spec);
  std::string reason;
  ProfilePtr near = profile_from_icc(icc.data(), icc.size(), reason);
  REQUIRE(near != nullptr);
  CHECK(is_srgb(near.get()));
  CHECK(!is_exact_srgb(near.get()));
  env.kernel.documents().find(o.id).state.profile = near;
  Call e = env.call("document.export", {{"document_id", o.id}, {"format", "png"}, {"convert_srgb", true}});
  REQUIRE(e.ok());
  CHECK_EQ(e.result()["written"]["converted_from"].get<std::string>(), std::string("Nearly sRGB"));
  const Png16 png = read_png(env.download(e.result()));
  REQUIRE(png.depth == 16);
  Step step;
  step.converted = true;
  const Stats s = compare(png.samples, reference(source, kW, kH, kW, kH, step, *near, false), 0.51);
  s.print("16-bit PNG from a profile within the sRGB tolerance, converted to sRGB", "LSB16");
  CHECK(s.max <= 0.51);
}

TEST(export_receipts_report_the_profile_that_is_written) {
  Env env;
  const Samples16 source = precision_ref::noise(16, 12, 239u, false);
  Opened o = open_p3(env, 16, 12, source);
  REQUIRE(!o.id.empty());
  auto has_icc_resource = [](const Bytes &psd) {
    const std::uint8_t marker[] = {'8', 'B', 'I', 'M', 0x04, 0x0F};
    return std::search(psd.begin(), psd.end(), std::begin(marker), std::end(marker)) != psd.end();
  };
  for (const bool embed : {true, false}) {
    for (const char *format : {"psd", "psb"}) {
      Call e = env.call("document.export", {{"document_id", o.id}, {"format", format}, {"embed_profile", embed}});
      REQUIRE(e.ok());
      CHECK_EQ(has_icc_resource(env.download(e.result())), embed);
      CHECK_EQ(e.result()["written"]["profile"].is_null(), !embed);
      bool listed = false;
      for (const Json &line : e.result()["export_report"]["preserved"]) {
        listed = listed || line.get<std::string>().rfind("the color profile", 0) == 0;
      }
      CHECK_EQ(listed, embed);
    }
  }
  Bytes huge = builtin_profile("display-p3")->icc;
  huge.resize(std::size_t{255} * 65519 + 4096, 0);
  store_be32(huge.data(), static_cast<std::uint32_t>(huge.size()));
  std::string reason;
  ProfilePtr big = profile_from_icc(huge.data(), huge.size(), reason);
  REQUIRE(big != nullptr);
  env.kernel.documents().find(o.id).state.profile = big;
  Call jpeg = env.call("document.export", {{"document_id", o.id}, {"format", "jpeg"}, {"embed_profile", true}});
  REQUIRE(jpeg.ok());
  CHECK(jpeg.result()["written"]["profile"].is_null());
  CHECK(embedded_icc(env.download(jpeg.result()).data(), jpeg.result()["size"].get<std::size_t>()).empty());
  const Json &lost = jpeg.result()["export_report"]["lost"];
  REQUIRE(lost.size() == 1);
  CHECK(lost[0].get<std::string>().rfind("color profile", 0) == 0);
  bool narrowed = false;
  for (const Json &line : jpeg.result()["export_report"]["degraded"]) {
    narrowed = narrowed || line.get<std::string>().rfind("16 bits per channel saved as 8", 0) == 0;
  }
  CHECK(narrowed);
}

TEST(export_raw_receipt_lists_alpha_channels) {
  Env env;
  const Samples16 source = precision_ref::noise(10, 6, 241u, false);
  Opened o = open_samples(env, 10, 6, source);
  REQUIRE(!o.id.empty());
  REQUIRE(commit(env, o, {op("channel.create", "", {{"name", "Alpha 1"}})}));
  REQUIRE(commit(env, o, {op("channel.create", "", {{"name", "Alpha 2"}})}));
  for (const bool interleaved : {true, false}) {
    Call e = env.call("document.export", {{"document_id", o.id}, {"format", "raw"}, {"interleaved", interleaved}, {"byte_order", "ibm"}});
    REQUIRE(e.ok());
    CHECK_EQ(e.result()["written"]["channels"].get<std::string>(), std::string("RGB + 2 alpha"));
    CHECK_EQ(e.result()["size"].get<std::size_t>(), std::size_t{10 * 6 * 5 * 2});
    const Samples16 got = read_raw(env.download(e.result()), 10, 6, 5, interleaved, true);
    REQUIRE(!got.empty());
    CHECK(compare(got, unit_of(source), 0.51).max <= 0.51);
  }
  Call scaled = env.call("document.export", {{"document_id", o.id}, {"format", "raw"}, {"scale", 0.5}});
  REQUIRE(scaled.ok());
  CHECK_EQ(scaled.result()["written"]["channels"].get<std::string>(), std::string("RGB"));
}

TEST(precision_export_gray_raw_and_pgm_take_the_luminance_once) {
  Env env;
  constexpr int kW = 24;
  Samples16 source = precision_ref::noise(kW, 1, 251u, true);
  for (std::size_t i = 0; i < source.size(); i += 4) {
    source[i + 1] = source[i + 2] = source[i];
  }
  source[0] = source[1] = source[2] = 1;
  source[3] = 32768;
  Opened o = open_samples(env, kW, 1, source);
  REQUIRE(!o.id.empty());
  REQUIRE(commit(env, o, {op("image.mode", "", {{"color", "gray"}})}));
  const std::array<double, 3> matte{0.0, 1.0, 0.0};
  std::vector<double> want(kW);
  for (int x = 0; x < kW; ++x) {
    const std::size_t i = static_cast<std::size_t>(x) * 4;
    const double a = source[i + 3] / 65535.0;
    const double c = source[i] / 65535.0;
    double luma = 0.0;
    for (std::size_t k = 0; k < 3; ++k) {
      luma += std::array<double, 3>{0.30, 0.59, 0.11}[k] * (c * a + matte[k] * (1.0 - a));
    }
    want[static_cast<std::size_t>(x)] = luma * 65535.0;
  }
  for (const char *format : {"raw", "pgm"}) {
    Call e = env.call("document.export", {{"document_id", o.id}, {"format", format}, {"matte", Json::array({0, 255, 0})}});
    REQUIRE(e.ok());
    const Bytes file = env.download(e.result());
    const Samples16 got = std::string(format) == "raw" ? read_raw(file, kW, 1, 1, true, false) : read16(file).samples;
    REQUIRE(got.size() == static_cast<std::size_t>(kW) * 4);
    double worst = 0.0;
    for (int x = 0; x < kW; ++x) {
      worst = std::max(worst, std::fabs(got[static_cast<std::size_t>(x) * 4] - want[static_cast<std::size_t>(x)]));
    }
    std::printf("    Grayscale 16-bit to %s over a green matte: max %.3f LSB16 against float64 luminance\n", format, worst);
    CHECK(worst <= 0.51);
    bool matte_line = false;
    for (const Json &line : e.result()["export_report"]["degraded"]) {
      matte_line = matte_line || line.get<std::string>() == "transparency flattened over the matte color";
    }
    CHECK(matte_line);
  }
}

TEST(precision_sixteen_bit_alpha_below_256_survives_export_save_and_stamp) {
  Env env;
  constexpr int kW = 300;
  constexpr int kH = 2;
  Samples16 faint(static_cast<std::size_t>(kW) * kH * 4, 0);
  for (int i = 0; i < kW * kH; ++i) {
    std::uint16_t *p = &faint[static_cast<std::size_t>(i) * 4];
    p[0] = 200;
    p[1] = 100;
    p[2] = 0;
    p[3] = static_cast<std::uint16_t>(1 + i % 255);
  }
  faint[3] = 65535;
  Opened o = open_samples(env, kW, kH, faint);
  REQUIRE(!o.id.empty());
  auto check = [&](const Samples16 &got, const char *what) {
    REQUIRE(got.size() == faint.size());
    int alpha_off = 0;
    double colour = 0.0;
    for (std::size_t i = 0; i < faint.size(); i += 4) {
      alpha_off += got[i + 3] != faint[i + 3];
      for (std::size_t c = 0; c < 3; ++c) {
        colour = std::max(colour, std::fabs(static_cast<double>(got[i + c]) - faint[i + c]));
      }
    }
    std::printf("    %s: %d of %d alpha samples differ, colour max %.0f LSB16\n", what, alpha_off, kW * kH, colour);
    CHECK_EQ(alpha_off, 0);
    CHECK(colour <= 1.0);
  };
  Call e = env.call("document.export", {{"document_id", o.id}, {"format", "png"}});
  REQUIRE(e.ok());
  const Png16 png = read_png(env.download(e.result()));
  REQUIRE(png.depth == 16);
  check(png.samples, "PNG at original size");
  Call psd = env.call("document.export", {{"document_id", o.id}, {"format", "psd"}});
  REQUIRE(psd.ok());
  Call reopened = env.call("document.open", {{"asset_id", env.upload(env.download(psd.result()))}});
  REQUIRE(reopened.ok());
  const std::string again = reopened.result()["document_id"];
  check(layer_samples(env.kernel.documents().get(again)->state.layers[0]), "PSD layer after save and reopen");
  REQUIRE(commit(env, o, {op("layer.stamp", o.layer, {{"name", "Stamp"}})}));
  check(layer_samples(env.kernel.documents().get(o.id)->state.layers[1]), "Stamp Visible");
}

TEST(precision_sixteen_bit_byte_planes_survive_alpha_with_a_zero_byte) {
  // Each byte plane's bounds follow its own alpha byte (native.md §6.119). Left half alpha 0xFF00 (low byte 0),
  // right half 0x0080 (high byte 0), colour with both bytes set: the high plane's bounds miss the right half and the
  // low plane's the left, so a copy over either plane's own bounds drops colour bytes.
  Env env;
  constexpr int kW = 256;
  constexpr int kH = 2;
  Samples16 src(static_cast<std::size_t>(kW) * kH * 4, 0);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      std::uint16_t *p = &src[(static_cast<std::size_t>(y) * kW + static_cast<std::size_t>(x)) * 4];
      p[0] = 0x1234;
      p[1] = static_cast<std::uint16_t>(0xAB00 + x);
      p[2] = static_cast<std::uint16_t>(0x0100 * (x % 200) + 0x17);
      p[3] = x < kW / 2 ? 0xFF00 : 0x0080;
    }
  }
  auto differ = [](const Samples16 &got, const Samples16 &want, int tolerance) -> int {
    if (got.size() != want.size()) {
      return -1;
    }
    int off = 0;
    for (std::size_t i = 0; i < want.size(); ++i) {
      off += std::abs(static_cast<int>(got[i]) - static_cast<int>(want[i])) > (i % 4 == 3 ? 0 : tolerance);
    }
    return off;
  };
  Opened o = open_samples(env, kW, kH, src);
  REQUIRE(!o.id.empty());
  Call psd = env.call("document.export", {{"document_id", o.id}, {"format", "psd"}});
  REQUIRE(psd.ok());
  Call reopened = env.call("document.open", {{"asset_id", env.upload(env.download(psd.result()))}});
  REQUIRE(reopened.ok());
  const std::string again = reopened.result()["document_id"];
  const int saved = differ(layer_samples(env.kernel.documents().get(again)->state.layers[0]), src, 0);
  std::printf("    PSD layer after save and reopen: %d of %d samples differ\n", saved, kW * kH * 4);
  CHECK_EQ(saved, 0);

  // Only faint samples: Stamp Visible has something to stamp, and Invert reaches them.
  Samples16 faint = src;
  for (std::size_t i = 3; i < faint.size(); i += 4) {
    faint[i] = 0x0080;
  }
  Opened f = open_samples(env, kW, kH, faint);
  REQUIRE(!f.id.empty());
  CHECK(commit(env, f, {op("layer.stamp", f.layer, {{"name", "Stamp"}})}));
  const auto &layers = env.kernel.documents().get(f.id)->state.layers;
  if (layers.size() == 2) {
    const int stamped = differ(layer_samples(layers[1]), faint, 1);
    std::printf("    Stamp Visible of faint samples: %d differ\n", stamped);
    CHECK_EQ(stamped, 0);
  }
  CHECK(commit(env, f, {op("adjust.apply", f.layer, {{"kind", "invert"}})}));
  Samples16 inverted = faint;
  for (std::size_t i = 0; i < inverted.size(); ++i) {
    if (i % 4 != 3) {
      inverted[i] = static_cast<std::uint16_t>(65535 - inverted[i]);
    }
  }
  const int adjusted = differ(layer_samples(env.kernel.documents().get(f.id)->state.layers[0]), inverted, 1);
  std::printf("    Invert of faint samples: %d differ\n", adjusted);
  CHECK_EQ(adjusted, 0);
}
