#include "editor/color/color_profile.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/text_encoding.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace editor {

namespace {

constexpr std::uint32_t sig(const char (&s)[5]) {
  return (static_cast<std::uint32_t>(static_cast<unsigned char>(s[0])) << 24) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(s[1])) << 16) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(s[2])) << 8) |
         static_cast<std::uint32_t>(static_cast<unsigned char>(s[3]));
}

constexpr std::size_t kHeaderSize = 128;
constexpr std::size_t kMaxTags = 256;
constexpr std::array<double, 3> kD50{{0.9642, 1.0, 0.8249}};

double s15(const std::uint8_t *p) { return static_cast<std::int32_t>(load_be32(p)) / 65536.0; }

std::int32_t to_s15(double v) { return static_cast<std::int32_t>(std::lround(v * 65536.0)); }

struct TagView {
  const std::uint8_t *data = nullptr;
  std::size_t size = 0;
};

using Tags = std::map<std::uint32_t, TagView>;

bool read_xyz(const TagView &tag, std::array<double, 3> &out) {
  if (tag.size < 20 || load_be32(tag.data) != sig("XYZ ")) {
    return false;
  }
  for (int i = 0; i < 3; ++i) {
    out[static_cast<std::size_t>(i)] = s15(tag.data + 8 + i * 4);
  }
  return true;
}

constexpr int kParamCount[5] = {1, 3, 4, 5, 7};

bool read_curve(const TagView &tag, ToneCurve &out) {
  if (tag.size < 12) {
    return false;
  }
  const std::uint32_t type = load_be32(tag.data);
  if (type == sig("curv")) {
    const std::uint32_t count = load_be32(tag.data + 8);
    if (tag.size < 12 + std::size_t{count} * 2) {
      return false;
    }
    out = ToneCurve{};
    if (count == 0) {
      return true;
    }
    if (count == 1) {
      out.params[0] = load_be16(tag.data + 12) / 256.0;
      return out.params[0] > 0;
    }
    out.kind = ToneCurve::Kind::Table;
    out.table.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) {
      out.table[i] = load_be16(tag.data + 12 + i * 2);
    }
    return true;
  }
  if (type == sig("para")) {
    const int fn = load_be16(tag.data + 8);
    if (fn < 0 || fn > 4) {
      return false;
    }
    const int n = kParamCount[fn];
    if (tag.size < 12 + static_cast<std::size_t>(n) * 4) {
      return false;
    }
    out = ToneCurve{};
    out.function = fn;
    out.params = {{1, 1, 0, 0, 0, 0, 0}};
    for (int i = 0; i < n; ++i) {
      out.params[static_cast<std::size_t>(i)] = s15(tag.data + 12 + i * 4);
    }
    return out.params[0] > 0;
  }
  return false;
}

std::string read_text(const TagView &tag) {
  if (tag.size < 12) {
    return {};
  }
  const std::uint32_t type = load_be32(tag.data);
  if (type == sig("desc")) {
    const std::uint32_t count = load_be32(tag.data + 8);
    if (count == 0 || tag.size < 12 + std::size_t{count}) {
      return {};
    }
    std::string s(reinterpret_cast<const char *>(tag.data + 12), count);
    return s.substr(0, s.find('\0'));
  }
  if (type == sig("mluc") && tag.size >= 28) {
    const std::uint32_t records = load_be32(tag.data + 8);
    if (records == 0) {
      return {};
    }
    const std::uint32_t len = load_be32(tag.data + 20);
    const std::uint32_t off = load_be32(tag.data + 24);
    if (std::size_t{off} + len > tag.size) {
      return {};
    }
    std::vector<std::uint16_t> units;
    for (std::uint32_t i = 0; i + 1 < len; i += 2) {
      const std::uint16_t c = load_be16(tag.data + off + i);
      if (c == 0) {
        break;
      }
      units.push_back(c);
    }
    return utf16_to_utf8(units);
  }
  return {};
}

std::array<double, 3> xyz_of(const Chromaticity &c) { return {{c.x / c.y, 1.0, (1.0 - c.x - c.y) / c.y}}; }

