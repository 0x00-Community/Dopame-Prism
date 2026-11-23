#include "editor/psd_layers.hpp"

#include "editor/endian.hpp"
#include "editor/psd_descriptor.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace editor {

namespace {

class Bytes {
public:
  explicit Bytes(const std::vector<std::uint8_t> &data) : data_(data) {}
  std::size_t left() const { return data_.size() - pos_; }
  void need(std::size_t n) const {
    if (n > left()) {
      throw std::runtime_error("block is truncated");
    }
  }
  std::uint8_t u8() {
    need(1);
    return data_[pos_++];
  }
  std::uint16_t u16() {
    need(2);
    const std::uint16_t v = load_be16(data_.data() + pos_);
    pos_ += 2;
    return v;
  }
  int i16() { return static_cast<std::int16_t>(u16()); }
  std::uint32_t u32() {
    need(4);
    const std::uint32_t v = load_be32(data_.data() + pos_);
    pos_ += 4;
    return v;
  }
  float f32() {
    const std::uint32_t bits = u32();
    float v = 0;
    std::memcpy(&v, &bits, 4);
    return v;
  }
  void skip(std::size_t n) {
    need(n);
    pos_ += n;
  }

private:
  const std::vector<std::uint8_t> &data_;
  std::size_t pos_ = 0;
};

class Out {
public:
  void u8(std::uint8_t v) { bytes.push_back(v); }
  void u16(int v) {
    bytes.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>(v & 0xFF));
  }
  void u32(std::uint32_t v) {
    const std::size_t at = bytes.size();
    bytes.resize(at + 4);
    store_be32(bytes.data() + at, v);
  }
  void f32(float v) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    u32(bits);
  }
  void unicode(const std::string &s) {
    u32(static_cast<std::uint32_t>(s.size() + 1));
    for (unsigned char c : s) {
      u16(c);
    }
    u16(0);
  }
  std::vector<std::uint8_t> bytes;
};

const PsdBlock *find(const std::vector<PsdBlock> &blocks, const char *key) {
  for (const PsdBlock &b : blocks) {
    if (b.key == key) {
      return &b;
    }
  }
  return nullptr;
}

int clampi(double v, int lo, int hi) { return static_cast<int>(std::clamp<double>(std::lround(v), lo, hi)); }

constexpr int kHueRanges[6][4] = {{315, 345, 15, 45},   {15, 45, 75, 105},    {75, 105, 135, 165},
                                  {135, 165, 195, 225}, {195, 225, 255, 285}, {255, 285, 315, 345}};

Descriptor rgb_object(const std::array<std::uint8_t, 3> &c) {
  Descriptor o = desc_object("RGBC");
  o["Rd  "] = static_cast<double>(c[0]);
  o["Grn "] = static_cast<double>(c[1]);
  o["Bl  "] = static_cast<double>(c[2]);
  return o;
}

std::array<std::uint8_t, 3> rgb_from(const Descriptor &o) {
  return {static_cast<std::uint8_t>(clampi(desc_number(o, "Rd  ", 0), 0, 255)),
          static_cast<std::uint8_t>(clampi(desc_number(o, "Grn ", 0), 0, 255)),
          static_cast<std::uint8_t>(clampi(desc_number(o, "Bl  ", 0), 0, 255))};
}

void read_levels(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  if (in.u16() != 2) {
    throw std::runtime_error("Levels version is not 2");
  }
  int rec[4][5];
  for (auto &row : rec) {
    for (int &v : row) {
      v = in.u16();
    }
  }
  AdjustParams &p = r.params;
  p.kind = AdjustKind::Levels;
  p.in_black = std::clamp(rec[0][0], 0, 253);
  p.in_white = std::clamp(rec[0][1], p.in_black + 2, 255);
  p.out_black = std::clamp(rec[0][2], 0, 255);
  p.out_white = std::clamp(rec[0][3], 0, 255);
  p.gamma = static_cast<float>(std::clamp(rec[0][4] / 100.0, 0.1, 9.99));
  for (int c = 1; c < 4; ++c) {
    if (rec[c][0] != 0 || rec[c][1] != 255 || rec[c][2] != 0 || rec[c][3] != 255 || rec[c][4] != 100) {
      r.notes.push_back("per-channel Levels ignored (only the RGB channel is kept)");
      break;
    }
  }
}

