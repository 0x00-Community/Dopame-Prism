#include "editor/base/blob.hpp"
#include "editor/base/color_profile.hpp"
#include "editor/base/proof_lut.hpp"
#include "editor/document/args.hpp"
#include "editor/document/kernel.hpp"

#include <chrono>
#include <cstring>

namespace editor {

Reply Kernel::proof_profiles(const Json &) {
  Json list = Json::array();
  const std::vector<ProofProfileInfo> found = find_cmyk_profiles(system_profile_dirs());
  for (const ProofProfileInfo &p : found) {
    list.push_back(Json{{"name", p.name}, {"path", p.path}, {"synthetic", p.path == kSyntheticCmykPath}});
  }
  std::string working = kSyntheticCmykPath;
  for (const ProofProfileInfo &p : found) {
    if (p.name.find("SWOP") != std::string::npos || p.name.find("Generic CMYK") != std::string::npos) {
      working = p.path;
      break;
    }
  }
  if (working == kSyntheticCmykPath && found.size() > 1) {
    working = found.front().path;
  }
  return {Json{{"profiles", std::move(list)}, {"working", working}}, {}};
}

Reply Kernel::proof_lut(const Json &payload) {
  static const NameEntry<ProofIntent> kIntents[] = {{"perceptual", ProofIntent::Perceptual},
                                                     {"relative", ProofIntent::Relative},
                                                     {"saturation", ProofIntent::Saturation},
                                                     {"absolute", ProofIntent::Absolute}};
  static const NameEntry<ProofSimulate> kSimulate[] = {
      {"none", ProofSimulate::None}, {"ink", ProofSimulate::Ink}, {"paper", ProofSimulate::Paper}};
  static const NameEntry<int> kDisplays[] = {{"srgb", 0}, {"display-p3", 1}};
  Document &doc = document_for(payload);
  const auto start = std::chrono::steady_clock::now();
  ProofSettings settings;
  settings.intent = get_enum_or(payload, "intent", kIntents, ProofIntent::Relative);
  settings.bpc = get_bool_or(payload, "bpc", true);
  settings.simulate = get_enum_or(payload, "simulate", kSimulate, ProofSimulate::None);
  const int display = get_enum_or(payload, "display", kDisplays, 0);
  const int size = static_cast<int>(get_int_or(payload, "size", 33));
  if (size != 17 && size != 33 && size != 65) {
    fail(StatusCode::InvalidArgument, "size must be 17, 33 or 65");
  }
  const std::string path = get_string(payload, "profile");
  std::string reason;
  if (!load_proof_profile(path, system_profile_dirs(), settings.proof_icc, reason)) {
    fail(StatusCode::NotFound, reason);
  }
  const ProfilePtr &source = doc.state.profile ? doc.state.profile : srgb_profile();
  const ProfilePtr target = display == 1 ? builtin_profile("display-p3") : srgb_profile();
  ProofLut lut;
  if (!build_proof_lut(source->icc, target->icc, settings, size, lut, reason)) {
    fail(StatusCode::Unsupported, reason);
  }
  Blob blob = make_blob(lut.nodes.size() * 2);
  std::memcpy(blob.bytes(), lut.nodes.data(), blob.size);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  return {Json{{"size", size},
               {"format", "rgba16"},
               {"name", icc_description(settings.proof_icc)},
               {"out_of_gamut", lut.out_of_gamut},
               {"build_ms", ms}},
          std::move(blob)};
}

}
