#include "editor/color/proof_lut.hpp"

#include "editor/base/c_handle.hpp"

#include <lcms2.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <pwd.h>
#include <unistd.h>

namespace editor {

namespace {

constexpr cmsUInt16Number kAlarm[3] = {0x0101, 0xFEFE, 0x0303};

using LcmsContext = CHandle<_cmsContext_struct, &cmsDeleteContext>;
using LcmsProfile = CHandle<void, &cmsCloseProfile>;
using LcmsTransform = CHandle<void, &cmsDeleteTransform>;
using LcmsMlu = CHandle<cmsMLU, &cmsMLUfree>;
using LcmsPipeline = CHandle<cmsPipeline, &cmsPipelineFree>;
using LcmsStage = CHandle<cmsStage, &cmsStageFree>;

struct Lcms {
  LcmsContext ctx;
  std::vector<LcmsProfile> profiles;
  std::vector<LcmsTransform> transforms;

  Lcms() : ctx(cmsCreateContext(nullptr, nullptr)) {
    cmsUInt16Number codes[cmsMAXCHANNELS] = {};
    std::copy(std::begin(kAlarm), std::end(kAlarm), codes);
    cmsSetAlarmCodesTHR(ctx.get(), codes);
  }
  cmsHPROFILE open(const std::vector<std::uint8_t> &icc) {
    LcmsProfile p(cmsOpenProfileFromMemTHR(ctx.get(), icc.data(), static_cast<cmsUInt32Number>(icc.size())));
    if (!p) {
      return nullptr;
    }
    profiles.push_back(std::move(p));
    return profiles.back().get();
  }
  cmsHTRANSFORM keep(cmsHTRANSFORM t) {
    LcmsTransform owned(t);
    if (!owned) {
      return nullptr;
    }
    transforms.push_back(std::move(owned));
    return transforms.back().get();
  }
};

bool insert_clut(cmsPipeline *pipe, LcmsStage stage, cmsSAMPLER16 sampler) {
  if (!stage || !cmsStageSampleCLut16bit(stage.get(), sampler, nullptr, 0)) {
    return false;
  }
  if (!cmsPipelineInsertStage(pipe, cmsAT_END, stage.get())) {
    return false;
  }
  stage.release();
  return true;
}

struct Chain {
  cmsHTRANSFORM plain = nullptr;
  cmsHTRANSFORM gamut = nullptr;
};

bool make_chain(Lcms &lcms, const std::vector<std::uint8_t> &source_icc, const std::vector<std::uint8_t> &display_icc,
                const ProofSettings &settings, bool with_gamut, Chain &chain, std::string &reason) {
  cmsHPROFILE src = lcms.open(source_icc);
  cmsHPROFILE proof = lcms.open(settings.proof_icc);
  cmsHPROFILE dst = lcms.open(display_icc);
  if (!src || !proof || !dst) {
    reason = !proof ? "proof profile is not a valid ICC profile" : "document or display profile is not valid";
    return false;
  }
  if (cmsGetColorSpace(proof) != cmsSigCmykData) {
    reason = "proof profile is not a CMYK profile";
    return false;
  }
  const cmsBool bpc = settings.bpc ? TRUE : FALSE;
  cmsUInt32Number proof_intent = INTENT_RELATIVE_COLORIMETRIC;
  cmsBool proof_bpc = TRUE;
  if (settings.simulate == ProofSimulate::Ink) {
    proof_bpc = FALSE;
  } else if (settings.simulate == ProofSimulate::Paper) {
    proof_intent = INTENT_ABSOLUTE_COLORIMETRIC;
    proof_bpc = FALSE;
  }
  const cmsUInt32Number intent = static_cast<cmsUInt32Number>(settings.intent);
  cmsHPROFILE chain_profiles[4] = {src, proof, proof, dst};
  cmsBool chain_bpc[4] = {bpc, bpc, FALSE, proof_bpc};
  cmsUInt32Number intents[4] = {intent, intent, INTENT_RELATIVE_COLORIMETRIC, proof_intent};
  cmsFloat64Number adaptation[4] = {1, 1, 1, 1};
  const cmsUInt32Number flags = cmsFLAGS_NOCACHE | cmsFLAGS_NOOPTIMIZE;
  cmsContext ctx = lcms.ctx.get();
  chain.plain = lcms.keep(cmsCreateExtendedTransform(ctx, 4, chain_profiles, chain_bpc, intents, adaptation, nullptr, 0,
                                                     TYPE_RGB_16, TYPE_RGB_16, flags));
  if (with_gamut) {
    chain.gamut = lcms.keep(cmsCreateExtendedTransform(ctx, 4, chain_profiles, chain_bpc, intents, adaptation, proof, 1,
                                                       TYPE_RGB_16, TYPE_RGB_16, flags | cmsFLAGS_GAMUTCHECK));
  }
  if (!chain.plain || (with_gamut && !chain.gamut)) {
    reason = "lcms2 could not build the proof transform for this profile and intent";
    return false;
  }
  return true;
}

bool is_alarm(const std::uint16_t *v) { return v[0] == kAlarm[0] && v[1] == kAlarm[1] && v[2] == kAlarm[2]; }

void run_chain(const Chain &chain, const std::uint16_t *rgb, std::size_t pixels, std::uint16_t *out,
               std::vector<std::uint8_t> &alarm) {
  std::vector<std::uint16_t> plain(pixels * 3);
  cmsDoTransform(chain.plain, rgb, plain.data(), static_cast<cmsUInt32Number>(pixels));
  if (chain.gamut) {
    std::vector<std::uint16_t> gamut(pixels * 3);
    cmsDoTransform(chain.gamut, rgb, gamut.data(), static_cast<cmsUInt32Number>(pixels));
    alarm.assign(pixels, 0);
    for (std::size_t i = 0; i < pixels; ++i) {
      alarm[i] = is_alarm(gamut.data() + i * 3) ? 1 : 0;
    }
  }
  for (std::size_t i = 0; i < pixels; ++i) {
    const std::uint16_t *p = plain.data() + i * 3;
    out[i * 4] = p[0];
    out[i * 4 + 1] = p[1];
    out[i * 4 + 2] = p[2];
    out[i * 4 + 3] = alarm[i] != 0 && !is_alarm(p) ? 65535 : 0;
  }
}

constexpr double kInkDensity = 0.9;
constexpr double kBlackDensity = 0.88;
constexpr double kMix[9] = {0.82, 0.12, 0.06, 0.1, 0.8, 0.1, 0.04, 0.14, 0.82};
constexpr double kToXyz[9] = {0.4360747, 0.3850649, 0.1430804, 0.2225045, 0.7168786,
                              0.0606169, 0.0139322, 0.0971045, 0.7141733};
constexpr double kPaper[3] = {0.95, 0.94, 0.88};

void mul3(const double *m, const double *v, double *out) {
  for (int i = 0; i < 3; ++i) {
    out[i] = m[i * 3] * v[0] + m[i * 3 + 1] * v[1] + m[i * 3 + 2] * v[2];
  }
}

bool inverse3(const double *m, double *out) {
  const double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
                     m[2] * (m[3] * m[7] - m[4] * m[6]);
  if (std::fabs(det) < 1e-12) {
    return false;
  }
  out[0] = (m[4] * m[8] - m[5] * m[7]) / det;
  out[1] = (m[2] * m[7] - m[1] * m[8]) / det;
  out[2] = (m[1] * m[5] - m[2] * m[4]) / det;
  out[3] = (m[5] * m[6] - m[3] * m[8]) / det;
  out[4] = (m[0] * m[8] - m[2] * m[6]) / det;
  out[5] = (m[2] * m[3] - m[0] * m[5]) / det;
  out[6] = (m[3] * m[7] - m[4] * m[6]) / det;
  out[7] = (m[1] * m[6] - m[0] * m[7]) / det;
  out[8] = (m[0] * m[4] - m[1] * m[3]) / det;
  return true;
}

void lab_out(const double *linear_rgb, cmsUInt16Number *out) {
  double xyz[3];
  mul3(kToXyz, linear_rgb, xyz);
  cmsCIEXYZ x{xyz[0], xyz[1], xyz[2]};
  cmsCIELab lab;
  cmsXYZ2Lab(cmsD50_XYZ(), &lab, &x);
  cmsFloat2LabEncodedV2(out, &lab);
}

cmsInt32Number forward_sampler(const cmsUInt16Number in[], cmsUInt16Number out[], void *) {
  double ink[4];
  for (int i = 0; i < 4; ++i) {
    ink[i] = in[i] / 65535.0;
  }
  const double k = 1 - kBlackDensity * ink[3];
  const double t[3] = {(1 - kInkDensity * ink[0]) * k, (1 - kInkDensity * ink[1]) * k, (1 - kInkDensity * ink[2]) * k};
  double rgb[3];
  mul3(kMix, t, rgb);
  lab_out(rgb, out);
  return TRUE;
}

cmsInt32Number inverse_sampler(const cmsUInt16Number in[], cmsUInt16Number out[], void *) {
  cmsCIELab lab;
  cmsLabEncoded2FloatV2(&lab, in);
  cmsCIEXYZ x;
  cmsLab2XYZ(cmsD50_XYZ(), &x, &lab);
  double from_xyz[9];
  double unmix[9];
  inverse3(kToXyz, from_xyz);
  inverse3(kMix, unmix);
  const double xyz[3] = {x.X, x.Y, x.Z};
  double rgb[3];
  mul3(from_xyz, xyz, rgb);
  double t[3];
  mul3(unmix, rgb, t);
  const double floor_t = (1 - kInkDensity) * (1 - kBlackDensity);
  for (double &v : t) {
    v = std::clamp(v, floor_t, 1.0);
  }
  const double kf = std::clamp(std::max({t[0], t[1], t[2]}), 1 - kBlackDensity, 1.0);
  for (int i = 0; i < 3; ++i) {
    const double ink = std::clamp((1 - t[i] / kf) / kInkDensity, 0.0, 1.0);
    out[i] = static_cast<cmsUInt16Number>(std::lround(ink * 65535));
  }
  out[3] = static_cast<cmsUInt16Number>(std::lround(std::clamp((1 - kf) / kBlackDensity, 0.0, 1.0) * 65535));
  return TRUE;
}

std::vector<std::uint8_t> make_synthetic_cmyk() {
  const LcmsContext ctx(cmsCreateContext(nullptr, nullptr));
  const LcmsProfile h(cmsCreateProfilePlaceholder(ctx.get()));
  const LcmsMlu desc(cmsMLUalloc(ctx.get(), 1));
  const LcmsMlu copyright(cmsMLUalloc(ctx.get(), 1));
  const LcmsPipeline a2b(cmsPipelineAlloc(ctx.get(), 4, 3));
  const LcmsPipeline b2a(cmsPipelineAlloc(ctx.get(), 3, 4));
  std::vector<std::uint8_t> bytes;
  if (!h || !desc || !copyright || !a2b || !b2a ||
      !insert_clut(a2b.get(), LcmsStage(cmsStageAllocCLut16bit(ctx.get(), 11, 4, 3, nullptr)), forward_sampler) ||
      !insert_clut(b2a.get(), LcmsStage(cmsStageAllocCLut16bit(ctx.get(), 33, 3, 4, nullptr)), inverse_sampler)) {
    return bytes;
  }
  cmsSetProfileVersion(h.get(), 2.1);
  cmsSetDeviceClass(h.get(), cmsSigOutputClass);
  cmsSetColorSpace(h.get(), cmsSigCmykData);
  cmsSetPCS(h.get(), cmsSigLabData);
  cmsMLUsetASCII(desc.get(), "en", "US", "Dopame Synthetic CMYK");
  cmsWriteTag(h.get(), cmsSigProfileDescriptionTag, desc.get());
  cmsMLUsetASCII(copyright.get(), "en", "US", "No copyright, use freely");
  cmsWriteTag(h.get(), cmsSigCopyrightTag, copyright.get());
  double paper[3];
  mul3(kToXyz, kPaper, paper);
  cmsCIEXYZ white{paper[0], paper[1], paper[2]};
  cmsWriteTag(h.get(), cmsSigMediaWhitePointTag, &white);
  cmsWriteTag(h.get(), cmsSigAToB0Tag, a2b.get());
  cmsWriteTag(h.get(), cmsSigBToA0Tag, b2a.get());
  cmsUInt32Number size = 0;
  if (cmsSaveProfileToMem(h.get(), nullptr, &size) && size > 0) {
    bytes.resize(size);
    if (!cmsSaveProfileToMem(h.get(), bytes.data(), &size)) {
      bytes.clear();
    }
  }
  return bytes;
}

std::vector<std::uint8_t> read_file(const std::filesystem::path &path, std::size_t limit) {
  std::ifstream in(path, std::ios::binary);
  std::vector<std::uint8_t> out;
  if (!in) {
    return out;
  }
  out.resize(limit);
  in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(limit));
  out.resize(static_cast<std::size_t>(in.gcount()));
  return out;
}

}