Matrix3 column_matrix(const std::array<double, 3> &a, const std::array<double, 3> &b, const std::array<double, 3> &c) {
  return {{a[0], b[0], c[0], a[1], b[1], c[1], a[2], b[2], c[2]}};
}

std::array<double, 3> apply_matrix(const Matrix3 &m, const std::array<double, 3> &v) {
  return {{m[0] * v[0] + m[1] * v[1] + m[2] * v[2], m[3] * v[0] + m[4] * v[1] + m[5] * v[2],
           m[6] * v[0] + m[7] * v[1] + m[8] * v[2]}};
}

Matrix3 bradford(const std::array<double, 3> &from, const std::array<double, 3> &to) {
  const Matrix3 b{{0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296}};
  Matrix3 bi{};
  invert(b, bi);
  const auto s = apply_matrix(b, from);
  const auto d = apply_matrix(b, to);
  const Matrix3 scale{{d[0] / s[0], 0, 0, 0, d[1] / s[1], 0, 0, 0, d[2] / s[2]}};
  return multiply(bi, multiply(scale, b));
}

using Writer = ByteWriter<std::vector<std::uint8_t>>;

void put_s15(Writer &w, double v) { w.u32(static_cast<std::uint32_t>(to_s15(v))); }

void pad4(Writer &w) { w.zeros((4 - w.out().size() % 4) % 4); }

std::vector<std::uint8_t> mluc(const std::string &text) {
  std::vector<std::uint8_t> bytes;
  Writer w(bytes);
  w.u32(sig("mluc"));
  w.u32(0);
  w.u32(1);
  w.u32(12);
  w.u16(static_cast<std::uint16_t>(('e' << 8) | 'n'));
  w.u16(static_cast<std::uint16_t>(('U' << 8) | 'S'));
  const std::vector<std::uint16_t> units = utf8_to_utf16(text);
  w.u32(static_cast<std::uint32_t>(units.size() * 2));
  w.u32(28);
  for (std::uint16_t c : units) {
    w.u16(c);
  }
  pad4(w);
  return bytes;
}

std::vector<std::uint8_t> xyz_tag(const std::array<double, 3> &v) {
  std::vector<std::uint8_t> bytes;
  Writer w(bytes);
  w.u32(sig("XYZ "));
  w.u32(0);
  for (double d : v) {
    put_s15(w, d);
  }
  return bytes;
}

std::vector<std::uint8_t> curve_tag(const ToneCurve &c) {
  std::vector<std::uint8_t> bytes;
  Writer w(bytes);
  if (c.kind == ToneCurve::Kind::Table) {
    w.u32(sig("curv"));
    w.u32(0);
    w.u32(static_cast<std::uint32_t>(c.table.size()));
    for (std::uint16_t v : c.table) {
      w.u16(v);
    }
    pad4(w);
    return bytes;
  }
  w.u32(sig("para"));
  w.u32(0);
  w.u16(static_cast<std::uint16_t>(c.function));
  w.u16(0);
  for (int i = 0; i < kParamCount[c.function]; ++i) {
    put_s15(w, c.params[static_cast<std::size_t>(i)]);
  }
  return bytes;
}

std::vector<std::uint8_t> sf32_tag(const Matrix3 &m) {
  std::vector<std::uint8_t> bytes;
  Writer w(bytes);
  w.u32(sig("sf32"));
  w.u32(0);
  for (double d : m) {
    put_s15(w, d);
  }
  return bytes;
}

ToneCurve srgb_curve() {
  ToneCurve c;
  c.function = 3;
  c.params = {{2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045, 0, 0}};
  return c;
}

ToneCurve gamma_curve(double g) {
  ToneCurve c;
  c.params[0] = g;
  return c;
}

struct Builtin {
  const char *key;
  ProfileSpec spec;
};