void read_curves(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  const bool is_map = in.u8() != 0;
  const int version = in.u16();
  const std::uint32_t map = in.u32();
  if (version != 1 && version != 4) {
    throw std::runtime_error("Curves version is not 1 or 4");
  }
  const int count = version == 1 ? __builtin_popcount(map) : static_cast<int>(map);
  if (count < 1 || (version == 1 && (map & 1u) == 0)) {
    r.notes.push_back("Curves has no RGB curve; kept as the identity");
  }
  AdjustParams &p = r.params;
  p.kind = AdjustKind::Curves;
  for (int i = 0; i < 256; ++i) {
    p.lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  }
  if (count < 1 || (version == 1 && (map & 1u) == 0)) {
    p.points = {{0, 0}, {255, 255}};
    return;
  }
  if (is_map) {
    for (int i = 0; i < 256; ++i) {
      p.lut[static_cast<std::size_t>(i)] = in.u8();
    }
  } else {
    const int n = in.u16();
    if (n < 2 || n > 19) {
      throw std::runtime_error("Curves point count is not 2..19");
    }
    std::vector<std::array<int, 2>> points;
    for (int i = 0; i < n; ++i) {
      const int y = in.u16();
      const int x = in.u16();
      points.push_back({std::clamp(x, 0, 255), std::clamp(y, 0, 255)});
    }
    p.lut = curve_lut(points);
    if (points.size() <= 16) {
      p.points = points;
    } else {
      r.notes.push_back("Curves with more than 16 points kept as a table");
    }
  }
  if (count > 1) {
    r.notes.push_back("per-channel Curves ignored (only the RGB curve is kept)");
  }
}

void read_brightness(const std::vector<PsdBlock> &blocks, PsdAdjustImport &r) {
  AdjustParams &p = r.params;
  p.kind = AdjustKind::BrightnessContrast;
  if (const PsdBlock *cg = find(blocks, "CgEd")) {
    Descriptor d;
    std::string error;
    if (read_versioned_descriptor(cg->data, 0, d, error)) {
      p.brightness = clampi(desc_number(d, "Brgh", 0), -150, 150);
      p.contrast = clampi(desc_number(d, "Cntr", 0), -50, 100);
      if (desc_bool(d, "useLegacy", false)) {
        r.notes.push_back("legacy Brightness/Contrast applied with the current formula");
      }
      return;
    }
  }
  const PsdBlock *b = find(blocks, "brit");
  Bytes in(b->data);
  p.brightness = std::clamp(in.i16(), -150, 150);
  p.contrast = std::clamp(in.i16(), -50, 100);
  r.notes.push_back("legacy Brightness/Contrast applied with the current formula");
}

void read_hue(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  if (in.u16() != 2) {
    throw std::runtime_error("Hue/Saturation version is not 2");
  }
  const bool colorize = in.u8() != 0;
  in.skip(1);
  in.skip(6);
  AdjustParams &p = r.params;
  p.kind = AdjustKind::HueSaturation;
  p.hue = std::clamp(in.i16(), -180, 180);
  p.saturation = std::clamp(in.i16(), -100, 100);
  p.lightness = std::clamp(in.i16(), -100, 100);
  bool ranges = false;
  for (int i = 0; i < 6 && in.left() >= 14; ++i) {
    in.skip(8);
    for (int k = 0; k < 3; ++k) {
      ranges = ranges || in.i16() != 0;
    }
  }
  if (colorize) {
    r.notes.push_back("Hue/Saturation Colorize ignored");
  }
  if (ranges) {
    r.notes.push_back("Hue/Saturation colour-range edits ignored (only Master is kept)");
  }
}