bool build_proof_lut(const std::vector<std::uint8_t> &source_icc, const std::vector<std::uint8_t> &display_icc,
                     const ProofSettings &settings, int size, ProofLut &out, std::string &reason,
                     std::vector<std::uint8_t> *gamut_alarm) {
  if (size < 2 || size > 65) {
    reason = "lut size must be between 2 and 65";
    return false;
  }
  const std::size_t n = static_cast<std::size_t>(size);
  const std::size_t count = n * n * n;
  const bool cached = gamut_alarm && gamut_alarm->size() == count;
  Lcms lcms;
  Chain chain;
  if (!make_chain(lcms, source_icc, display_icc, settings, !cached, chain, reason)) {
    return false;
  }
  std::vector<std::uint16_t> grid(count * 3);
  for (std::size_t b = 0; b < n; ++b) {
    for (std::size_t g = 0; g < n; ++g) {
      for (std::size_t r = 0; r < n; ++r) {
        std::uint16_t *p = grid.data() + ((b * n + g) * n + r) * 3;
        p[0] = static_cast<std::uint16_t>((r * 65535 + (n - 1) / 2) / (n - 1));
        p[1] = static_cast<std::uint16_t>((g * 65535 + (n - 1) / 2) / (n - 1));
        p[2] = static_cast<std::uint16_t>((b * 65535 + (n - 1) / 2) / (n - 1));
      }
    }
  }
  out.size = size;
  out.nodes.assign(count * 4, 0);
  std::vector<std::uint8_t> alarm = cached ? *gamut_alarm : std::vector<std::uint8_t>();
  run_chain(chain, grid.data(), count, out.nodes.data(), alarm);
  if (gamut_alarm && !cached) {
    *gamut_alarm = alarm;
  }
  out.out_of_gamut = 0;
  for (std::size_t i = 0; i < count; ++i) {
    out.out_of_gamut += out.nodes[i * 4 + 3] != 0 ? 1 : 0;
  }
  return true;
}