const std::vector<Builtin> &builtins() {
  static const std::vector<Builtin> list = [] {
    const Chromaticity d65{0.3127, 0.3290};
    const Chromaticity d50{0.3457, 0.3585};
    return std::vector<Builtin>{
        {"srgb", {"sRGB IEC61966-2.1", {0.64, 0.33}, {0.30, 0.60}, {0.15, 0.06}, d65, srgb_curve()}},
        {"display-p3", {"Display P3", {0.680, 0.320}, {0.265, 0.690}, {0.150, 0.060}, d65, srgb_curve()}},
        {"adobe-rgb", {"Adobe RGB (1998)", {0.64, 0.33}, {0.21, 0.71}, {0.15, 0.06}, d65, gamma_curve(563.0 / 256)}},
        {"prophoto-rgb", {"ProPhoto RGB", {0.7347, 0.2653}, {0.1596, 0.8404}, {0.0366, 0.0001}, d50, gamma_curve(1.8)}},
    };
  }();
  return list;
}

}

double toe_of(const ToneCurve &c) {
  if (c.kind != ToneCurve::Kind::Parametric || c.function < 3 || !(c.params[4] > 0.0) || !(c.params[4] < 1.0)) {
    return -1.0;
  }
  return c.params[4];
}

bool well_behaved(const ToneCurve &c) {
  constexpr double kDrop = 1e-4;
  double top = 0.0;
  if (c.kind == ToneCurve::Kind::Table) {
    for (std::size_t i = 0; i < c.table.size(); ++i) {
      const double v = static_cast<double>(c.table[i]) / 65535.0;
      if (i > 0 && v < top - kDrop) {
        return false;
      }
      top = std::max(top, v);
    }
    return true;
  }
  constexpr int kSamples = 65535;
  for (int i = 0; i <= kSamples; ++i) {
    const double v = c.linear(static_cast<double>(i) / kSamples);
    if (!std::isfinite(v) || !std::isfinite(static_cast<float>(v)) || (i > 0 && v < top - kDrop)) {
      return false;
    }
    top = std::max(top, v);
  }
  const double d = toe_of(c);
  if (d > 0.0) {
    const double below = c.params[3] * d + (c.function == 4 ? c.params[6] : 0.0);
    if (!std::isfinite(below) || below > c.linear(d) + kDrop || c.params[3] < 0.0) {
      return false;
    }
  }
  return true;
}

double ToneCurve::linear(double encoded) const {
  const double x = std::clamp(encoded, 0.0, 1.0);
  if (kind == Kind::Table) {
    if (table.empty()) {
      return x;
    }
    const double pos = x * static_cast<double>(table.size() - 1);
    const std::size_t i = std::min(static_cast<std::size_t>(pos), table.size() - 1);
    const std::size_t j = std::min(i + 1, table.size() - 1);
    const double f = pos - static_cast<double>(i);
    return (table[i] * (1 - f) + table[j] * f) / 65535.0;
  }
  const auto &p = params;
  auto pw = [&](double base) { return base > 0 ? std::pow(base, p[0]) : 0.0; };
  switch (function) {
  case 0:
    return pw(x);
  case 1:
    return pw(p[1] * x + p[2]);
  case 2:
    return pw(p[1] * x + p[2]) + p[3];
  case 3:
    return x >= p[4] ? pw(p[1] * x + p[2]) : p[3] * x;
  default:
    return x >= p[4] ? pw(p[1] * x + p[2]) + p[5] : p[3] * x + p[6];
  }
}

bool ToneCurve::same_as(const ToneCurve &other, double tolerance) const {
  for (int i = 0; i <= 64; ++i) {
    const double x = i / 64.0;
    if (std::fabs(linear(x) - other.linear(x)) > tolerance) {
      return false;
    }
  }
  return true;
}

Matrix3 multiply(const Matrix3 &a, const Matrix3 &b) {
  Matrix3 r{};
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      double s = 0;
      for (int k = 0; k < 3; ++k) {
        s += a[static_cast<std::size_t>(i * 3 + k)] * b[static_cast<std::size_t>(k * 3 + j)];
      }
      r[static_cast<std::size_t>(i * 3 + j)] = s;
    }
  }
  return r;
}

