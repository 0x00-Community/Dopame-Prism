#include "harness.hpp"

#include "editor/color/color_profile.hpp"
#include "editor/color/proof_lut.hpp"

#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace editor;

namespace {

struct LutStats {
  int max_diff = 0;
  double mean_diff = 0;
  std::size_t over1 = 0;
  std::size_t flag_mismatch = 0;
  std::size_t flagged = 0;
  std::size_t samples = 0;
};

LutStats compare_lut(const std::vector<std::uint8_t> &src, const std::vector<std::uint8_t> &dst,
                     const ProofSettings &settings, int size) {
  ProofLut lut;
  std::string reason;
  LutStats s;
  if (!build_proof_lut(src, dst, settings, size, lut, reason)) {
    s.max_diff = 1000;
    return s;
  }
  std::vector<std::uint16_t> rgb;
  for (int b = 0; b < 256; b += 5) {
    for (int g = 0; g < 256; g += 5) {
      for (int r = 0; r < 256; r += 5) {
        rgb.push_back(static_cast<std::uint16_t>(r * 257));
        rgb.push_back(static_cast<std::uint16_t>(g * 257));
        rgb.push_back(static_cast<std::uint16_t>(b * 257));
      }
    }
  }
  const std::size_t n = rgb.size() / 3;
  std::vector<std::uint16_t> direct(n * 4);
  if (!proof_transform(src, dst, settings, rgb.data(), n, direct.data(), reason)) {
    s.max_diff = 1000;
    return s;
  }
  double sum = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const std::array<float, 4> v =
        sample_proof_lut(lut, rgb[i * 3] / 65535.0f, rgb[i * 3 + 1] / 65535.0f, rgb[i * 3 + 2] / 65535.0f);
    for (int c = 0; c < 3; ++c) {
      const int a = static_cast<int>(std::lround(v[static_cast<std::size_t>(c)] * 255.0f));
      const int d = static_cast<int>(std::lround(direct[i * 4 + static_cast<std::size_t>(c)] / 257.0));
      const int diff = std::abs(a - d);
      s.max_diff = std::max(s.max_diff, diff);
      s.over1 += diff > 1 ? 1 : 0;
      sum += diff;
    }
    const bool lut_flag = v[3] >= 0.5f;
    const bool direct_flag = direct[i * 4 + 3] != 0;
    s.flagged += direct_flag ? 1 : 0;
    s.flag_mismatch += lut_flag != direct_flag ? 1 : 0;
  }
  s.samples = n;
  s.mean_diff = sum / static_cast<double>(n * 3);
  return s;
}

std::string intent_text(const ProofSettings &settings) {
  static const char *const kIntents[] = {"perceptual", "relative colorimetric", "saturation", "absolute colorimetric"};
  static const char *const kSimulate[] = {"", ", simulate black ink", ", simulate paper"};
  const bool bpc = settings.bpc && settings.intent != ProofIntent::Absolute;
  return std::string(kIntents[static_cast<int>(settings.intent)]) + (bpc ? ", BPC on" : ", BPC off") +
         kSimulate[static_cast<int>(settings.simulate)];
}

std::string conditions(const ProofSettings &settings, int size) {
  return intent_text(settings) + ", " + std::to_string(size) + "^3 grid";
}

void report(const char *what, const ProofSettings &settings, int size, const LutStats &s) {
  std::printf("[proof] %s; %s; %zu sRGB inputs (52^3, step 5); unit: 8-bit display code values: max %d mean %.3f "
              "over1 %zu flagged %zu flag-mismatch %zu\n",
              what, conditions(settings, size).c_str(), s.samples, s.max_diff, s.mean_diff, s.over1, s.flagged,
              s.flag_mismatch);
}

}

TEST(proof_synthetic_cmyk_profile_is_a_cmyk_output_profile) {
  const std::vector<std::uint8_t> &icc = synthetic_cmyk_profile();
  REQUIRE(!icc.empty());
  CHECK(icc_is_cmyk_output(icc.data(), icc.size()));
  CHECK_EQ(icc_description(icc), std::string("Dopame Synthetic CMYK"));
  const std::vector<ProofProfileInfo> none = find_cmyk_profiles({"/nonexistent-proof-dir"});
  REQUIRE(none.size() == 1);
  CHECK_EQ(none[0].path, std::string(kSyntheticCmykPath));
  std::vector<std::uint8_t> loaded;
  std::string reason;
  CHECK(load_proof_profile(kSyntheticCmykPath, {}, loaded, reason));
  CHECK(!load_proof_profile("/etc/passwd", {"/etc"}, loaded, reason));
}

