#include "harness.hpp"

#include "editor/color/color_profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <fstream>
#include <iterator>

using namespace editor;

namespace {

#if defined(__APPLE__)
std::vector<std::uint8_t> read_file(const char *path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
}
#endif

int max_diff(const std::array<std::uint8_t, 3> &a, const std::array<std::uint8_t, 3> &b) {
  int d = 0;
  for (int i = 0; i < 3; ++i) {
    d = std::max(d, std::abs(a[static_cast<std::size_t>(i)] - b[static_cast<std::size_t>(i)]));
  }
  return d;
}

}

TEST(icc_builtin_profiles_round_trip_through_the_parser) {
  for (const std::string &key : builtin_profile_keys()) {
    ProfilePtr p = builtin_profile(key);
    CHECK(p != nullptr);
    if (!p) {
      continue;
    }
    std::string reason;
    ColorProfile again;
    CHECK(parse_icc(p->icc.data(), p->icc.size(), again, reason) == IccResult::Ok);
    CHECK_EQ(again.name, p->name);
    CHECK(same_color(again, *p));
    CHECK_EQ(p->hash.size(), std::size_t{64});
  }
  CHECK_EQ(builtin_profile("display-p3")->name, std::string("Display P3"));
  CHECK(builtin_profile("nope") == nullptr);
}

TEST(icc_srgb_colorants_match_the_published_d50_values) {
  const ColorProfile &s = *srgb_profile();
  CHECK_NEAR(s.to_pcs[0], 0.4361, 2e-4);
  CHECK_NEAR(s.to_pcs[3], 0.2225, 2e-4);
  CHECK_NEAR(s.to_pcs[1], 0.3851, 2e-4);
  CHECK_NEAR(s.to_pcs[4], 0.7169, 2e-4);
  CHECK_NEAR(s.to_pcs[2], 0.1431, 2e-4);
  CHECK_NEAR(s.to_pcs[8], 0.7141, 2e-4);
  CHECK(is_srgb(&s));
  CHECK(is_srgb(nullptr));
  CHECK(!is_srgb(builtin_profile("adobe-rgb").get()));
}