void read_balance(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  AdjustParams &p = r.params;
  p.kind = AdjustKind::ColorBalance;
  for (int &v : p.balance) {
    v = std::clamp(in.i16(), -100, 100);
  }
  p.preserve_luminosity = in.left() >= 1 ? in.u8() != 0 : true;
}

void read_exposure(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  in.u16();
  AdjustParams &p = r.params;
  p.kind = AdjustKind::Exposure;
  p.exposure = std::clamp(in.f32(), -20.0f, 20.0f);
  p.offset = std::clamp(in.f32(), -0.5f, 0.5f);
  p.exposure_gamma = std::clamp(in.f32(), 0.01f, 9.99f);
}

void read_vibrance(const PsdBlock &b, PsdAdjustImport &r) {
  Descriptor d;
  std::string error;
  if (!read_versioned_descriptor(b.data, 0, d, error)) {
    throw std::runtime_error(error);
  }
  AdjustParams &p = r.params;
  p.kind = AdjustKind::Vibrance;
  p.vibrance = clampi(desc_number(d, "vibrance", 0), -100, 100);
  p.saturation = clampi(desc_number(d, "Strt", 0), -100, 100);
}

void read_mixer(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  in.u16();
  AdjustParams &p = r.params;
  p.kind = AdjustKind::ChannelMixer;
  p.monochrome = in.u16() != 0;
  for (int c = 0; c < 3; ++c) {
    if (in.left() < 10) {
      break;
    }
    const int rr = in.i16();
    const int gg = in.i16();
    const int bb = in.i16();
    in.i16();
    const int k = in.i16();
    p.mixer[static_cast<std::size_t>(c * 4)] = std::clamp(rr, -200, 200);
    p.mixer[static_cast<std::size_t>(c * 4 + 1)] = std::clamp(gg, -200, 200);
    p.mixer[static_cast<std::size_t>(c * 4 + 2)] = std::clamp(bb, -200, 200);
    p.mixer[static_cast<std::size_t>(c * 4 + 3)] = std::clamp(k, -200, 200);
  }
}

void read_selective(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  in.u16();
  AdjustParams &p = r.params;
  p.kind = AdjustKind::SelectiveColor;
  p.relative = in.u16() == 0;
  in.skip(8);
  for (int &v : p.selective) {
    v = std::clamp(in.i16(), -100, 100);
  }
}

void read_level(const PsdBlock &b, AdjustKind kind, PsdAdjustImport &r) {
  Bytes in(b.data);
  const int v = in.u16();
  r.params.kind = kind;
  if (kind == AdjustKind::Posterize) {
    r.params.posterize = std::clamp(v, 2, 255);
  } else {
    r.params.level = std::clamp(v, 1, 255);
  }
}

void read_photo(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  const int version = in.u16();
  AdjustParams &p = r.params;
  p.kind = AdjustKind::PhotoFilter;
  if (version == 2) {
    const int space = in.u16();
    const int c0 = in.u16();
    const int c1 = in.u16();
    const int c2 = in.u16();
    in.u16();
    if (space == 0) {
      p.photo = {(c0 + 128) / 257, (c1 + 128) / 257, (c2 + 128) / 257};
    } else {
      r.notes.push_back("Photo Filter colour not in RGB; default colour used");
    }
  } else {
    in.skip(12);
    r.notes.push_back("Photo Filter XYZ colour; default colour used");
  }
  p.density = std::clamp(static_cast<int>(in.u32()), 1, 100);
  p.preserve_luminosity = in.left() >= 1 ? in.u8() != 0 : true;
}

