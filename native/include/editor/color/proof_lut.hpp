#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

enum class ProofIntent { Perceptual = 0, Relative = 1, Saturation = 2, Absolute = 3 };
enum class ProofSimulate { None, Ink, Paper };

struct ProofSettings {
  std::vector<std::uint8_t> proof_icc;
  ProofIntent intent = ProofIntent::Relative;
  bool bpc = true;
  ProofSimulate simulate = ProofSimulate::None;
};

struct ProofLut {
  int size = 0;
  std::vector<std::uint16_t> nodes;
  std::size_t out_of_gamut = 0;
};

struct ProofProfileInfo {
  std::string name;
  std::string path;
};

constexpr const char *kSyntheticCmykPath = "builtin:synthetic-cmyk";

bool build_proof_lut(const std::vector<std::uint8_t> &source_icc, const std::vector<std::uint8_t> &display_icc,
                     const ProofSettings &settings, int size, ProofLut &out, std::string &reason,
                     std::vector<std::uint8_t> *gamut_alarm = nullptr);
bool proof_transform(const std::vector<std::uint8_t> &source_icc, const std::vector<std::uint8_t> &display_icc,
                     const ProofSettings &settings, const std::uint16_t *rgb, std::size_t pixels, std::uint16_t *out,
                     std::string &reason);
std::array<float, 4> sample_proof_lut(const ProofLut &lut, float r, float g, float b);

bool icc_is_cmyk_output(const std::uint8_t *data, std::size_t size);
std::string icc_description(const std::vector<std::uint8_t> &icc);
const std::vector<std::uint8_t> &synthetic_cmyk_profile();
std::vector<ProofProfileInfo> find_cmyk_profiles(const std::vector<std::string> &dirs);
std::string user_home();
std::vector<std::string> system_profile_dirs();
bool load_proof_profile(const std::string &path, const std::vector<std::string> &dirs, std::vector<std::uint8_t> &icc,
                        std::string &reason);

}