bool proof_transform(const std::vector<std::uint8_t> &source_icc, const std::vector<std::uint8_t> &display_icc,
                     const ProofSettings &settings, const std::uint16_t *rgb, std::size_t pixels, std::uint16_t *out,
                     std::string &reason) {
  Lcms lcms;
  Chain chain;
  if (!make_chain(lcms, source_icc, display_icc, settings, true, chain, reason)) {
    return false;
  }
  std::vector<std::uint8_t> alarm;
  run_chain(chain, rgb, pixels, out, alarm);
  return true;
}

std::array<float, 4> sample_proof_lut(const ProofLut &lut, float r, float g, float b) {
  const int n = lut.size;
  const float s = static_cast<float>(n - 1);
  const float x = std::clamp(r, 0.0f, 1.0f) * s;
  const float y = std::clamp(g, 0.0f, 1.0f) * s;
  const float z = std::clamp(b, 0.0f, 1.0f) * s;
  const int x0 = std::min(static_cast<int>(x), n - 2);
  const int y0 = std::min(static_cast<int>(y), n - 2);
  const int z0 = std::min(static_cast<int>(z), n - 2);
  const float fx = x - static_cast<float>(x0);
  const float fy = y - static_cast<float>(y0);
  const float fz = z - static_cast<float>(z0);
  auto node = [&](int dx, int dy, int dz, int c) {
    const std::size_t i = (static_cast<std::size_t>(z0 + dz) * static_cast<std::size_t>(n) +
                           static_cast<std::size_t>(y0 + dy)) *
                              static_cast<std::size_t>(n) +
                          static_cast<std::size_t>(x0 + dx);
    return static_cast<float>(lut.nodes[i * 4 + static_cast<std::size_t>(c)]) / 65535.0f;
  };
  std::array<float, 4> out{};
  for (int c = 0; c < 4; ++c) {
    const float p000 = node(0, 0, 0, c);
    const float p111 = node(1, 1, 1, c);
    float c1 = 0;
    float c2 = 0;
    float c3 = 0;
    if (fx >= fy && fy >= fz) {
      c1 = node(1, 0, 0, c) - p000;
      c2 = node(1, 1, 0, c) - node(1, 0, 0, c);
      c3 = p111 - node(1, 1, 0, c);
    } else if (fx >= fz && fz >= fy) {
      c1 = node(1, 0, 0, c) - p000;
      c2 = p111 - node(1, 0, 1, c);
      c3 = node(1, 0, 1, c) - node(1, 0, 0, c);
    } else if (fz >= fx && fx >= fy) {
      c1 = node(1, 0, 1, c) - node(0, 0, 1, c);
      c2 = p111 - node(1, 0, 1, c);
      c3 = node(0, 0, 1, c) - p000;
    } else if (fy >= fx && fx >= fz) {
      c1 = node(1, 1, 0, c) - node(0, 1, 0, c);
      c2 = node(0, 1, 0, c) - p000;
      c3 = p111 - node(1, 1, 0, c);
    } else if (fy >= fz && fz >= fx) {
      c1 = p111 - node(0, 1, 1, c);
      c2 = node(0, 1, 0, c) - p000;
      c3 = node(0, 1, 1, c) - node(0, 1, 0, c);
    } else {
      c1 = p111 - node(0, 1, 1, c);
      c2 = node(0, 1, 1, c) - node(0, 0, 1, c);
      c3 = node(0, 0, 1, c) - p000;
    }
    out[static_cast<std::size_t>(c)] = p000 + c1 * fx + c2 * fy + c3 * fz;
  }
  return out;
}