void read_black_white(const PsdBlock &b, PsdAdjustImport &r) {
  Descriptor d;
  std::string error;
  if (!read_versioned_descriptor(b.data, 0, d, error)) {
    throw std::runtime_error(error);
  }
  AdjustParams &p = r.params;
  p.kind = AdjustKind::BlackWhite;
  const char *keys[6] = {"Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt"};
  for (std::size_t i = 0; i < 6; ++i) {
    p.bw[i] = clampi(desc_number(d, keys[i], p.bw[i]), -200, 300);
  }
  if (desc_bool(d, "useTint", false)) {
    r.notes.push_back("Black & White tint ignored");
  }
}

std::string read_unicode(Bytes &in) {
  const std::uint32_t n = in.u32();
  std::string s;
  for (std::uint32_t i = 0; i < n; ++i) {
    const int c = in.u16();
    if (c > 0 && c < 0x80) {
      s.push_back(static_cast<char>(c));
    }
  }
  return s;
}

void read_gradient_map(const PsdBlock &b, PsdAdjustImport &r) {
  Bytes in(b.data);
  const int version = in.u16();
  const bool reversed = in.u8() != 0;
  in.u8();
  if (version == 3) {
    in.skip(4);
  }
  read_unicode(in);
  const int stops = in.u16();
  std::vector<std::array<int, 4>> colors;
  for (int i = 0; i < stops; ++i) {
    const int location = static_cast<int>(in.u32());
    in.u32();
    in.u16();
    const int cr = in.u16();
    const int cg = in.u16();
    const int cb = in.u16();
    in.u16();
    in.skip(2);
    colors.push_back({location, (cr + 128) / 257, (cg + 128) / 257, (cb + 128) / 257});
  }
  if (colors.size() < 2) {
    throw std::runtime_error("Gradient Map has fewer than 2 colour stops");
  }
  std::sort(colors.begin(), colors.end(), [](const auto &a, const auto &c) { return a[0] < c[0]; });
  AdjustParams &p = r.params;
  p.kind = AdjustKind::GradientMap;
  const auto &first = reversed ? colors.back() : colors.front();
  const auto &last = reversed ? colors.front() : colors.back();
  p.gradient_from = {first[1], first[2], first[3]};
  p.gradient_to = {last[1], last[2], last[3]};
  if (colors.size() > 2) {
    r.notes.push_back("Gradient Map with " + std::to_string(colors.size()) +
                      " colour stops kept as its two end colours");
  }
}

struct KindKey {
  const char *key;
  const char *name;
};

constexpr KindKey kKeys[] = {{"levl", "Levels"},
                             {"curv", "Curves"},
                             {"brit", "Brightness/Contrast"},
                             {"CgEd", "Brightness/Contrast"},
                             {"hue2", "Hue/Saturation"},
                             {"blnc", "Color Balance"},
                             {"vibA", "Vibrance"},
                             {"expA", "Exposure"},
                             {"mixr", "Channel Mixer"},
                             {"selc", "Selective Color"},
                             {"thrs", "Threshold"},
                             {"post", "Posterize"},
                             {"nvrt", "Invert"},
                             {"phfl", "Photo Filter"},
                             {"grdm", "Gradient Map"},
                             {"blwh", "Black & White"}};

void put_points(Out &o, const std::vector<std::array<int, 2>> &points) {
  o.u16(static_cast<int>(points.size()));
  for (const auto &pt : points) {
    o.u16(pt[1]);
    o.u16(pt[0]);
  }
}

std::vector<std::array<int, 2>> points_for_lut(const AdjustParams &p) {
  if (!p.points.empty()) {
    return p.points;
  }
  std::vector<std::array<int, 2>> out;
  for (int x = 0; x <= 255; x += 17) {
    out.push_back({x, p.lut[static_cast<std::size_t>(x)]});
  }
  return out;
}