bool invert(const Matrix3 &m, Matrix3 &out) {
  const double a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
  const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  if (std::fabs(det) < 1e-12) {
    return false;
  }
  out = {{(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det, (f * g - d * i) / det,
          (a * i - c * g) / det, (c * d - a * f) / det, (d * h - e * g) / det, (b * g - a * h) / det,
          (a * e - b * d) / det}};
  return true;
}

IccResult parse_icc(const std::uint8_t *data, std::size_t size, ColorProfile &out, std::string &reason) {
  if (!data || size < kHeaderSize + 4 || load_be32(data + 36) != sig("acsp")) {
    reason = "not an ICC profile";
    return IccResult::Malformed;
  }
  const std::uint32_t declared = load_be32(data);
  if (declared > size || declared < kHeaderSize + 4) {
    reason = "ICC profile is truncated";
    return IccResult::Malformed;
  }
  size = declared;
  const std::uint32_t count = load_be32(data + kHeaderSize);
  if (count > kMaxTags || kHeaderSize + 4 + std::size_t{count} * 12 > size) {
    reason = "ICC tag table is truncated";
    return IccResult::Malformed;
  }
  Tags tags;
  for (std::uint32_t i = 0; i < count; ++i) {
    const std::uint8_t *e = data + kHeaderSize + 4 + i * 12;
    const std::uint32_t off = load_be32(e + 4);
    const std::uint32_t len = load_be32(e + 8);
    if (std::size_t{off} + len > size) {
      reason = "ICC tag points outside the profile";
      return IccResult::Malformed;
    }
    tags[load_be32(e)] = {data + off, len};
  }
  const std::uint32_t space = load_be32(data + 16);
  const std::uint32_t pcs = load_be32(data + 20);
  if (space != sig("RGB ")) {
    reason = space == sig("GRAY")   ? "grayscale profiles are not supported"
             : space == sig("CMYK") ? "CMYK profiles are not supported"
                                    : "only RGB profiles are supported";
    return IccResult::Unsupported;
  }
  if (pcs != sig("XYZ ")) {
    reason = "only matrix/TRC profiles with an XYZ connection space are supported";
    return IccResult::Unsupported;
  }
  const std::uint32_t colorants[3] = {sig("rXYZ"), sig("gXYZ"), sig("bXYZ")};
  const std::uint32_t curves[3] = {sig("rTRC"), sig("gTRC"), sig("bTRC")};
  std::array<std::array<double, 3>, 3> xyz{};
  for (int c = 0; c < 3; ++c) {
    auto t = tags.find(colorants[c]);
    auto k = tags.find(curves[c]);
    if (t == tags.end() || k == tags.end()) {
      reason = "lookup-table profiles without matrix/TRC tags are not supported";
      return IccResult::Unsupported;
    }
    if (!read_xyz(t->second, xyz[static_cast<std::size_t>(c)]) ||
        !read_curve(k->second, out.trc[static_cast<std::size_t>(c)])) {
      reason = "unreadable colorant or tone curve tag";
      return IccResult::Malformed;
    }
  }
  out.to_pcs = column_matrix(xyz[0], xyz[1], xyz[2]);
  Matrix3 inverse{};
  if (!invert(out.to_pcs, inverse) ||
      !std::all_of(inverse.begin(), inverse.end(), [](double v) { return std::isfinite(v); })) {
    reason = "colorants are degenerate";
    return IccResult::Malformed;
  }
  for (const ToneCurve &c : out.trc) {
    if (!well_behaved(c)) {
      reason = "tone curves that are not finite and increasing are not supported";
      return IccResult::Unsupported;
    }
  }
  auto d = tags.find(sig("desc"));
  out.name = d == tags.end() ? std::string() : read_text(d->second);
  if (out.name.empty()) {
    out.name = "Untitled RGB profile";
  }
  out.icc.assign(data, data + size);
  out.hash = to_hex(sha256(data, size));
  return IccResult::Ok;
}

ProfilePtr profile_from_icc(const std::uint8_t *data, std::size_t size, std::string &reason) {
  auto p = std::make_shared<ColorProfile>();
  if (parse_icc(data, size, *p, reason) != IccResult::Ok) {
    return nullptr;
  }
  return p;
}

std::vector<std::uint8_t> write_icc(const ProfileSpec &spec) {
  const auto r = xyz_of(spec.red);
  const auto g = xyz_of(spec.green);
  const auto b = xyz_of(spec.blue);
  const auto w = xyz_of(spec.white);
  const Matrix3 prim = column_matrix(r, g, b);
  Matrix3 inv{};
  invert(prim, inv);
  const auto s = apply_matrix(inv, w);
  const Matrix3 rgb_to_xyz{{prim[0] * s[0], prim[1] * s[1], prim[2] * s[2], prim[3] * s[0], prim[4] * s[1],
                            prim[5] * s[2], prim[6] * s[0], prim[7] * s[1], prim[8] * s[2]}};
  const Matrix3 chad = bradford(w, kD50);
  const Matrix3 pcs = multiply(chad, rgb_to_xyz);
  std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> tags = {
      {sig("desc"), mluc(spec.name)},
      {sig("cprt"), mluc("No copyright, use freely")},
      {sig("wtpt"), xyz_tag(kD50)},
      {sig("chad"), sf32_tag(chad)},
      {sig("rXYZ"), xyz_tag({{pcs[0], pcs[3], pcs[6]}})},
      {sig("gXYZ"), xyz_tag({{pcs[1], pcs[4], pcs[7]}})},
      {sig("bXYZ"), xyz_tag({{pcs[2], pcs[5], pcs[8]}})},
      {sig("rTRC"), curve_tag(spec.curve)},
  };
  const std::size_t table = kHeaderSize + 4 + (tags.size() + 2) * 12;
  std::vector<std::uint8_t> body_bytes;
  Writer body(body_bytes);
  std::vector<std::array<std::uint32_t, 3>> entries;
  for (const auto &[tag, bytes] : tags) {
    entries.push_back(
        {tag, static_cast<std::uint32_t>(table + body_bytes.size()), static_cast<std::uint32_t>(bytes.size())});
    body.bytes(bytes.data(), bytes.size());
    pad4(body);
  }
  const auto trc = entries.back();
  entries.push_back({sig("gTRC"), trc[1], trc[2]});
  entries.push_back({sig("bTRC"), trc[1], trc[2]});
  std::vector<std::uint8_t> profile(kHeaderSize, 0);
  Writer out(profile);
  store_be32(profile.data() + 8, 0x04300000);
  store_be32(profile.data() + 12, sig("mntr"));
  store_be32(profile.data() + 16, sig("RGB "));
  store_be32(profile.data() + 20, sig("XYZ "));
  const std::uint16_t date[6] = {2026, 11, 23, 0, 0, 0};
  for (int i = 0; i < 6; ++i) {
    store_be16(profile.data() + 24 + i * 2, date[i]);
  }
  store_be32(profile.data() + 36, sig("acsp"));
  for (int i = 0; i < 3; ++i) {
    store_be32(profile.data() + 68 + i * 4, static_cast<std::uint32_t>(to_s15(kD50[static_cast<std::size_t>(i)])));
  }
  store_be32(profile.data() + 80, sig("dpme"));
  out.u32(static_cast<std::uint32_t>(entries.size()));
  for (const auto &e : entries) {
    out.u32(e[0]);
    out.u32(e[1]);
    out.u32(e[2]);
  }
  out.bytes(body_bytes.data(), body_bytes.size());
  store_be32(profile.data(), static_cast<std::uint32_t>(profile.size()));
  return profile;
}

const std::vector<std::string> &builtin_profile_keys() {
  static const std::vector<std::string> keys = [] {
    std::vector<std::string> k;
    for (const Builtin &b : builtins()) {
      k.emplace_back(b.key);
    }
    return k;
  }();
  return keys;
}

ProfilePtr builtin_profile(const std::string &key) {
  static const std::map<std::string, ProfilePtr> cache = [] {
    std::map<std::string, ProfilePtr> m;
    for (const Builtin &b : builtins()) {
      const std::vector<std::uint8_t> icc = write_icc(b.spec);
      std::string reason;
      m[b.key] = profile_from_icc(icc.data(), icc.size(), reason);
    }
    return m;
  }();
  auto it = cache.find(key);
  return it == cache.end() ? nullptr : it->second;
}

const ProfilePtr &srgb_profile() {
  static const ProfilePtr p = builtin_profile("srgb");
  return p;
}

bool same_color(const ColorProfile &a, const ColorProfile &b) {
  if (!a.hash.empty() && a.hash == b.hash) {
    return true;
  }
  for (std::size_t i = 0; i < 9; ++i) {
    if (std::fabs(a.to_pcs[i] - b.to_pcs[i]) > 2e-4) {
      return false;
    }
  }
  for (std::size_t c = 0; c < 3; ++c) {
    if (!a.trc[c].same_as(b.trc[c], 5e-4)) {
      return false;
    }
  }
  return true;
}

bool exact_color(const ColorProfile &a, const ColorProfile &b) {
  if (!a.hash.empty() && a.hash == b.hash) {
    return true;
  }
  if (a.to_pcs != b.to_pcs) {
    return false;
  }
  for (std::size_t c = 0; c < 3; ++c) {
    const ToneCurve &x = a.trc[c];
    const ToneCurve &y = b.trc[c];
    if (x.kind != y.kind || x.function != y.function || x.params != y.params || x.table != y.table) {
      return false;
    }
  }
  return true;
}

bool is_srgb(const ColorProfile *profile) { return !profile || same_color(*profile, *srgb_profile()); }

bool is_exact_srgb(const ColorProfile *profile) { return !profile || exact_color(*profile, *srgb_profile()); }

ColorTransform::ColorTransform(const ColorProfile &src, const ColorProfile &dst, ColorMatch match) {
  identity_ = match == ColorMatch::Exact ? exact_color(src, dst) : same_color(src, dst);
  Matrix3 inv{};
  invert(dst.to_pcs, inv);
  matrix_ = multiply(inv, src.to_pcs);
  for (std::size_t c = 0; c < 3; ++c) {
    for (int v = 0; v < 256; ++v) {
      in_[c][static_cast<std::size_t>(v)] = static_cast<float>(src.trc[c].linear(v / 255.0));
    }
    for (int k = 0; k < 255; ++k) {
      thresholds_[c][static_cast<std::size_t>(k)] = static_cast<float>(dst.trc[c].linear((k + 0.5) / 255.0));
    }
  }
}

std::uint8_t ColorTransform::encode(int channel, double linear) const {
  if (!(linear == linear)) {
    return 0;
  }
  const auto &t = thresholds_[static_cast<std::size_t>(channel)];
  const float v = static_cast<float>(linear);
  return static_cast<std::uint8_t>(std::upper_bound(t.begin(), t.end(), v) - t.begin());
}

std::array<std::uint8_t, 3> ColorTransform::apply(std::uint8_t r, std::uint8_t g, std::uint8_t b) const {
  if (identity_) {
    return {{r, g, b}};
  }
  const double lr = in_[0][r];
  const double lg = in_[1][g];
  const double lb = in_[2][b];
  const Matrix3 &m = matrix_;
  return {{encode(0, m[0] * lr + m[1] * lg + m[2] * lb), encode(1, m[3] * lr + m[4] * lg + m[5] * lb),
           encode(2, m[6] * lr + m[7] * lg + m[8] * lb)}};
}

void ColorTransform::apply_rgba(std::uint8_t *rgba, std::size_t pixels) const {
  if (identity_) {
    return;
  }
  for (std::size_t i = 0; i < pixels; ++i) {
    std::uint8_t *p = rgba + i * 4;
    if (p[3] == 0) {
      continue;
    }
    const auto o = apply(p[0], p[1], p[2]);
    p[0] = o[0];
    p[1] = o[1];
    p[2] = o[2];
  }
}

namespace {

bool same_curve(const ToneCurve &a, const ToneCurve &b) {
  return a.kind == b.kind && a.function == b.function && a.params == b.params && a.table == b.table;
}

bool smooth(double exact, double interpolated) {
  return std::fabs(exact - interpolated) <= 1e-7 * std::fabs(exact) + 1e-13;
}

inline std::uint16_t encode16(const double *thresholds, double v) {
  std::size_t lo = 0;
  for (std::size_t step = 32768; step > 0; step >>= 1) {
    lo += thresholds[lo + step - 1] <= v ? step : 0;
  }
  return static_cast<std::uint16_t>(lo);
}

double inverse_linear(const ToneCurve &curve, double linear) {
  double lo = 0.0;
  double hi = 1.0;
  for (int i = 0; i < 48; ++i) {
    const double mid = (lo + hi) / 2;
    (curve.linear(mid) < linear ? lo : hi) = mid;
  }
  return (lo + hi) / 2;
}

}

ColorTransform16::ColorTransform16(const ColorProfile &src, const ColorProfile &dst) {
  identity_ = exact_color(src, dst);
  if (identity_) {
    return;
  }
  Matrix3 inv{};
  invert(dst.to_pcs, inv);
  const Matrix3 m = multiply(inv, src.to_pcs);
  for (std::size_t i = 0; i < 9; ++i) {
    matrix_[i] = m[i];
  }
  auto find = [](std::vector<Curve16> &list, const ToneCurve &curve) -> std::uint8_t {
    for (std::size_t i = 0; i < list.size(); ++i) {
      if (same_curve(list[i].curve, curve)) {
        return static_cast<std::uint8_t>(i);
      }
    }
    list.push_back(Curve16{{}, {}, curve});
    return static_cast<std::uint8_t>(list.size() - 1);
  };
  for (std::size_t c = 0; c < 3; ++c) {
    in_[c] = find(in_tables_, src.trc[c]);
    out_[c] = find(out_tables_, dst.trc[c]);
    out_low_[c] = dst.trc[c].linear(0.0);
    out_high_[c] = dst.trc[c].linear(1.0);
  }
  for (Curve16 &t : in_tables_) {
    t.values.resize(65536);
    for (std::size_t k = 0; k < t.values.size(); ++k) {
      t.values[k] = t.curve.linear(static_cast<double>(k) / 65535.0);
    }
    t.exact.resize(65535);
    for (std::size_t i = 0; i < t.exact.size(); ++i) {
      const double mid = t.curve.linear((static_cast<double>(i) + 0.5) / 65535.0);
      t.exact[i] = smooth(mid, (t.values[i] + t.values[i + 1]) / 2) ? 0 : 1;
    }
  }
  for (Curve16 &t : out_tables_) {
    t.values.resize(65535);
    for (std::size_t k = 0; k < t.values.size(); ++k) {
      t.values[k] = t.curve.linear((static_cast<double>(k) + 0.5) / 65535.0);
    }
    t.exact.resize(65536);
    const double low = t.curve.linear(0.0);
    const double high = t.curve.linear(1.0);
    for (std::size_t lo = 0; lo < t.exact.size(); ++lo) {
      const double a = lo == 0 ? 0.0 : static_cast<double>(lo) - 0.5;
      const double b = lo == 65535 ? 65535.0 : static_cast<double>(lo) + 0.5;
      const double la = lo == 0 ? low : t.values[lo - 1];
      const double lb = lo == 65535 ? high : t.values[lo];
      t.exact[lo] = smooth(t.curve.linear((a + b) / 2 / 65535.0), (la + lb) / 2) ? 0 : 1;
    }
  }
}

std::size_t ColorTransform16::table_bytes() const {
  std::size_t bytes = 0;
  for (const std::vector<Curve16> *list : {&in_tables_, &out_tables_}) {
    for (const Curve16 &t : *list) {
      bytes += t.values.size() * sizeof(double) + t.exact.size();
    }
  }
  return bytes;
}

void ColorTransform16::apply_rgba(std::uint16_t *rgba, std::size_t pixels) const {
  if (identity_) {
    return;
  }
  const double *ir = in_tables_[in_[0]].values.data();
  const double *ig = in_tables_[in_[1]].values.data();
  const double *ib = in_tables_[in_[2]].values.data();
  const double *orr = out_tables_[out_[0]].values.data();
  const double *og = out_tables_[out_[1]].values.data();
  const double *ob = out_tables_[out_[2]].values.data();
  const std::array<double, 9> &m = matrix_;
  for (std::size_t i = 0; i < pixels; ++i) {
    std::uint16_t *p = rgba + i * 4;
    if (p[3] == 0) {
      continue;
    }
    const double r = ir[p[0]];
    const double g = ig[p[1]];
    const double b = ib[p[2]];
    p[0] = encode16(orr, m[0] * r + m[1] * g + m[2] * b);
    p[1] = encode16(og, m[3] * r + m[4] * g + m[5] * b);
    p[2] = encode16(ob, m[6] * r + m[7] * g + m[8] * b);
  }
}

double ColorTransform16::linear_in(std::size_t c, float v) const {
  const Curve16 &t = in_tables_[in_[c]];
  const double u = v < 0.0f ? 0.0 : (v > 1.0f ? 1.0 : static_cast<double>(v));
  const double x = u * 65535.0;
  const std::size_t i = std::min(static_cast<std::size_t>(x), std::size_t{65534});
  const double f = x - static_cast<double>(i);
  if (f == 0.0) {
    return t.values[i];
  }
  if (t.exact[i]) {
    return t.curve.linear(u);
  }
  return t.values[i] + (t.values[i + 1] - t.values[i]) * f;
}

float ColorTransform16::encode_unit(std::size_t c, double v) const {
  const Curve16 &t = out_tables_[out_[c]];
  const std::size_t lo = encode16(t.values.data(), v);
  if (lo == 0 && v <= out_low_[c]) {
    return 0.0f;
  }
  if (lo == 65535 && v >= out_high_[c]) {
    return 1.0f;
  }
  if (t.exact[lo]) {
    return static_cast<float>(inverse_linear(t.curve, v));
  }
  const double a = lo == 0 ? 0.0 : static_cast<double>(lo) - 0.5;
  const double b = lo == 65535 ? 65535.0 : static_cast<double>(lo) + 0.5;
  const double la = lo == 0 ? out_low_[c] : t.values[lo - 1];
  const double lb = lo == 65535 ? out_high_[c] : t.values[lo];
  const double span = lb - la;
  const double x = span > 0.0 ? std::clamp(a + (v - la) / span * (b - a), a, b) : static_cast<double>(lo);
  return static_cast<float>(x / 65535.0);
}

float ColorTransform16::encode_code(std::size_t c, double v) const {
  return static_cast<float>(encode16(out_tables_[out_[c]].values.data(), v)) * (1.0f / 65535.0f);
}

void ColorTransform16::apply_unit(float *rgba, std::size_t pixels, bool fractional) const {
  if (identity_) {
    return;
  }
  const std::array<double, 9> &m = matrix_;
  for (std::size_t i = 0; i < pixels; ++i) {
    float *p = rgba + i * 4;
    if (!(p[3] * 65535.0f >= 0.5f)) {
      continue;
    }
    const double r = linear_in(0, p[0]);
    const double g = linear_in(1, p[1]);
    const double b = linear_in(2, p[2]);
    const double lr = m[0] * r + m[1] * g + m[2] * b;
    const double lg = m[3] * r + m[4] * g + m[5] * b;
    const double lb = m[6] * r + m[7] * g + m[8] * b;
    if (fractional) {
      p[0] = encode_unit(0, lr);
      p[1] = encode_unit(1, lg);
      p[2] = encode_unit(2, lb);
    } else {
      p[0] = encode_code(0, lr);
      p[1] = encode_code(1, lg);
      p[2] = encode_code(2, lb);
    }
  }
}

void transform_rgba(const ColorTransform &t, std::uint8_t *rgba, std::size_t pixels, ThreadPool *pool) {
  if (t.identity()) {
    return;
  }
  constexpr std::size_t kChunk = std::size_t{1} << 16;
  const std::size_t chunks = (pixels + kChunk - 1) / kChunk;
  auto run = [&](std::size_t k) {
    const std::size_t from = k * kChunk;
    t.apply_rgba(rgba + from * 4, std::min(kChunk, pixels - from));
  };
  if (pool && chunks > 1) {
    pool->parallel_for(chunks, run);
  } else {
    for (std::size_t k = 0; k < chunks; ++k) {
      run(k);
    }
  }
}

std::vector<float> linear_table(const ToneCurve &curve, int size) {
  std::vector<float> out(static_cast<std::size_t>(size));
  for (int i = 0; i < size; ++i) {
    out[static_cast<std::size_t>(i)] = static_cast<float>(curve.linear(i / static_cast<double>(size - 1)));
  }
  return out;
}

}