TEST(proof_lut_nodes_match_the_direct_transform_and_sampling_hits_them) {
  ProofSettings settings;
  settings.proof_icc = synthetic_cmyk_profile();
  const std::vector<std::uint8_t> &srgb = srgb_profile()->icc;
  ProofLut lut;
  std::string reason;
  REQUIRE(build_proof_lut(srgb, srgb, settings, 17, lut, reason));
  CHECK_EQ(lut.nodes.size(), std::size_t{17 * 17 * 17 * 4});
  const std::array<float, 4> white = sample_proof_lut(lut, 1, 1, 1);
  CHECK(white[0] > 0.99f && white[1] > 0.99f && white[2] > 0.99f && white[3] == 0.0f);
  const std::array<float, 4> black = sample_proof_lut(lut, 0, 0, 0);
  CHECK(black[0] < 0.05f && black[1] < 0.05f && black[2] < 0.05f);
  const std::array<float, 4> green = sample_proof_lut(lut, 0, 1, 0);
  CHECK(green[3] == 1.0f);
  CHECK(lut.out_of_gamut > 0);
  const std::uint16_t at[3] = {static_cast<std::uint16_t>(4 * 65535 / 16), static_cast<std::uint16_t>(9 * 65535 / 16 + 1),
                               static_cast<std::uint16_t>(13 * 65535 / 16 + 1)};
  std::uint16_t direct[4];
  REQUIRE(proof_transform(srgb, srgb, settings, at, 1, direct, reason));
  const std::array<float, 4> node = sample_proof_lut(lut, 4.0f / 16, 9.0f / 16, 13.0f / 16);
  for (int c = 0; c < 4; ++c) {
    CHECK_NEAR(node[static_cast<std::size_t>(c)] * 65535.0f, static_cast<float>(direct[c]), 40.0f);
  }
  ProofSettings paper = settings;
  paper.simulate = ProofSimulate::Paper;
  ProofLut dim;
  REQUIRE(build_proof_lut(srgb, srgb, paper, 17, dim, reason));
  const std::array<float, 4> paper_white = sample_proof_lut(dim, 1, 1, 1);
  CHECK(paper_white[2] < paper_white[0] - 0.02f);
}

TEST(proof_lut_against_direct_lcms_transform_synthetic) {
  ProofSettings settings;
  settings.proof_icc = synthetic_cmyk_profile();
  const std::vector<std::uint8_t> &srgb = srgb_profile()->icc;
  const LutStats s33 = compare_lut(srgb, srgb, settings, 33);
  report("built-in synthetic CMYK (generated in code, redistributable)", settings, 33, s33);
  CHECK(s33.max_diff <= 5);
  CHECK(s33.mean_diff < 0.3);
  CHECK(s33.flagged > 0);
  CHECK(s33.flag_mismatch * 20 < s33.samples);
  settings.intent = ProofIntent::Perceptual;
  settings.simulate = ProofSimulate::Paper;
  const LutStats p3 = compare_lut(builtin_profile("adobe-rgb")->icc, builtin_profile("display-p3")->icc, settings, 33);
  report("built-in synthetic CMYK, Adobe RGB document on a Display P3 display", settings, 33, p3);
  CHECK(p3.max_diff <= 5);
}

TEST(proof_lut_against_direct_lcms_transform_pinned_cmyk) {
  const std::string here = __FILE__;
  const std::string path = here.substr(0, here.rfind("/color/")) + "/fixtures/colord-FOGRA39L_coated.icc";
  std::ifstream in(path, std::ios::binary);
  ProofSettings settings;
  settings.proof_icc.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  REQUIRE(icc_is_cmyk_output(settings.proof_icc.data(), settings.proof_icc.size()));
  const std::vector<std::uint8_t> &srgb = srgb_profile()->icc;
  for (int size : {17, 33, 65}) {
    const LutStats s = compare_lut(srgb, srgb, settings, size);
    report("colord FOGRA39L (pinned in the repository, CC0, redistributable)", settings, size, s);
    CHECK(s.max_diff <= (size == 17 ? 18 : size == 33 ? 10 : 6));
    CHECK(s.mean_diff < (size == 17 ? 0.5 : 0.15));
  }
  settings.intent = ProofIntent::Perceptual;
  const LutStats p = compare_lut(srgb, srgb, settings, 33);
  report("colord FOGRA39L (pinned in the repository, CC0, redistributable)", settings, 33, p);
  CHECK(p.max_diff <= 10);
}