Descriptor gradient_descriptor(const std::array<std::uint8_t, 3> &from, const std::array<std::uint8_t, 3> &to) {
  Descriptor grad = desc_object("Grdn");
  grad["Nm  "] = "Custom";
  grad["GrdF"] = desc_enum("GrdF", "CstS");
  grad["Intr"] = 4096.0;
  Descriptor colors = Descriptor::array();
  Descriptor trans = Descriptor::array();
  const std::array<std::uint8_t, 3> ends[2] = {from, to};
  for (int i = 0; i < 2; ++i) {
    Descriptor stop = desc_object("Clrt");
    stop["Clr "] = rgb_object(ends[i]);
    stop["Type"] = desc_enum("Clry", "UsrS");
    stop["Lctn"] = i * 4096;
    stop["Mdpn"] = 50;
    colors.push_back(stop);
    Descriptor t = desc_object("TrnS");
    t["Opct"] = desc_unit("#Prc", 100.0);
    t["Lctn"] = i * 4096;
    t["Mdpn"] = 50;
    trans.push_back(t);
  }
  grad["Clrs"] = colors;
  grad["Trns"] = trans;
  return grad;
}

}

std::array<std::uint8_t, 256> curve_lut(const std::vector<std::array<int, 2>> &input) {
  std::vector<std::array<int, 2>> pts = input;
  std::sort(pts.begin(), pts.end(), [](const auto &a, const auto &b) { return a[0] < b[0]; });
  const std::size_t n = pts.size();
  std::vector<double> xs(n), ys(n), m(n, 0.0);
  for (std::size_t i = 0; i < n; ++i) {
    xs[i] = pts[i][0];
    ys[i] = pts[i][1];
  }
  if (n > 2) {
    std::vector<double> a(n, 0.0), b(n, 1.0), c(n, 0.0), d(n, 0.0);
    for (std::size_t i = 1; i + 1 < n; ++i) {
      const double h0 = xs[i] - xs[i - 1];
      const double h1 = xs[i + 1] - xs[i];
      a[i] = h0;
      b[i] = 2 * (h0 + h1);
      c[i] = h1;
      d[i] = 6 * ((ys[i + 1] - ys[i]) / h1 - (ys[i] - ys[i - 1]) / h0);
    }
    for (std::size_t i = 1; i < n; ++i) {
      const double w = a[i] / b[i - 1];
      b[i] -= w * c[i - 1];
      d[i] -= w * d[i - 1];
    }
    m[n - 1] = d[n - 1] / b[n - 1];
    for (std::size_t k = n - 1; k-- > 0;) {
      m[k] = (d[k] - c[k] * m[k + 1]) / b[k];
    }
  }
  std::array<std::uint8_t, 256> lut{};
  for (int x = 0; x < 256; ++x) {
    double y = 0;
    if (n == 0) {
      y = x;
    } else if (x <= xs[0]) {
      y = ys[0];
    } else if (x >= xs[n - 1]) {
      y = ys[n - 1];
    } else {
      std::size_t i = 0;
      while (x > xs[i + 1]) {
        ++i;
      }
      const double h = xs[i + 1] - xs[i];
      const double t0 = xs[i + 1] - x;
      const double t1 = x - xs[i];
      y = (m[i] * t0 * t0 * t0 + m[i + 1] * t1 * t1 * t1) / (6 * h) + (ys[i] / h - m[i] * h / 6) * t0 +
          (ys[i + 1] / h - m[i + 1] * h / 6) * t1;
    }
    lut[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(std::clamp(std::floor(y + 0.5), 0.0, 255.0));
  }
  return lut;
}

PsdAdjustImport adjust_from_psd(const std::vector<PsdBlock> &blocks) {
  PsdAdjustImport r;
  const KindKey *kind = nullptr;
  for (const KindKey &k : kKeys) {
    if (find(blocks, k.key)) {
      kind = &k;
      break;
    }
  }
  if (!kind) {
    return r;
  }
  r.found = true;
  r.name = kind->name;
  const PsdBlock &b = *find(blocks, kind->key);
  const std::string key = kind->key;
  try {
    if (key == "levl") {
      read_levels(b, r);
    } else if (key == "curv") {
      read_curves(b, r);
    } else if (key == "brit" || key == "CgEd") {
      read_brightness(blocks, r);
    } else if (key == "hue2") {
      read_hue(b, r);
    } else if (key == "blnc") {
      read_balance(b, r);
    } else if (key == "vibA") {
      read_vibrance(b, r);
    } else if (key == "expA") {
      read_exposure(b, r);
    } else if (key == "mixr") {
      read_mixer(b, r);
    } else if (key == "selc") {
      read_selective(b, r);
    } else if (key == "thrs") {
      read_level(b, AdjustKind::Threshold, r);
    } else if (key == "post") {
      read_level(b, AdjustKind::Posterize, r);
    } else if (key == "nvrt") {
      r.params.kind = AdjustKind::Invert;
    } else if (key == "phfl") {
      read_photo(b, r);
    } else if (key == "grdm") {
      read_gradient_map(b, r);
    } else if (key == "blwh") {
      read_black_white(b, r);
    }
    r.ok = true;
  } catch (const std::exception &e) {
    r.notes.push_back(std::string("unreadable: ") + e.what());
  }
  return r;
}

std::vector<PsdBlock> adjust_to_psd(const AdjustParams &p, std::vector<std::string> &notes) {
  Out o;
  switch (p.kind) {
  case AdjustKind::Levels:
    o.u16(2);
    o.u16(p.in_black);
    o.u16(p.in_white);
    o.u16(p.out_black);
    o.u16(p.out_white);
    o.u16(static_cast<int>(std::lround(p.gamma * 100.0f)));
    for (int i = 1; i < 29; ++i) {
      o.u16(0);
      o.u16(255);
      o.u16(0);
      o.u16(255);
      o.u16(100);
    }
    return {{"levl", o.bytes}};
  case AdjustKind::Curves: {
    const auto points = points_for_lut(p);
    if (p.points.empty()) {
      notes.push_back("Curves without control points saved as 16 sampled points");
    }
    o.u8(0);
    o.u16(1);
    o.u32(1);
    put_points(o, points);
    o.bytes.insert(o.bytes.end(), {'C', 'r', 'v', ' '});
    o.u16(4);
    o.u32(1);
    o.u16(0);
    put_points(o, points);
    return {{"curv", o.bytes}};
  }
  case AdjustKind::BrightnessContrast: {
    o.u16(p.brightness & 0xFFFF);
    o.u16(p.contrast & 0xFFFF);
    o.u16(127);
    o.u8(0);
    o.u8(0);
    Descriptor d = desc_object("null");
    d["Vrsn"] = 1;
    d["Brgh"] = p.brightness;
    d["Cntr"] = p.contrast;
    d["means"] = 127;
    d["Lab "] = false;
    d["useLegacy"] = false;
    d["Auto"] = false;
    return {{"brit", o.bytes}, {"CgEd", versioned_descriptor(d)}};
  }
  case AdjustKind::HueSaturation:
    o.u16(2);
    o.u8(0);
    o.u8(0);
    o.u16(0);
    o.u16(25);
    o.u16(0);
    o.u16(p.hue & 0xFFFF);
    o.u16(p.saturation & 0xFFFF);
    o.u16(p.lightness & 0xFFFF);
    for (const auto &range : kHueRanges) {
      for (int v : range) {
        o.u16(v);
      }
      o.u16(0);
      o.u16(0);
      o.u16(0);
    }
    return {{"hue2", o.bytes}};
  case AdjustKind::ColorBalance:
    for (int v : p.balance) {
      o.u16(v & 0xFFFF);
    }
    o.u8(p.preserve_luminosity ? 1 : 0);
    o.u8(0);
    return {{"blnc", o.bytes}};
  case AdjustKind::Vibrance: {
    Descriptor d = desc_object("null");
    d["vibrance"] = p.vibrance;
    d["Strt"] = p.saturation;
    return {{"vibA", versioned_descriptor(d)}};
  }
  case AdjustKind::Exposure:
    o.u16(1);
    o.f32(p.exposure);
    o.f32(p.offset);
    o.f32(p.exposure_gamma);
    return {{"expA", o.bytes}};
  case AdjustKind::ChannelMixer:
    o.u16(1);
    o.u16(p.monochrome ? 1 : 0);
    for (int c = 0; c < 4; ++c) {
      const int src = c < 3 ? c : 0;
      o.u16(p.mixer[static_cast<std::size_t>(src * 4)] & 0xFFFF);
      o.u16(p.mixer[static_cast<std::size_t>(src * 4 + 1)] & 0xFFFF);
      o.u16(p.mixer[static_cast<std::size_t>(src * 4 + 2)] & 0xFFFF);
      o.u16(0);
      o.u16(p.mixer[static_cast<std::size_t>(src * 4 + 3)] & 0xFFFF);
    }
    return {{"mixr", o.bytes}};
  case AdjustKind::SelectiveColor:
    o.u16(1);
    o.u16(p.relative ? 0 : 1);
    for (int i = 0; i < 4; ++i) {
      o.u16(0);
    }
    for (int v : p.selective) {
      o.u16(v & 0xFFFF);
    }
    return {{"selc", o.bytes}};
  case AdjustKind::Threshold:
    o.u16(p.level);
    o.u16(0);
    return {{"thrs", o.bytes}};
  case AdjustKind::Posterize:
    o.u16(p.posterize);
    o.u16(0);
    return {{"post", o.bytes}};
  case AdjustKind::Invert:
    return {{"nvrt", {}}};
  case AdjustKind::PhotoFilter:
    o.u16(2);
    o.u16(0);
    for (int v : p.photo) {
      o.u16(v * 257);
    }
    o.u16(0);
    o.u32(static_cast<std::uint32_t>(p.density));
    o.u8(p.preserve_luminosity ? 1 : 0);
    return {{"phfl", o.bytes}};
  case AdjustKind::BlackWhite: {
    Descriptor d = desc_object("null");
    const char *keys[6] = {"Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt"};
    for (std::size_t i = 0; i < 6; ++i) {
      d[keys[i]] = p.bw[i];
    }
    d["useTint"] = false;
    d["tintColor"] = rgb_object({225, 211, 179});
    d["bwPresetKind"] = 1;
    d["blackAndWhitePresetFileName"] = "";
    return {{"blwh", versioned_descriptor(d)}};
  }
  case AdjustKind::GradientMap: {
    o.u16(1);
    o.u8(0);
    o.u8(0);
    o.unicode("Custom");
    o.u16(2);
    const std::array<int, 3> ends[2] = {p.gradient_from, p.gradient_to};
    for (int i = 0; i < 2; ++i) {
      o.u32(static_cast<std::uint32_t>(i * 4096));
      o.u32(50);
      o.u16(0);
      for (int v : ends[i]) {
        o.u16(v * 257);
      }
      o.u16(0);
      o.u16(0);
    }
    o.u16(2);
    for (int i = 0; i < 2; ++i) {
      o.u32(static_cast<std::uint32_t>(i * 4096));
      o.u32(50);
      o.u16(255);
    }
    o.u16(2);
    o.u16(32);
    o.u16(32);
    o.u16(0);
    o.u32(0);
    o.u16(0);
    o.u16(0);
    o.u32(2048);
    o.u16(3);
    for (int i = 0; i < 4; ++i) {
      o.u16(0);
    }
    for (int i = 0; i < 4; ++i) {
      o.u16(32768);
    }
    o.u16(0);
    return {{"grdm", o.bytes}};
  }
  case AdjustKind::Desaturate:
    notes.push_back("Desaturate adjustment saved as Hue/Saturation -100");
    {
      AdjustParams h = p;
      h.kind = AdjustKind::HueSaturation;
      h.hue = 0;
      h.saturation = -100;
      h.lightness = 0;
      return adjust_to_psd(h, notes);
    }
  case AdjustKind::ReplaceColor:
    notes.push_back("Replace Color is not an adjustment layer in Photoshop");
    return {};
  }
  return {};
}

PsdFillImport fill_from_psd(const std::vector<PsdBlock> &blocks) {
  PsdFillImport r;
  const PsdBlock *solid = find(blocks, "SoCo");
  const PsdBlock *grad = find(blocks, "GdFl");
  if (!solid && !grad) {
    return r;
  }
  r.found = true;
  Descriptor d;
  std::string error;
  if (!read_versioned_descriptor((solid ? solid : grad)->data, 0, d, error)) {
    r.notes.push_back("unreadable: " + error);
    return r;
  }
  if (solid) {
    r.spec.kind = FillLayerKind::Solid;
    r.spec.color = rgb_from(d.contains("Clr ") ? d["Clr "] : Descriptor::object());
    r.ok = true;
    return r;
  }
  r.spec.kind = FillLayerKind::Gradient;
  GradientOverlay &g = r.spec.gradient;
  g.enabled = true;
  g.angle = desc_number(d, "Angl", 90.0);
  g.scale = clampi(desc_number(d, "Scl ", 100.0), 10, 150);
  g.reverse = desc_bool(d, "Rvrs", false);
  const std::string type = desc_enum_value(d, "Type");
  g.style = type == "Rdl " ? GradientStyle::Radial : GradientStyle::Linear;
  if (!type.empty() && type != "Lnr " && type != "Rdl ") {
    r.notes.push_back("gradient style '" + type + "' drawn as Linear");
  }
  const Descriptor grd = d.contains("Grad") ? d["Grad"] : Descriptor::object();
  if (grd.contains("Clrs") && grd["Clrs"].is_array() && grd["Clrs"].size() >= 2) {
    std::vector<std::pair<double, std::array<std::uint8_t, 3>>> stops;
    for (const Descriptor &s : grd["Clrs"]) {
      stops.push_back({desc_number(s, "Lctn", 0), rgb_from(s.contains("Clr ") ? s["Clr "] : Descriptor::object())});
    }
    std::sort(stops.begin(), stops.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    g.from = stops.front().second;
    g.to = stops.back().second;
    if (stops.size() > 2) {
      r.notes.push_back("gradient with " + std::to_string(stops.size()) + " colour stops kept as its two end colours");
    }
  } else {
    r.notes.push_back("gradient colours unreadable; black to white used");
  }
  r.ok = true;
  return r;
}

std::vector<PsdBlock> fill_to_psd(const FillLayerSpec &spec) {
  Descriptor d = desc_object("null");
  if (spec.kind == FillLayerKind::Solid) {
    d["Clr "] = rgb_object(spec.color);
    return {{"SoCo", versioned_descriptor(d)}};
  }
  const GradientOverlay &g = spec.gradient;
  d["Angl"] = desc_unit("#Ang", g.angle);
  d["Type"] = desc_enum("GrdT", g.style == GradientStyle::Radial ? "Rdl " : "Lnr ");
  d["Grad"] = gradient_descriptor(g.from, g.to);
  d["Rvrs"] = g.reverse;
  d["Scl "] = desc_unit("#Prc", static_cast<double>(g.scale));
  d["Algn"] = true;
  d["Dthr"] = false;
  Descriptor ofst = desc_object("Pnt ");
  ofst["Hrzn"] = desc_unit("#Prc", 0.0);
  ofst["Vrtc"] = desc_unit("#Prc", 0.0);
  d["Ofst"] = ofst;
  return {{"GdFl", versioned_descriptor(d)}};
}

}