TEST(icc_transform_srgb_to_display_p3_and_back) {
  const ColorTransform to_p3(*srgb_profile(), *builtin_profile("display-p3"));
  const ColorTransform back(*builtin_profile("display-p3"), *srgb_profile());
  CHECK(!to_p3.identity());
  const auto red = to_p3.apply(255, 0, 0);
  CHECK_EQ(+red[0], 234);
  CHECK_EQ(+red[1], 51);
  CHECK_EQ(+red[2], 35);
  CHECK_EQ(max_diff(to_p3.apply(255, 255, 255), {{255, 255, 255}}), 0);
  CHECK_EQ(max_diff(to_p3.apply(0, 0, 0), {{0, 0, 0}}), 0);
  const ColorProfile &src = *srgb_profile();
  const ColorProfile &dst = *builtin_profile("display-p3");
  Matrix3 inv{};
  CHECK(invert(dst.to_pcs, inv));
  const Matrix3 m = multiply(inv, src.to_pcs);
  int worst = 0;
  for (int r = 0; r < 256; r += 5) {
    for (int g = 0; g < 256; g += 5) {
      for (int b = 0; b < 256; b += 5) {
        const double lin[3] = {src.trc[0].linear(r / 255.0), src.trc[1].linear(g / 255.0),
                               src.trc[2].linear(b / 255.0)};
        std::array<std::uint8_t, 3> want{};
        for (int c = 0; c < 3; ++c) {
          const double y = m[static_cast<std::size_t>(c * 3)] * lin[0] +
                           m[static_cast<std::size_t>(c * 3 + 1)] * lin[1] +
                           m[static_cast<std::size_t>(c * 3 + 2)] * lin[2];
          int code = 0;
          while (code < 255 && dst.trc[static_cast<std::size_t>(c)].linear((code + 0.5) / 255.0) <= y) {
            ++code;
          }
          want[static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(code);
        }
        worst = std::max(worst, max_diff(to_p3.apply(static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                                                     static_cast<std::uint8_t>(b)),
                                         want));
      }
    }
  }
  CHECK(worst <= 1);
  for (int v = 0; v < 256; ++v) {
    const auto u = static_cast<std::uint8_t>(v);
    const auto p = to_p3.apply(u, u, u);
    CHECK(max_diff(back.apply(p[0], p[1], p[2]), {{u, u, u}}) <= 1);
  }
  const auto clipped = back.apply(255, 0, 0);
  CHECK_EQ(max_diff(clipped, {{255, 0, 0}}), 0);
}

TEST(icc_identity_transform_keeps_pixels) {
  const ColorTransform t(*srgb_profile(), *srgb_profile());
  CHECK(t.identity());
  std::vector<std::uint8_t> px{10, 20, 30, 255, 200, 100, 50, 0};
  const auto copy = px;
  transform_rgba(t, px.data(), 2, nullptr);
  CHECK(px == copy);
}

TEST(icc_rejects_unsupported_and_malformed_profiles) {
  std::string reason;
  ColorProfile out;
  const std::uint8_t junk[200] = {};
  CHECK(parse_icc(junk, sizeof junk, out, reason) == IccResult::Malformed);
  std::vector<std::uint8_t> p = builtin_profile("srgb")->icc;
  p[16] = 'C';
  p[17] = 'M';
  p[18] = 'Y';
  p[19] = 'K';
  CHECK(parse_icc(p.data(), p.size(), out, reason) == IccResult::Unsupported);
  CHECK(reason.find("CMYK") != std::string::npos);
  std::vector<std::uint8_t> cut = builtin_profile("srgb")->icc;
  cut.resize(cut.size() - 8);
  CHECK(parse_icc(cut.data(), cut.size(), out, reason) == IccResult::Malformed);
}

#if defined(__APPLE__)
TEST(icc_macos_system_profiles_match_builtins) {
  struct Pair {
    const char *path;
    const char *key;
  };
  const Pair pairs[] = {{"/System/Library/ColorSync/Profiles/sRGB Profile.icc", "srgb"},
                        {"/System/Library/ColorSync/Profiles/Display P3.icc", "display-p3"},
                        {"/System/Library/ColorSync/Profiles/AdobeRGB1998.icc", "adobe-rgb"}};
  int compared = 0;
  for (const Pair &pair : pairs) {
    const auto bytes = read_file(pair.path);
    if (bytes.empty()) {
      continue;
    }
    std::string reason;
    ProfilePtr sys = profile_from_icc(bytes.data(), bytes.size(), reason);
    CHECK(sys != nullptr);
    if (!sys) {
      continue;
    }
    const ColorTransform t(*sys, *builtin_profile(pair.key));
    int worst = 0;
    for (int v = 0; v < 256; v += 5) {
      const auto u = static_cast<std::uint8_t>(v);
      worst = std::max(worst, max_diff(t.apply(u, static_cast<std::uint8_t>(255 - v), u),
                                       {{u, static_cast<std::uint8_t>(255 - v), u}}));
    }
    CHECK(worst <= 1);
    ++compared;
  }
  CHECK_EQ(compared, 3);
  const auto gray = read_file("/System/Library/ColorSync/Profiles/Generic Gray Profile.icc");
  if (!gray.empty()) {
    std::string reason;
    ColorProfile out;
    CHECK(parse_icc(gray.data(), gray.size(), out, reason) == IccResult::Unsupported);
  }
}
#endif

TEST(icc_sixteen_bit_transform_rounds_display_p3_to_srgb_like_float64) {
  const ColorProfile &p3 = *builtin_profile("display-p3");
  const ColorProfile &srgb = *srgb_profile();
  const ColorTransform16 t(p3, srgb);
  CHECK(!t.identity());
  CHECK(ColorTransform16(srgb, srgb).identity());
  Matrix3 inv{};
  invert(srgb.to_pcs, inv);
  const Matrix3 m = multiply(inv, p3.to_pcs);
  auto encode = [&](double lin) {
    double lo = 0.0;
    double hi = 1.0;
    lin = std::min(std::max(lin, 0.0), 1.0);
    for (int i = 0; i < 60; ++i) {
      const double mid = (lo + hi) / 2;
      (srgb.trc[0].linear(mid) < lin ? lo : hi) = mid;
    }
    return (lo + hi) / 2 * 65535.0;
  };
  std::vector<std::uint16_t> px{29263, 62964, 58412, 65535};
  std::uint32_t state = 7;
  for (int v = 0; v < 65536; ++v) {
    state = state * 1664525u + 1013904223u;
    px.insert(px.end(), {static_cast<std::uint16_t>(v), static_cast<std::uint16_t>(state >> 16),
                         static_cast<std::uint16_t>(65535 - v), 65535});
  }
  std::vector<std::uint16_t> wide = px;
  t.apply_rgba(wide.data(), wide.size() / 4);
  std::vector<float> unit(px.size());
  for (std::size_t i = 0; i < px.size(); ++i) {
    unit[i] = static_cast<float>(px[i]) / 65535.0f;
  }
  t.apply_unit(unit.data(), px.size() / 4);
  std::vector<std::uint16_t> from_float(px.size());
  for (std::size_t i = 0; i < px.size(); ++i) {
    from_float[i] = static_cast<std::uint16_t>(std::min(std::max(unit[i], 0.0f), 1.0f) * 65535.0f + 0.5f);
  }
  double worst = 0.0;
  std::size_t differ = 0;
  for (std::size_t i = 0; i < px.size(); i += 4) {
    double lin[3];
    for (std::size_t c = 0; c < 3; ++c) {
      lin[c] = p3.trc[c].linear(px[i + c] / 65535.0);
    }
    for (std::size_t c = 0; c < 3; ++c) {
      const double want = encode(m[c * 3] * lin[0] + m[c * 3 + 1] * lin[1] + m[c * 3 + 2] * lin[2]);
      worst = std::max(worst, std::fabs(wide[i + c] - want));
      differ += wide[i + c] != from_float[i + c] ? 1 : 0;
    }
  }
  std::printf("    16-bit Display P3 to sRGB, 65536 pixels: max %.3f LSB16 against float64, %zu samples differ between UInt16 and Float32 input\n",
              worst, differ);
  CHECK(worst <= 0.51);
  CHECK(differ * 1000 < px.size());
  std::uint16_t clear[4] = {1234, 2345, 3456, 0};
  t.apply_rgba(clear, 1);
  CHECK_EQ(clear[0], 1234);
}

namespace {

double encode_float64(const ToneCurve &curve, double lin) {
  double lo = 0.0;
  double hi = 1.0;
  lin = std::min(std::max(lin, 0.0), 1.0);
  for (int i = 0; i < 60; ++i) {
    const double mid = (lo + hi) / 2;
    (curve.linear(mid) < lin ? lo : hi) = mid;
  }
  return (lo + hi) / 2;
}

}

TEST(icc_sixteen_bit_transform_is_exact_between_codes_near_the_toe) {
  const ColorProfile &p3 = *builtin_profile("display-p3");
  const ColorProfile &srgb = *srgb_profile();
  const ColorTransform16 t(p3, srgb);
  Matrix3 inv{};
  invert(srgb.to_pcs, inv);
  const Matrix3 m = multiply(inv, p3.to_pcs);
  const double toe = p3.trc[0].params[4] * 65535.0;
  std::vector<float> px;
  std::vector<double> in;
  for (double code = std::floor(toe) - 4.0; code <= std::floor(toe) + 4.0; code += 1.0 / 64.0) {
    for (const double other : {0.0, toe, 30000.0}) {
      in.insert(in.end(), {code, other, code});
      px.insert(px.end(), {static_cast<float>(code / 65535.0), static_cast<float>(other / 65535.0), static_cast<float>(code / 65535.0), 1.0f});
    }
  }
  std::vector<float> codes = px;
  t.apply_unit(px.data(), px.size() / 4, true);
  t.apply_unit(codes.data(), codes.size() / 4);
  double worst = 0.0;
  double worst_unrounded = 0.0;
  double worst_codes = 0.0;
  for (std::size_t i = 0; i < px.size() / 4; ++i) {
    double lin[3];
    for (std::size_t c = 0; c < 3; ++c) {
      lin[c] = p3.trc[c].linear(in[i * 3 + c] / 65535.0);
    }
    for (std::size_t c = 0; c < 3; ++c) {
      const double want = encode_float64(srgb.trc[c], m[c * 3] * lin[0] + m[c * 3 + 1] * lin[1] + m[c * 3 + 2] * lin[2]) * 65535.0;
      const double got = static_cast<double>(px[i * 4 + c]) * 65535.0;
      worst_unrounded = std::max(worst_unrounded, std::fabs(got - want));
      worst = std::max(worst, std::fabs(std::floor(got + 0.5) - want));
      worst_codes = std::max(worst_codes, std::fabs(std::floor(static_cast<double>(codes[i * 4 + c]) * 65535.0 + 0.5) - want));
    }
  }
  std::printf("    16-bit Display P3 to sRGB, %zu fractional inputs within 4 codes of the toe: max %.3f LSB16 rounded, %.4f before rounding\n",
              px.size() / 4, worst, worst_unrounded);
  CHECK(worst <= 0.51);
  CHECK(worst_codes <= 0.51);
  CHECK(worst_unrounded < 0.05);
}

TEST(icc_sixteen_bit_transform_follows_kinks_and_steep_curves_between_codes) {
  const ColorProfile &srgb = *srgb_profile();
  ToneCurve root;
  root.params[0] = 0.5;
  ToneCurve knot;
  knot.kind = ToneCurve::Kind::Table;
  knot.table = {0, 0, 65535};
  ToneCurve offset;
  offset.function = 1;
  offset.params = {{1.0, 1.0, -0.5, 0, 0, 0, 0}};
  ToneCurve jump;
  jump.function = 3;
  jump.params = {{1.0, 1.0, 0.0, 0.25, 1.0, 0, 0}};
  double worst = 0.0;
  double worst_unrounded = 0.0;
  for (const ToneCurve &curve : {root, knot, offset, jump}) {
    ProfileSpec spec{"Curve", {0.64, 0.33}, {0.30, 0.60}, {0.15, 0.06}, {0.3127, 0.3290}, curve};
    const std::vector<std::uint8_t> icc = write_icc(spec);
    std::string reason;
    ProfilePtr src = profile_from_icc(icc.data(), icc.size(), reason);
    REQUIRE(src != nullptr);
    const ColorTransform16 t(*src, srgb);
    REQUIRE(!t.identity());
    Matrix3 inv{};
    invert(srgb.to_pcs, inv);
    const Matrix3 m = multiply(inv, src->to_pcs);
    std::vector<double> in;
    for (const double centre : {0.0, 32767.5, 65535.0 * 0.5, 65534.0}) {
      for (double code = std::max(0.0, centre - 3.0); code <= std::min(65535.0, centre + 3.0); code += 1.0 / 32.0) {
        in.push_back(code);
      }
    }
    std::vector<float> px;
    for (const double code : in) {
      const float u = static_cast<float>(code / 65535.0);
      px.insert(px.end(), {u, u, u, 1.0f});
    }
    std::vector<float> codes = px;
    t.apply_unit(px.data(), px.size() / 4, true);
    t.apply_unit(codes.data(), codes.size() / 4);
    for (std::size_t i = 0; i < in.size(); ++i) {
      const double lin = src->trc[0].linear(static_cast<double>(static_cast<float>(in[i] / 65535.0)));
      for (std::size_t c = 0; c < 3; ++c) {
        const double want = encode_float64(srgb.trc[c], (m[c * 3] + m[c * 3 + 1] + m[c * 3 + 2]) * lin) * 65535.0;
        worst_unrounded = std::max(worst_unrounded, std::fabs(static_cast<double>(px[i * 4 + c]) * 65535.0 - want));
        worst = std::max(worst, std::fabs(std::floor(static_cast<double>(codes[i * 4 + c]) * 65535.0 + 0.5) - want));
      }
    }
  }
  std::printf("    16-bit transform from gamma 0.5, a table knot between codes, a type 1 offset and a type 3 end jump: max %.3f LSB16 rounded, %.4f before rounding\n",
              worst, worst_unrounded);
  CHECK(worst <= 0.51);
  CHECK(worst_unrounded < 0.05);
}

TEST(icc_parse_rejects_tone_curves_that_are_not_finite_and_increasing) {
  auto parse = [](const ToneCurve &curve) {
    ProfileSpec spec{"Odd", {0.64, 0.33}, {0.30, 0.60}, {0.15, 0.06}, {0.3127, 0.3290}, curve};
    const std::vector<std::uint8_t> icc = write_icc(spec);
    ColorProfile out;
    std::string reason;
    const IccResult r = parse_icc(icc.data(), icc.size(), out, reason);
    return std::make_pair(r, reason);
  };
  ToneCurve overflow;
  overflow.function = 1;
  overflow.params = {{300.0, 100.0, 0.0, 0, 0, 0, 0}};
  ToneCurve falling;
  falling.kind = ToneCurve::Kind::Table;
  falling.table = {65535, 30000, 0};
  ToneCurve step_down;
  step_down.function = 3;
  step_down.params = {{2.4, 1 / 1.055, 0.055 / 1.055, 10.0, 0.5, 0, 0}};
  ToneCurve float_overflow;
  float_overflow.function = 1;
  float_overflow.params = {{256.0, 2.0, 0.0, 0, 0, 0, 0}};
  ToneCurve odd_knot;
  odd_knot.kind = ToneCurve::Kind::Table;
  for (int i = 0; i < 8193; ++i) {
    odd_knot.table.push_back(static_cast<std::uint16_t>(i * 8));
  }
  odd_knot.table[4001] = 65535;
  for (const ToneCurve &bad : {overflow, falling, step_down, float_overflow, odd_knot}) {
    const auto [result, reason] = parse(bad);
    CHECK(result == IccResult::Unsupported);
    CHECK(reason.find("finite and increasing") != std::string::npos);
  }
  ToneCurve flat_start;
  flat_start.kind = ToneCurve::Kind::Table;
  flat_start.table = {0, 0, 20000, 65535};
  CHECK(parse(flat_start).first == IccResult::Ok);
  ToneCurve rounded_joint;
  rounded_joint.function = 3;
  rounded_joint.params = {{3.0, 1.0, 0.0, 0.16, 0.4, 0, 0}};
  CHECK(parse(rounded_joint).first == IccResult::Ok);
  for (const std::string &key : builtin_profile_keys()) {
    CHECK(builtin_profile(key) != nullptr);
  }
}

TEST(icc_exact_match_is_stricter_than_the_display_tolerance) {
  const ColorProfile &srgb = *srgb_profile();
  ProfileSpec spec{"Nearly sRGB", {0.6401, 0.33}, {0.30, 0.60}, {0.15, 0.06}, {0.3127, 0.3290}, srgb.trc[0]};
  const std::vector<std::uint8_t> icc = write_icc(spec);
  std::string reason;
  ProfilePtr near = profile_from_icc(icc.data(), icc.size(), reason);
  REQUIRE(near != nullptr);
  CHECK(same_color(*near, srgb));
  CHECK(!exact_color(*near, srgb));
  CHECK(exact_color(srgb, srgb));
  CHECK(is_exact_srgb(nullptr));
  CHECK(!ColorTransform16(*near, srgb).identity());
  CHECK(ColorTransform(*near, srgb).identity());
  CHECK(!ColorTransform(*near, srgb, ColorMatch::Exact).identity());
}