bool icc_is_cmyk_output(const std::uint8_t *data, std::size_t size) {
  return size >= 128 && std::memcmp(data + 36, "acsp", 4) == 0 && std::memcmp(data + 12, "prtr", 4) == 0 &&
         std::memcmp(data + 16, "CMYK", 4) == 0;
}

std::string icc_description(const std::vector<std::uint8_t> &icc) {
  const LcmsContext ctx(cmsCreateContext(nullptr, nullptr));
  const LcmsProfile h(cmsOpenProfileFromMemTHR(ctx.get(), icc.data(), static_cast<cmsUInt32Number>(icc.size())));
  char buf[256] = {};
  if (!h || cmsGetProfileInfoASCII(h.get(), cmsInfoDescription, "en", "US", buf, sizeof buf) == 0) {
    return {};
  }
  return buf;
}

const std::vector<std::uint8_t> &synthetic_cmyk_profile() {
  static const std::vector<std::uint8_t> bytes = make_synthetic_cmyk();
  return bytes;
}

std::string user_home() {
  if (const char *home = std::getenv("HOME"); home && *home) {
    return home;
  }
  std::vector<char> buf(16384);
  passwd entry{};
  passwd *found = nullptr;
  if (getpwuid_r(getuid(), &entry, buf.data(), buf.size(), &found) == 0 && found && found->pw_dir) {
    return found->pw_dir;
  }
  return {};
}