TEST(proof_lut_against_direct_lcms_transform_system_cmyk) {
  const std::vector<ProofProfileInfo> found = find_cmyk_profiles(system_profile_dirs());
  int measured = 0;
  for (const ProofProfileInfo &p : found) {
    if (p.path == kSyntheticCmykPath) {
      continue;
    }
    ProofSettings settings;
    std::string reason;
    REQUIRE(load_proof_profile(p.path, system_profile_dirs(), settings.proof_icc, reason));
    const std::vector<std::uint8_t> &srgb = srgb_profile()->icc;
    std::string line = p.name + " (" + p.path + ", " + std::to_string(settings.proof_icc.size()) + " bytes; " +
                       intent_text(settings) +
                       "; unit: 8-bit display code values):";
    for (int size : {17, 33, 65}) {
      const LutStats s = compare_lut(srgb, srgb, settings, size);
      report((p.name + " (system profile, not redistributed, recorded only)").c_str(), settings, size, s);
      CHECK(s.max_diff < 1000);
      char part[96];
      std::snprintf(part, sizeof part, " grid %d max %d mean %.3f%s", size, s.max_diff, s.mean_diff,
                    s.max_diff <= (size == 17 ? 18 : size == 33 ? 10 : 6) && s.mean_diff < (size == 17 ? 0.5 : 0.15)
                        ? ""
                        : " (over the pinned-profile bounds)");
      line += part;
    }
    RECORD("system CMYK proof " + line);
    ++measured;
  }
  if (measured == 0) {
    RECORD("system CMYK proof: no CMYK output profile in the system profile folders");
  }
}

TEST(proof_profile_dirs_find_the_user_folder_without_home) {
  const char *saved = std::getenv("HOME");
  const std::string home = saved ? saved : "";
  const std::vector<std::string> with_home = system_profile_dirs();
  unsetenv("HOME");
  const std::string from_passwd = user_home();
  const std::vector<std::string> without_home = system_profile_dirs();
  if (saved) {
    setenv("HOME", home.c_str(), 1);
  }
  CHECK(!from_passwd.empty());
  CHECK(without_home.size() == with_home.size());
  CHECK(without_home.back().rfind(from_passwd + "/", 0) == 0);
}

TEST(proof_gamut_flags_saturated_but_not_neutral_colours) {
  ProofSettings settings;
  settings.proof_icc = synthetic_cmyk_profile();
  const std::vector<ProofProfileInfo> found = find_cmyk_profiles(system_profile_dirs());
  std::string reason;
  if (found.size() > 1) {
    REQUIRE(load_proof_profile(found.front().path, system_profile_dirs(), settings.proof_icc, reason));
  }
  const std::uint16_t rgb[] = {32896, 32896, 32896, 51400, 38550, 25700, 0, 65535, 0, 0, 0, 65535, 65535, 65535, 65535};
  std::uint16_t out[20];
  REQUIRE(proof_transform(srgb_profile()->icc, srgb_profile()->icc, settings, rgb, 5, out, reason));
  std::printf("[proof] gamut flags grey %u skin %u green %u blue %u white %u (%s)\n", out[3], out[7], out[11], out[15],
              out[19], icc_description(settings.proof_icc).c_str());
  CHECK_EQ(out[3], 0);
  CHECK_EQ(out[7], 0);
  CHECK_EQ(out[11], 65535);
  CHECK_EQ(out[15], 65535);
  CHECK_EQ(out[19], 0);
}

TEST(proof_lut_reuses_gamut_alarms_across_display_options) {
  ProofSettings settings;
  settings.proof_icc = synthetic_cmyk_profile();
  const std::vector<std::uint8_t> &srgb = srgb_profile()->icc;
  std::vector<std::uint8_t> alarm;
  ProofLut first;
  std::string reason;
  REQUIRE(build_proof_lut(srgb, srgb, settings, 17, first, reason, &alarm));
  CHECK_EQ(alarm.size(), std::size_t{17 * 17 * 17});
  settings.simulate = ProofSimulate::Paper;
  ProofLut fresh;
  ProofLut reused;
  REQUIRE(build_proof_lut(srgb, srgb, settings, 17, fresh, reason));
  REQUIRE(build_proof_lut(srgb, srgb, settings, 17, reused, reason, &alarm));
  CHECK(fresh.nodes == reused.nodes);
  CHECK_EQ(fresh.out_of_gamut, first.out_of_gamut);
}
