#include "editor/base/blob.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/color/proof_lut.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/kernel/readers.hpp"

#include <deque>
#include <mutex>

namespace editor {

namespace {

constexpr std::size_t kGamutCacheEntries = 8;

}

ProofResult Readers::proof_lut(const Document &doc, ProofSettings settings, ProofDisplay display, int size,
                               const std::string &path) {
  std::string reason;
  if (!load_proof_profile(path, system_profile_dirs(), settings.proof_icc, reason)) {
    fail(StatusCode::NotFound, reason);
  }
  const ProfilePtr &source = doc.state.profile ? doc.state.profile : srgb_profile();
  const ProfilePtr target = display == ProofDisplay::DisplayP3 ? builtin_profile("display-p3") : srgb_profile();
  const std::string gamut_key = source->hash + "|" + path + "|" + std::to_string(static_cast<int>(settings.intent)) + "|" +
                                (settings.bpc ? "1" : "0") + "|" + std::to_string(size);
  static std::mutex cache_mutex;
  static std::deque<std::pair<std::string, std::vector<std::uint8_t>>> cache;
  std::vector<std::uint8_t> alarm;
  {
    std::lock_guard<std::mutex> lock(cache_mutex);
    for (const auto &entry : cache) {
      if (entry.first == gamut_key) {
        alarm = entry.second;
      }
    }
  }
  ProofResult out;
  out.reused = !alarm.empty();
  if (!build_proof_lut(source->icc, target->icc, settings, size, out.lut, reason, &alarm)) {
    fail(StatusCode::Unsupported, reason);
  }
  if (!out.reused) {
    std::lock_guard<std::mutex> lock(cache_mutex);
    cache.emplace_back(gamut_key, alarm);
    if (cache.size() > kGamutCacheEntries) {
      cache.pop_front();
    }
  }
  out.name = icc_description(settings.proof_icc);
  return out;
}

}