std::vector<std::string> system_profile_dirs() {
  std::vector<std::string> dirs;
  const std::string home = user_home();
#ifdef __APPLE__
  dirs = {"/System/Library/ColorSync/Profiles", "/Library/ColorSync/Profiles"};
  if (!home.empty()) {
    dirs.push_back(home + "/Library/ColorSync/Profiles");
  }
#else
  dirs = {"/usr/share/color/icc", "/usr/local/share/color/icc"};
  if (!home.empty()) {
    dirs.push_back(home + "/.local/share/icc");
    dirs.push_back(home + "/.color/icc");
  }
#endif
  return dirs;
}

std::vector<ProofProfileInfo> find_cmyk_profiles(const std::vector<std::string> &dirs) {
  namespace fs = std::filesystem;
  std::vector<ProofProfileInfo> found;
  for (const std::string &dir : dirs) {
    std::error_code ec;
    fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
      continue;
    }
    for (; it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (ec) {
        break;
      }
      if (it.depth() > 2) {
        it.disable_recursion_pending();
      }
      std::error_code fec;
      if (!it->is_regular_file(fec) || it->file_size(fec) > (64u << 20)) {
        continue;
      }
      const std::vector<std::uint8_t> head = read_file(it->path(), 128);
      if (!icc_is_cmyk_output(head.data(), head.size())) {
        continue;
      }
      const std::vector<std::uint8_t> icc = read_file(it->path(), static_cast<std::size_t>(it->file_size(fec)));
      std::string name = icc_description(icc);
      if (name.empty()) {
        continue;
      }
      found.push_back({name, it->path().string()});
    }
  }
  std::sort(found.begin(), found.end(), [](const ProofProfileInfo &a, const ProofProfileInfo &b) {
    return a.name != b.name ? a.name < b.name : a.path < b.path;
  });
  found.push_back({icc_description(synthetic_cmyk_profile()), kSyntheticCmykPath});
  return found;
}

bool load_proof_profile(const std::string &path, const std::vector<std::string> &dirs, std::vector<std::uint8_t> &icc,
                        std::string &reason) {
  if (path == kSyntheticCmykPath) {
    icc = synthetic_cmyk_profile();
    return !icc.empty();
  }
  for (const ProofProfileInfo &p : find_cmyk_profiles(dirs)) {
    if (p.path == path) {
      icc = read_file(path, 64u << 20);
      return icc_is_cmyk_output(icc.data(), icc.size());
    }
  }
  reason = "not a CMYK profile in the system profile folders: " + path;
  return false;
}

}
