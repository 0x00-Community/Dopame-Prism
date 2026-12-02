#include "editor/worker/methods.hpp"

#include "editor/color/color_profile.hpp"
#include "editor/color/proof_lut.hpp"
#include "editor/document/args/args.hpp"

#include <chrono>
#include <cstring>

namespace editor {
namespace methods {

Reply proof_profiles(Kernel &, const Json &, const InFrame &) {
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

Reply proof_lut(Kernel &k, const Json &payload, const InFrame &) {
  static const NameEntry<ProofIntent> kIntents[] = {{"perceptual", ProofIntent::Perceptual},
                                                     {"relative", ProofIntent::Relative},
                                                     {"saturation", ProofIntent::Saturation},
                                                     {"absolute", ProofIntent::Absolute}};
  static const NameEntry<ProofSimulate> kSimulate[] = {
      {"none", ProofSimulate::None}, {"ink", ProofSimulate::Ink}, {"paper", ProofSimulate::Paper}};
  static const NameEntry<ProofDisplay> kDisplays[] = {{"srgb", ProofDisplay::Srgb},
                                                       {"display-p3", ProofDisplay::DisplayP3}};
  Document &doc = k.documents().find(get_string(payload, "document_id"));
  const auto start = std::chrono::steady_clock::now();
  ProofSettings settings;
  settings.intent = get_enum_or(payload, "intent", kIntents, ProofIntent::Relative);
  settings.bpc = get_bool_or(payload, "bpc", true);
  settings.simulate = get_enum_or(payload, "simulate", kSimulate, ProofSimulate::None);
  const ProofDisplay display = get_enum_or(payload, "display", kDisplays, ProofDisplay::Srgb);
  const int size = static_cast<int>(get_int_or(payload, "size", 33));
  if (size != 17 && size != 33 && size != 65) {
    fail(StatusCode::InvalidArgument, "size must be 17, 33 or 65");
  }
  const std::string path = get_string(payload, "profile");
  ProofResult proof = k.readers().proof_lut(doc, settings, display, size, path);
  Blob blob = make_blob(proof.lut.nodes.size() * 2);
  std::memcpy(blob.bytes(), proof.lut.nodes.data(), blob.size);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  return {Json{{"size", size},
               {"format", "rgba16"},
               {"name", proof.name},
               {"out_of_gamut", proof.lut.out_of_gamut},
               {"build_ms", ms},
               {"gamut_cached", proof.reused}},
          std::move(blob)};
}

}
}
