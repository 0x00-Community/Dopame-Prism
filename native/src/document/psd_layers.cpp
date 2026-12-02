#include "editor/document/psd_layers.hpp"

#include "editor/assets/psd_descriptor.hpp"
#include "editor/base/endian.hpp"
#include "editor/base/status.hpp"
#include "editor/base/text_encoding.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace editor {

namespace {

using Out = ByteWriter<std::vector<std::uint8_t>>;

ByteReader block_reader(const std::vector<std::uint8_t> &data) {
  return ByteReader(data.data(), data.size(), Endian::Big, "block is truncated");
}

void put_unicode(Out &o, const std::string &s) {
  const std::vector<std::uint16_t> units = utf8_to_utf16(s);
  o.u32(static_cast<std::uint32_t>(units.size() + 1));
  for (std::uint16_t c : units) {
    o.u16(c);
  }
  o.u16(0);
}

const PsdBlock *find(const std::vector<PsdBlock> &blocks, const char *key) {
  for (const PsdBlock &b : blocks) {
    if (b.key == key) {
      return &b;
    }
  }
  return nullptr;
}

int clampi(double v, int lo, int hi) { return static_cast<int>(std::clamp<double>(std::lround(v), lo, hi)); }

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
  ByteReader in = block_reader(b.data);
  if (in.u16() != 2) {
    throw ParseError("Levels version is not 2");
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
    LevelsRecord &l = p.channel_levels[static_cast<std::size_t>(c - 1)];
    l.in_black = std::clamp(rec[c][0], 0, 253);
    l.in_white = std::clamp(rec[c][1], l.in_black + 2, 255);
    l.out_black = std::clamp(rec[c][2], 0, 255);
    l.out_white = std::clamp(rec[c][3], 0, 255);
    l.gamma = static_cast<float>(std::clamp(rec[c][4] / 100.0, 0.1, 9.99));
  }
}

void read_curve(ByteReader &in, bool is_map, std::array<std::uint8_t, 256> &lut,
                std::vector<std::array<int, 2>> &out, PsdAdjustImport &r) {
  if (is_map) {
    for (int i = 0; i < 256; ++i) {
      lut[static_cast<std::size_t>(i)] = in.u8();
    }
    out.clear();
    return;
  }
  const int n = in.u16();
  if (n < 2 || n > 19) {
    throw ParseError("Curves point count is not 2..19");
  }
  std::vector<std::array<int, 2>> points;
  for (int i = 0; i < n; ++i) {
    const int y = in.u16();
    const int x = in.u16();
    points.push_back({std::clamp(x, 0, 255), std::clamp(y, 0, 255)});
  }
  lut = curve_lut(points);
  if (points.size() <= 16) {
    out = points;
  } else {
    r.notes.push_back("Curves with more than 16 points kept as a table");
  }
}

void read_curves(const PsdBlock &b, PsdAdjustImport &r) {
  ByteReader in = block_reader(b.data);
  const bool is_map = in.u8() != 0;
  const int version = in.u16();
  const std::uint32_t map = in.u32();
  if (version != 1 && version != 4) {
    throw ParseError("Curves version is not 1 or 4");
  }
  const int count = version == 1 ? __builtin_popcount(map) : static_cast<int>(map);
  AdjustParams &p = r.params;
  p.kind = AdjustKind::Curves;
  for (int i = 0; i < 256; ++i) {
    p.lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  }
  if (count < 1 || (version == 1 && (map & 15u) == 0)) {
    r.notes.push_back("Curves has no RGB curve; kept as the identity");
    p.points = {{0, 0}, {255, 255}};
    return;
  }
  if (version == 4) {
    read_curve(in, is_map, p.lut, p.points, r);
    if (count > 1) {
      r.notes.push_back("per-channel Curves ignored (only the RGB curve is kept)");
    }
    return;
  }
  if ((map & 1u) == 0) {
    p.points = {{0, 0}, {255, 255}};
  }
  for (int bit = 0; bit < 4; ++bit) {
    if ((map & (1u << bit)) == 0) {
      continue;
    }
    if (bit == 0) {
      read_curve(in, is_map, p.lut, p.points, r);
      continue;
    }
    ChannelCurve &curve = p.curves[static_cast<std::size_t>(bit - 1)];
    curve.on = true;
    read_curve(in, is_map, curve.lut, curve.points, r);
  }
  if ((map >> 4) != 0) {
    r.notes.push_back("Curves beyond the RGB channels ignored");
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
  ByteReader in = block_reader(b->data);
  p.brightness = std::clamp<int>(in.i16(), -150, 150);
  p.contrast = std::clamp<int>(in.i16(), -50, 100);
  r.notes.push_back("legacy Brightness/Contrast applied with the current formula");
}

void read_hue(const PsdBlock &b, PsdAdjustImport &r) {
  ByteReader in = block_reader(b.data);
  if (in.u16() != 2) {
    throw ParseError("Hue/Saturation version is not 2");
  }
  const bool colorize = in.u8() != 0;
  in.skip(1);
  const int tint_hue = in.i16();
  const int tint_sat = in.i16();
  const int tint_light = in.i16();
  AdjustParams &p = r.params;
  p.kind = AdjustKind::HueSaturation;
  p.colorize = colorize;
  p.hue = std::clamp<int>(in.i16(), -180, 180);
  p.saturation = std::clamp<int>(in.i16(), -100, 100);
  p.lightness = std::clamp<int>(in.i16(), -100, 100);
  if (colorize) {
    p.hue = ((tint_hue % 360) + 360) % 360;
    p.saturation = std::clamp(tint_sat, 0, 100);
    p.lightness = std::clamp(tint_light, -100, 100);
  }
  for (std::size_t i = 0; i < 6 && in.left() >= 14; ++i) {
    HueRange &range = p.ranges[i];
    for (int &v : range.bounds) {
      v = ((static_cast<int>(in.i16()) % 360) + 360) % 360;
    }
    range.hue = std::clamp<int>(in.i16(), -180, 180);
    range.saturation = std::clamp<int>(in.i16(), -100, 100);
    range.lightness = std::clamp<int>(in.i16(), -100, 100);
  }
}

void read_balance(const PsdBlock &b, PsdAdjustImport &r) {
  ByteReader in = block_reader(b.data);
  AdjustParams &p = r.params;
  p.kind = AdjustKind::ColorBalance;
  for (int &v : p.balance) {
    v = std::clamp<int>(in.i16(), -100, 100);
  }
  p.preserve_luminosity = in.left() >= 1 ? in.u8() != 0 : true;
}

void read_exposure(const PsdBlock &b, PsdAdjustImport &r) {
  ByteReader in = block_reader(b.data);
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
    throw ParseError(error);
  }
  AdjustParams &p = r.params;
  p.kind = AdjustKind::Vibrance;
  p.vibrance = clampi(desc_number(d, "vibrance", 0), -100, 100);
  p.saturation = clampi(desc_number(d, "Strt", 0), -100, 100);
}

void read_mixer(const PsdBlock &b, PsdAdjustImport &r) {
  ByteReader in = block_reader(b.data);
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
  ByteReader in = block_reader(b.data);
  in.u16();
  AdjustParams &p = r.params;
  p.kind = AdjustKind::SelectiveColor;
  p.relative = in.u16() == 0;
  in.skip(8);
  for (int &v : p.selective) {
    v = std::clamp<int>(in.i16(), -100, 100);
  }
}

void read_level(const PsdBlock &b, AdjustKind kind, PsdAdjustImport &r) {
  ByteReader in = block_reader(b.data);
  const int v = in.u16();
  r.params.kind = kind;
  if (kind == AdjustKind::Posterize) {
    r.params.posterize = std::clamp(v, 2, 255);
  } else {
    r.params.level = std::clamp(v, 1, 255);
  }
}

void read_photo(const PsdBlock &b, PsdAdjustImport &r) {
  ByteReader in = block_reader(b.data);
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
    throw ParseError(error);
  }
  AdjustParams &p = r.params;
  p.kind = AdjustKind::BlackWhite;
  const char *keys[6] = {"Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt"};
  for (std::size_t i = 0; i < 6; ++i) {
    p.bw[i] = clampi(desc_number(d, keys[i], p.bw[i]), -200, 300);
  }
  p.tint = desc_bool(d, "useTint", false);
  if (p.tint && d.contains("tintColor")) {
    const auto c = rgb_from(d["tintColor"]);
    p.tint_color = {c[0], c[1], c[2]};
  }
}

std::string read_unicode(ByteReader &in) {
  const std::uint32_t n = in.u32();
  in.need(std::size_t{n} * 2);
  std::vector<std::uint16_t> units(n);
  for (std::uint16_t &u : units) {
    u = in.u16();
  }
  return utf16_to_utf8(units);
}

void read_gradient_map(const PsdBlock &b, PsdAdjustImport &r) {
  ByteReader in = block_reader(b.data);
  const int version = in.u16();
  const bool reversed = in.u8() != 0;
  in.u8();
  if (version == 3) {
    in.skip(4);
  }
  read_unicode(in);
  const int stops = in.u16();
  std::vector<std::array<int, 5>> colors;
  for (int i = 0; i < stops; ++i) {
    const int location = static_cast<int>(in.u32());
    const int midpoint = static_cast<int>(in.u32());
    in.u16();
    const int cr = in.u16();
    const int cg = in.u16();
    const int cb = in.u16();
    in.u16();
    in.skip(2);
    colors.push_back({location, (cr + 128) / 257, (cg + 128) / 257, (cb + 128) / 257, midpoint});
  }
  if (colors.size() < 2) {
    throw ParseError("Gradient Map has fewer than 2 colour stops");
  }
  std::sort(colors.begin(), colors.end(), [](const auto &a, const auto &c) { return a[0] < c[0]; });
  AdjustParams &p = r.params;
  p.kind = AdjustKind::GradientMap;
  const auto &first = reversed ? colors.back() : colors.front();
  const auto &last = reversed ? colors.front() : colors.back();
  p.gradient_from = {first[1], first[2], first[3]};
  p.gradient_to = {last[1], last[2], last[3]};
  const bool plain =
      colors.size() == 2 && colors.front()[0] == 0 && colors.back()[0] == 4096 && colors.front()[4] == 50;
  if (!plain) {
    const auto mid_of = [](int m) { return std::clamp(static_cast<float>(m) / 100.0f, 0.05f, 0.95f); };
    const std::size_t n = colors.size();
    for (std::size_t i = 0; i < n; ++i) {
      const auto &c = colors[reversed ? n - 1 - i : i];
      GradientColorStop stop;
      const float at = std::clamp(static_cast<float>(c[0]) / 4096.0f, 0.0f, 1.0f);
      stop.at = reversed ? 1.0f - at : at;
      stop.mid = reversed ? (i + 1 < n ? 1.0f - mid_of(colors[n - 2 - i][4]) : 0.5f) : mid_of(c[4]);
      stop.color = {
          {static_cast<std::uint8_t>(c[1]), static_cast<std::uint8_t>(c[2]), static_cast<std::uint8_t>(c[3]), 255}};
      p.gradient_stops.push_back(stop);
    }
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

Descriptor gradient_descriptor(const GradientOverlay &g) {
  Descriptor grad = desc_object("Grdn");
  grad["Nm  "] = "Custom";
  grad["GrdF"] = desc_enum("GrdF", "CstS");
  grad["Intr"] = 4096.0;
  Descriptor colors = Descriptor::array();
  Descriptor trans = Descriptor::array();
  std::vector<GradientColorStop> cs = g.stops;
  std::vector<GradientAlphaStop> as = g.alpha_stops;
  if (cs.empty()) {
    cs = {{0.0f, 0.5f, {{g.from[0], g.from[1], g.from[2], 255}}}, {1.0f, 0.5f, {{g.to[0], g.to[1], g.to[2], 255}}}};
    as = {{0.0f, 0.5f, static_cast<float>(g.from_alpha)}, {1.0f, 0.5f, static_cast<float>(g.to_alpha)}};
  }
  for (const GradientColorStop &s : cs) {
    Descriptor stop = desc_object("Clrt");
    stop["Clr "] = rgb_object({s.color[0], s.color[1], s.color[2]});
    stop["Type"] = desc_enum("Clry", "UsrS");
    stop["Lctn"] = static_cast<int>(std::lround(s.at * 4096.0f));
    stop["Mdpn"] = static_cast<int>(std::lround(s.mid * 100.0f));
    colors.push_back(stop);
  }
  for (const GradientAlphaStop &s : as) {
    Descriptor t = desc_object("TrnS");
    t["Opct"] = desc_unit("#Prc", static_cast<double>(s.opacity) * 100.0);
    t["Lctn"] = static_cast<int>(std::lround(s.at * 4096.0f));
    t["Mdpn"] = static_cast<int>(std::lround(s.mid * 100.0f));
    trans.push_back(t);
  }
  grad["Clrs"] = colors;
  grad["Trns"] = trans;
  return grad;
}

constexpr std::pair<BlendMode, const char *> kBlendEnums[] = {{BlendMode::Normal, "Nrml"},
                                                              {BlendMode::Multiply, "Mltp"},
                                                              {BlendMode::Screen, "Scrn"},
                                                              {BlendMode::Overlay, "Ovrl"},
                                                              {BlendMode::Darken, "Drkn"},
                                                              {BlendMode::Lighten, "Lghn"},
                                                              {BlendMode::ColorDodge, "CDdg"},
                                                              {BlendMode::ColorBurn, "CBrn"},
                                                              {BlendMode::HardLight, "HrdL"},
                                                              {BlendMode::SoftLight, "SftL"},
                                                              {BlendMode::Difference, "Dfrn"},
                                                              {BlendMode::Exclusion, "Xclu"},
                                                              {BlendMode::LinearDodge, "linearDodge"},
                                                              {BlendMode::Dissolve, "Dslv"},
                                                              {BlendMode::LinearBurn, "linearBurn"},
                                                              {BlendMode::DarkerColor, "darkerColor"},
                                                              {BlendMode::LighterColor, "lighterColor"},
                                                              {BlendMode::VividLight, "vividLight"},
                                                              {BlendMode::LinearLight, "linearLight"},
                                                              {BlendMode::PinLight, "pinLight"},
                                                              {BlendMode::HardMix, "hardMix"},
                                                              {BlendMode::Subtract, "blendSubtraction"},
                                                              {BlendMode::Divide, "blendDivide"},
                                                              {BlendMode::Hue, "H   "},
                                                              {BlendMode::Saturation, "Strt"},
                                                              {BlendMode::Color, "Clr "},
                                                              {BlendMode::Luminosity, "Lmns"}};

bool blend_from_enum(const std::string &v, BlendMode &out) {
  for (const auto &[mode, name] : kBlendEnums) {
    if (v == name) {
      out = mode;
      return true;
    }
  }
  return false;
}

const char *blend_enum(BlendMode m) {
  for (const auto &[mode, name] : kBlendEnums) {
    if (mode == m) {
      return name;
    }
  }
  return "Nrml";
}

Contour contour_from(const Descriptor &e, const char *key) {
  Contour c;
  if (!e.contains(key) || !e[key].is_object()) {
    return c;
  }
  const Descriptor &d = e[key];
  std::vector<ContourPoint> pts;
  if (d.contains("Crv ") && d["Crv "].is_array()) {
    for (const Descriptor &p : d["Crv "]) {
      if (!p.is_object()) {
        continue;
      }
      const ContourPoint q{std::clamp(desc_number(p, "Hrzn", 0.0), 0.0, 255.0),
                           std::clamp(desc_number(p, "Vrtc", 0.0), 0.0, 255.0), !desc_bool(p, "Cnty", true)};
      if (pts.empty() || q.x > pts.back().x) {
        pts.push_back(q);
      }
    }
  }
  if (pts.size() >= 2 && pts.size() <= 32) {
    c.points = std::move(pts);
    c.name = d.contains("Nm  ") && d["Nm  "].is_string() ? d["Nm  "].get<std::string>() : "Custom";
  }
  return c;
}

Descriptor contour_descriptor(const Contour &c) {
  Descriptor d = desc_object("ShpC");
  d["Nm  "] = c.name;
  Descriptor pts = Descriptor::array();
  for (const ContourPoint &p : c.points) {
    Descriptor q = desc_object("CrPt");
    q["Hrzn"] = static_cast<double>(p.x);
    q["Vrtc"] = static_cast<double>(p.y);
    if (p.corner) {
      q["Cnty"] = false;
    }
    pts.push_back(q);
  }
  d["Crv "] = pts;
  return d;
}

void read_gradient(const Descriptor &d, GradientOverlay &g, std::vector<std::string> &notes) {
  g.angle = desc_number(d, "Angl", 90.0);
  g.scale = clampi(desc_number(d, "Scl ", 100.0), 10, 150);
  g.reverse = desc_bool(d, "Rvrs", false);
  const std::string type = desc_enum_value(d, "Type");
  g.style = type == "Rdl "   ? GradientStyle::Radial
            : type == "Angl" ? GradientStyle::Angle
            : type == "Rflc" ? GradientStyle::Reflected
            : type == "Dmnd" ? GradientStyle::Diamond
                             : GradientStyle::Linear;
  if (!type.empty() && type != "Lnr " && g.style == GradientStyle::Linear) {
    notes.push_back("gradient style '" + type + "' drawn as Linear");
  }
  const std::string method = desc_enum_value(d, "gradientsInterpolationMethod");
  g.interpolation = method == "Perc"   ? GradientInterpolation::Perceptual
                    : method == "Lnr " ? GradientInterpolation::Linear
                                       : GradientInterpolation::Classic;
  if (!method.empty() && method != "Perc" && method != "Lnr " && method != "Gcls") {
    notes.push_back("gradient method '" + method + "' drawn as Classic");
  }
  const Descriptor grd = d.contains("Grad") ? d["Grad"] : Descriptor::object();
  const auto at_of = [](const Descriptor &s) {
    return std::clamp(static_cast<float>(desc_number(s, "Lctn", 0)) / 4096.0f, 0.0f, 1.0f);
  };
  const auto mid_of = [](const Descriptor &s) {
    return std::clamp(static_cast<float>(desc_number(s, "Mdpn", 50)) / 100.0f, 0.05f, 0.95f);
  };
  bool plain = true;
  if (grd.contains("Clrs") && grd["Clrs"].is_array() && grd["Clrs"].size() >= 2) {
    std::vector<GradientColorStop> stops;
    for (const Descriptor &s : grd["Clrs"]) {
      const auto rgb = rgb_from(s.contains("Clr ") ? s["Clr "] : Descriptor::object());
      stops.push_back({at_of(s), mid_of(s), {{rgb[0], rgb[1], rgb[2], 255}}});
    }
    std::stable_sort(stops.begin(), stops.end(), [](const auto &a, const auto &b) { return a.at < b.at; });
    g.from = {stops.front().color[0], stops.front().color[1], stops.front().color[2]};
    g.to = {stops.back().color[0], stops.back().color[1], stops.back().color[2]};
    plain = stops.size() == 2 && stops.front().at == 0.0f && stops.back().at == 1.0f && stops.front().mid == 0.5f;
    g.stops = std::move(stops);
  } else {
    notes.push_back("gradient colours unreadable; black to white used");
  }
  if (grd.contains("Trns") && grd["Trns"].is_array() && !grd["Trns"].empty()) {
    std::vector<GradientAlphaStop> stops;
    for (const Descriptor &t : grd["Trns"]) {
      stops.push_back(
          {at_of(t), mid_of(t), static_cast<float>(std::clamp(desc_number(t, "Opct", 100.0) / 100.0, 0.0, 1.0))});
    }
    std::stable_sort(stops.begin(), stops.end(), [](const auto &a, const auto &b) { return a.at < b.at; });
    g.from_alpha = stops.front().opacity;
    g.to_alpha = stops.back().opacity;
    plain =
        plain && stops.size() == 2 && stops.front().at == 0.0f && stops.back().at == 1.0f && stops.front().mid == 0.5f;
    g.alpha_stops = std::move(stops);
  } else {
    g.alpha_stops = {{}};
  }
  if (plain) {
    g.stops.clear();
    g.alpha_stops.clear();
  }
}

void put_gradient(Descriptor &d, const GradientOverlay &g) {
  d["Angl"] = desc_unit("#Ang", g.angle);
  d["Type"] = desc_enum("GrdT", g.style == GradientStyle::Radial      ? "Rdl "
                                : g.style == GradientStyle::Angle     ? "Angl"
                                : g.style == GradientStyle::Reflected ? "Rflc"
                                : g.style == GradientStyle::Diamond   ? "Dmnd"
                                                                      : "Lnr ");
  d["Grad"] = gradient_descriptor(g);
  if (g.interpolation != GradientInterpolation::Classic) {
    d["gradientsInterpolationMethod"] = desc_enum(
        "gradientInterpolationMethodType", g.interpolation == GradientInterpolation::Perceptual ? "Perc" : "Lnr ");
  }
  d["Rvrs"] = g.reverse;
  d["Scl "] = desc_unit("#Prc", static_cast<double>(g.scale));
  d["Algn"] = true;
  d["Dthr"] = false;
  Descriptor ofst = desc_object("Pnt ");
  ofst["Hrzn"] = desc_unit("#Prc", 0.0);
  ofst["Vrtc"] = desc_unit("#Prc", 0.0);
  d["Ofst"] = ofst;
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
    if (!parse_failure(e)) {
      throw;
    }
    r.notes.push_back(std::string("unreadable: ") + e.what());
  }
  return r;
}

std::vector<PsdBlock> adjust_to_psd(const AdjustParams &p, std::vector<std::string> &notes) {
  std::vector<std::uint8_t> bytes;
  Out o(bytes);
  switch (p.kind) {
  case AdjustKind::Levels:
    o.u16(2);
    o.u16(p.in_black);
    o.u16(p.in_white);
    o.u16(p.out_black);
    o.u16(p.out_white);
    o.u16(static_cast<int>(std::lround(p.gamma * 100.0f)));
    for (const LevelsRecord &l : p.channel_levels) {
      o.u16(l.in_black);
      o.u16(l.in_white);
      o.u16(l.out_black);
      o.u16(l.out_white);
      o.u16(static_cast<int>(std::lround(l.gamma * 100.0f)));
    }
    for (int i = 4; i < 29; ++i) {
      o.u16(0);
      o.u16(255);
      o.u16(0);
      o.u16(255);
      o.u16(100);
    }
    return {{"levl", bytes}};
  case AdjustKind::Curves: {
    std::vector<std::pair<int, const std::array<std::uint8_t, 256> *>> luts = {{0, &p.lut}};
    bool arbitrary = p.points.empty();
    bool pointed = !p.points.empty();
    std::uint32_t map = 1;
    for (std::size_t c = 0; c < 3; ++c) {
      if (p.curves[c].on) {
        luts.push_back({static_cast<int>(c + 1), &p.curves[c].lut});
        arbitrary = arbitrary || p.curves[c].points.empty();
        pointed = pointed || !p.curves[c].points.empty();
        map |= 1u << (c + 1);
      }
    }
    if (arbitrary) {
      if (pointed) {
        notes.push_back("Curves mixes drawn and point curves: all saved as drawn 256-entry maps, control points dropped");
      }
      o.u8(1);
      o.u16(1);
      o.u32(map);
      for (const auto &lut : luts) {
        bytes.insert(bytes.end(), lut.second->begin(), lut.second->end());
      }
      o.fourcc("Crv ");
      o.u16(4);
      o.u32(static_cast<std::uint32_t>(luts.size()));
      for (const auto &lut : luts) {
        o.u16(lut.first);
        bytes.insert(bytes.end(), lut.second->begin(), lut.second->end());
      }
      return {{"curv", bytes}};
    }
    std::vector<std::pair<int, std::vector<std::array<int, 2>>>> curves = {{0, p.points}};
    for (std::size_t c = 0; c < 3; ++c) {
      if (p.curves[c].on) {
        curves.push_back({static_cast<int>(c + 1), p.curves[c].points});
      }
    }
    o.u8(0);
    o.u16(1);
    o.u32(map);
    for (const auto &curve : curves) {
      put_points(o, curve.second);
    }
    o.fourcc("Crv ");
    o.u16(4);
    o.u32(static_cast<std::uint32_t>(curves.size()));
    for (const auto &curve : curves) {
      o.u16(curve.first);
      put_points(o, curve.second);
    }
    return {{"curv", bytes}};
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
    return {{"brit", bytes}, {"CgEd", versioned_descriptor(d)}};
  }
  case AdjustKind::HueSaturation:
    o.u16(2);
    o.u8(p.colorize ? 1 : 0);
    o.u8(0);
    o.u16(p.colorize ? p.hue : 0);
    o.u16(p.colorize ? p.saturation : 25);
    o.u16(p.colorize ? p.lightness & 0xFFFF : 0);
    o.u16(p.colorize ? 0 : p.hue & 0xFFFF);
    o.u16(p.colorize ? 0 : p.saturation & 0xFFFF);
    o.u16(p.colorize ? 0 : p.lightness & 0xFFFF);
    for (const HueRange &range : p.ranges) {
      for (int v : range.bounds) {
        o.u16(v);
      }
      o.u16(range.hue & 0xFFFF);
      o.u16(range.saturation & 0xFFFF);
      o.u16(range.lightness & 0xFFFF);
    }
    return {{"hue2", bytes}};
  case AdjustKind::ColorBalance:
    for (int v : p.balance) {
      o.u16(v & 0xFFFF);
    }
    o.u8(p.preserve_luminosity ? 1 : 0);
    o.u8(0);
    return {{"blnc", bytes}};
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
    return {{"expA", bytes}};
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
    return {{"mixr", bytes}};
  case AdjustKind::SelectiveColor:
    o.u16(1);
    o.u16(p.relative ? 0 : 1);
    for (int i = 0; i < 4; ++i) {
      o.u16(0);
    }
    for (int v : p.selective) {
      o.u16(v & 0xFFFF);
    }
    return {{"selc", bytes}};
  case AdjustKind::Threshold:
    o.u16(p.level);
    o.u16(0);
    return {{"thrs", bytes}};
  case AdjustKind::Posterize:
    o.u16(p.posterize);
    o.u16(0);
    return {{"post", bytes}};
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
    return {{"phfl", bytes}};
  case AdjustKind::BlackWhite: {
    Descriptor d = desc_object("null");
    const char *keys[6] = {"Rd  ", "Yllw", "Grn ", "Cyn ", "Bl  ", "Mgnt"};
    for (std::size_t i = 0; i < 6; ++i) {
      d[keys[i]] = p.bw[i];
    }
    d["useTint"] = p.tint;
    d["tintColor"] = rgb_object({static_cast<std::uint8_t>(p.tint_color[0]), static_cast<std::uint8_t>(p.tint_color[1]),
                                 static_cast<std::uint8_t>(p.tint_color[2])});
    d["bwPresetKind"] = 1;
    d["blackAndWhitePresetFileName"] = "";
    return {{"blwh", versioned_descriptor(d)}};
  }
  case AdjustKind::GradientMap: {
    o.u16(1);
    o.u8(0);
    o.u8(0);
    put_unicode(o, "Custom");
    std::vector<GradientColorStop> stops = p.gradient_stops;
    if (stops.empty()) {
      const auto rgba = [](const std::array<int, 3> &c) {
        return Rgba8{
            {static_cast<std::uint8_t>(c[0]), static_cast<std::uint8_t>(c[1]), static_cast<std::uint8_t>(c[2]), 255}};
      };
      stops = {{0.0f, 0.5f, rgba(p.gradient_from)}, {1.0f, 0.5f, rgba(p.gradient_to)}};
    }
    o.u16(static_cast<std::uint16_t>(stops.size()));
    for (const GradientColorStop &s : stops) {
      o.u32(static_cast<std::uint32_t>(std::lround(s.at * 4096.0f)));
      o.u32(static_cast<std::uint32_t>(std::lround(s.mid * 100.0f)));
      o.u16(0);
      for (int c = 0; c < 3; ++c) {
        o.u16(static_cast<std::uint16_t>(s.color[static_cast<std::size_t>(c)] * 257));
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
    return {{"grdm", bytes}};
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
  r.spec.gradient.enabled = true;
  read_gradient(d, r.spec.gradient, r.notes);
  r.ok = true;
  return r;
}

std::vector<PsdBlock> fill_to_psd(const FillLayerSpec &spec) {
  Descriptor d = desc_object("null");
  if (spec.kind == FillLayerKind::Solid) {
    d["Clr "] = rgb_object(spec.color);
    return {{"SoCo", versioned_descriptor(d)}};
  }
  put_gradient(d, spec.gradient);
  return {{"GdFl", versioned_descriptor(d)}};
}

PsdStyleImport style_from_psd(const std::vector<PsdBlock> &blocks) {
  PsdStyleImport r;
  const PsdBlock *b = find(blocks, "lfx2");
  if (!b) {
    b = find(blocks, "lmfx");
  }
  if (!b) {
    return r;
  }
  r.found = true;
  Descriptor d;
  std::string error;
  if (!read_versioned_descriptor(b->data, 4, d, error)) {
    r.notes.push_back("unreadable: " + error);
    return r;
  }
  LayerStyle &st = r.style;
  auto effects = [&](const char *single, const char *multi, const char *label) {
    std::vector<const Descriptor *> out;
    if (multi && d.contains(multi) && d[multi].is_array()) {
      for (const Descriptor &e : d[multi]) {
        if (e.is_object() && desc_bool(e, "present", true)) {
          out.push_back(&e);
        }
      }
      if (out.size() > kMaxEffectInstances) {
        r.notes.push_back(std::to_string(out.size()) + " " + label + " effects: the bottom " +
                          std::to_string(kMaxEffectInstances) + " kept");
        out.erase(out.begin(), out.end() - static_cast<std::ptrdiff_t>(kMaxEffectInstances));
      }
      if (!out.empty()) {
        return out;
      }
    }
    const Descriptor *one = d.contains(single) && d[single].is_object() ? &d[single] : nullptr;
    if (one && desc_bool(*one, "present", true)) {
      out.push_back(one);
    }
    return out;
  };
  auto effect = [&](const char *single, const char *multi, const char *label) -> const Descriptor * {
    const std::vector<const Descriptor *> all = effects(single, multi, label);
    if (all.size() > 1) {
      r.notes.push_back(std::to_string(all.size()) + " " + label + " effects kept as the first one");
    }
    return all.empty() ? nullptr : all.front();
  };
  auto each = [&](const char *single, const char *multi, const char *label, auto &first, auto &more, auto read) {
    const std::vector<const Descriptor *> all = effects(single, multi, label);
    for (std::size_t i = all.size(); i-- > 0;) {
      if (i + 1 == all.size()) {
        read(*all[i], first);
      } else {
        more.emplace_back();
        read(*all[i], more.back());
      }
    }
  };
  auto blend = [&](const Descriptor &e, const char *key, BlendMode fallback, const char *label) {
    const std::string v = desc_enum_value(e, key);
    if (v.empty()) {
      return fallback;
    }
    BlendMode m = fallback;
    if (!blend_from_enum(v, m)) {
      r.notes.push_back(std::string(label) + " blend mode '" + v + "' replaced by its default");
    }
    return m;
  };
  auto color = [&](const Descriptor &e, const char *key, const std::array<std::uint8_t, 3> &fallback) {
    return e.contains(key) && e[key].is_object() ? rgb_from(e[key]) : fallback;
  };
  auto pct = [&](const Descriptor &e, const char *key, double fallback) {
    return std::clamp(desc_number(e, key, fallback * 100.0) / 100.0, 0.0, 1.0);
  };
  auto px = [&](const Descriptor &e, const char *key, int fallback, int hi) {
    return clampi(desc_number(e, key, fallback), 0, hi);
  };
  auto shape = [&](const Descriptor &e, auto &x) {
    x.contour = contour_from(e, "TrnS");
    x.anti_aliased = desc_bool(e, "AntA", false);
    x.noise = std::clamp(desc_number(e, "Nose", 0.0) / 100.0, 0.0, 1.0);
  };
  auto range = [&](const Descriptor &e, const char *label) {
    const double v = desc_number(e, "Inpr", 50.0);
    if (std::fabs(v - 50.0) > 0.01) {
      r.notes.push_back(std::string(label) + " contour range " + std::to_string(static_cast<int>(v)) +
                        "% drawn as 50%");
    }
  };
  auto glow_fill = [&](const Descriptor &e, auto &x) {
    x.range = clampi(desc_number(e, "Inpr", 50.0), 1, 100);
    x.jitter = std::clamp(desc_number(e, "ShdN", 0.0) / 100.0, 0.0, 1.0);
    x.gradient.from = x.color;
    x.gradient.to = x.color;
    x.gradient.to_alpha = 0.0;
    if (e.contains("Grad") && e["Grad"].is_object()) {
      x.gradient_fill = true;
      read_gradient(e, x.gradient, r.notes);
    }
  };
  each("DrSh", "dropShadowMulti", "drop shadow", st.shadow, st.more_shadows, [&](const Descriptor &ed, DropShadow &x) {
    const Descriptor *e = &ed;
    x.enabled = desc_bool(*e, "enab", true);
    x.mode = blend(*e, "Md  ", x.mode, "drop shadow");
    x.color = color(*e, "Clr ", x.color);
    x.opacity = pct(*e, "Opct", x.opacity);
    x.angle = desc_number(*e, "lagl", x.angle);
    x.distance = px(*e, "Dstn", x.distance, 30000);
    x.spread = px(*e, "Ckmt", x.spread, 100);
    x.size = px(*e, "blur", x.size, 250);
    shape(*e, x);
  });
  each("IrSh", "innerShadowMulti", "inner shadow", st.inner, st.more_inner, [&](const Descriptor &ed, InnerShadow &x) {
    const Descriptor *e = &ed;
    x.enabled = desc_bool(*e, "enab", true);
    x.mode = blend(*e, "Md  ", x.mode, "inner shadow");
    x.color = color(*e, "Clr ", x.color);
    x.opacity = pct(*e, "Opct", x.opacity);
    x.angle = desc_number(*e, "lagl", x.angle);
    x.distance = px(*e, "Dstn", x.distance, 30000);
    x.choke = px(*e, "Ckmt", x.choke, 100);
    x.size = px(*e, "blur", x.size, 250);
    shape(*e, x);
  });
  if (const Descriptor *e = effect("OrGl", nullptr, "outer glow")) {
    OuterGlow &x = st.glow;
    x.enabled = desc_bool(*e, "enab", true);
    x.mode = blend(*e, "Md  ", x.mode, "outer glow");
    x.color = color(*e, "Clr ", x.color);
    x.opacity = pct(*e, "Opct", x.opacity);
    x.spread = px(*e, "Ckmt", x.spread, 100);
    x.size = px(*e, "blur", x.size, 250);
    shape(*e, x);
    glow_fill(*e, x);
  }
  if (const Descriptor *e = effect("IrGl", nullptr, "inner glow")) {
    InnerGlow &x = st.inner_glow;
    x.enabled = desc_bool(*e, "enab", true);
    x.mode = blend(*e, "Md  ", x.mode, "inner glow");
    x.color = color(*e, "Clr ", x.color);
    x.opacity = pct(*e, "Opct", x.opacity);
    x.choke = px(*e, "Ckmt", x.choke, 100);
    x.size = px(*e, "blur", x.size, 250);
    x.source = desc_enum_value(*e, "glwS") == "SrcC" ? GlowSource::Center : GlowSource::Edge;
    shape(*e, x);
    glow_fill(*e, x);
  }
  if (const Descriptor *e = effect("ebbl", nullptr, "bevel")) {
    BevelEmboss &x = st.bevel;
    x.enabled = desc_bool(*e, "enab", true);
    const std::string style = desc_enum_value(*e, "bvlS");
    x.style = style == "OtrB"   ? BevelStyle::Outer
              : style == "Embs" ? BevelStyle::Emboss
              : style == "PlEb" ? BevelStyle::Pillow
                                : BevelStyle::Inner;
    if (style == "strokeEmboss") {
      r.notes.push_back("stroke emboss drawn as inner bevel");
    }
    x.depth = clampi(desc_number(*e, "srgR", x.depth), 1, 1000);
    x.up = desc_enum_value(*e, "bvlD") != "Out ";
    x.size = px(*e, "blur", x.size, 250);
    x.soften = px(*e, "Sftn", x.soften, 16);
    x.angle = desc_number(*e, "lagl", x.angle);
    x.altitude = std::clamp(desc_number(*e, "Lald", x.altitude), 0.0, 90.0);
    x.highlight_mode = blend(*e, "hglM", x.highlight_mode, "bevel highlight");
    x.highlight_color = color(*e, "hglC", x.highlight_color);
    x.highlight_opacity = pct(*e, "hglO", x.highlight_opacity);
    x.shadow_mode = blend(*e, "sdwM", x.shadow_mode, "bevel shadow");
    x.shadow_color = color(*e, "sdwC", x.shadow_color);
    x.shadow_opacity = pct(*e, "sdwO", x.shadow_opacity);
    x.gloss = contour_from(*e, "TrnS");
    x.gloss_anti_aliased = desc_bool(*e, "antialiasGloss", false);
    x.contour_enabled = desc_bool(*e, "useShape", false);
    x.contour = contour_from(*e, "MpgS");
    x.contour_anti_aliased = desc_bool(*e, "AntA", false);
    if (x.contour_enabled) {
      range(*e, "bevel contour");
    }
    if (desc_bool(*e, "useTexture", false)) {
      r.notes.push_back("bevel texture not applied");
    }
    const std::string technique = desc_enum_value(*e, "bvlT");
    x.technique = technique == "PrBL"   ? BevelTechnique::ChiselHard
                  : technique == "Slmt" ? BevelTechnique::ChiselSoft
                                        : BevelTechnique::Smooth;
    if (!technique.empty() && technique != "SfBL" && technique != "PrBL" && technique != "Slmt") {
      r.notes.push_back("bevel technique '" + technique + "' drawn as Smooth");
    }
  }
  if (const Descriptor *e = effect("ChFX", nullptr, "satin")) {
    Satin &x = st.satin;
    x.enabled = desc_bool(*e, "enab", true);
    x.mode = blend(*e, "Md  ", x.mode, "satin");
    x.color = color(*e, "Clr ", x.color);
    x.opacity = pct(*e, "Opct", x.opacity);
    x.angle = desc_number(*e, "lagl", x.angle);
    x.distance = px(*e, "Dstn", x.distance, 250);
    x.size = px(*e, "blur", x.size, 250);
    x.invert = desc_bool(*e, "Invr", x.invert);
    x.contour = contour_from(*e, "MpgS");
    x.anti_aliased = desc_bool(*e, "AntA", false);
  }
  each("FrFX", "frameFXMulti", "stroke", st.stroke, st.more_strokes, [&](const Descriptor &ed, StrokeEffect &x) {
    const Descriptor *e = &ed;
    x.enabled = desc_bool(*e, "enab", true);
    x.mode = blend(*e, "Md  ", x.mode, "stroke");
    x.color = color(*e, "Clr ", x.color);
    x.opacity = pct(*e, "Opct", x.opacity);
    x.size = clampi(desc_number(*e, "Sz  ", x.size), 1, 250);
    const std::string pos = desc_enum_value(*e, "Styl");
    x.position = pos == "InsF"   ? StrokePosition::Inside
                 : pos == "CtrF" ? StrokePosition::Center
                                 : StrokePosition::Outside;
    const std::string paint = desc_enum_value(*e, "PntT");
    if (paint == "GrFl") {
      x.fill = StrokeFill::Gradient;
      read_gradient(*e, x.gradient, r.notes);
    } else if (!paint.empty() && paint != "SClr") {
      r.notes.push_back("pattern stroke drawn with its colour");
    }
  });
  each("SoFi", "solidFillMulti", "colour overlay", st.overlay, st.more_overlays, [&](const Descriptor &e, ColorOverlay &x) {
    x.enabled = desc_bool(e, "enab", true);
    x.mode = blend(e, "Md  ", x.mode, "colour overlay");
    x.color = color(e, "Clr ", x.color);
    x.opacity = pct(e, "Opct", x.opacity);
  });
  each("GrFl", "gradientFillMulti", "gradient overlay", st.gradient, st.more_gradients,
       [&](const Descriptor &e, GradientOverlay &x) {
         x.enabled = desc_bool(e, "enab", true);
         x.mode = blend(e, "Md  ", x.mode, "gradient overlay");
         x.opacity = pct(e, "Opct", x.opacity);
         read_gradient(e, x, r.notes);
       });
  for (const char *key : {"patternFill", "patternFillMulti"}) {
    if (d.contains(key)) {
      r.notes.push_back("pattern overlay not supported");
    }
  }
  r.hidden = !desc_bool(d, "masterFXSwitch", true);
  const double scale = desc_number(d, "Scl ", 100.0);
  if (std::fabs(scale - 100.0) > 0.01) {
    r.notes.push_back("effects scale " + std::to_string(static_cast<int>(scale)) + "% not applied");
  }
  r.ok = true;
  return r;
}

std::vector<PsdBlock> style_to_psd(const LayerStyle &st, bool hidden) {
  Descriptor d = desc_object("null");
  d["Scl "] = desc_unit("#Prc", 100.0);
  d["masterFXSwitch"] = !hidden;
  auto head = [](const char *cls, bool enabled) {
    Descriptor e = desc_object(cls);
    e["enab"] = enabled;
    e["present"] = enabled;
    e["showInDialog"] = true;
    return e;
  };
  auto mode = [](BlendMode m) { return desc_enum("BlnM", blend_enum(m)); };
  auto pct = [](double v) { return desc_unit("#Prc", v * 100.0); };
  auto pxu = [](int v) { return desc_unit("#Pxl", static_cast<double>(v)); };
  auto drop = [&](const DropShadow &x) {
    Descriptor e = head("DrSh", x.enabled);
    e["Md  "] = mode(x.mode);
    e["Clr "] = rgb_object(x.color);
    e["Opct"] = pct(x.opacity);
    e["uglg"] = false;
    e["lagl"] = desc_unit("#Ang", x.angle);
    e["Dstn"] = pxu(x.distance);
    e["Ckmt"] = pxu(x.spread);
    e["blur"] = pxu(x.size);
    e["Nose"] = desc_unit("#Prc", x.noise * 100.0);
    e["AntA"] = x.anti_aliased;
    e["TrnS"] = contour_descriptor(x.contour);
    e["layerConceals"] = true;
    return e;
  };
  auto inner = [&](const InnerShadow &x) {
    Descriptor e = head("IrSh", x.enabled);
    e["Md  "] = mode(x.mode);
    e["Clr "] = rgb_object(x.color);
    e["Opct"] = pct(x.opacity);
    e["uglg"] = false;
    e["lagl"] = desc_unit("#Ang", x.angle);
    e["Dstn"] = pxu(x.distance);
    e["Ckmt"] = pxu(x.choke);
    e["blur"] = pxu(x.size);
    e["Nose"] = desc_unit("#Prc", x.noise * 100.0);
    e["AntA"] = x.anti_aliased;
    e["TrnS"] = contour_descriptor(x.contour);
    return e;
  };
  auto frame = [&](const StrokeEffect &x) {
    Descriptor e = head("FrFX", x.enabled);
    e["Styl"] = desc_enum("FStl", x.position == StrokePosition::Inside   ? "InsF"
                                  : x.position == StrokePosition::Center ? "CtrF"
                                                                         : "OutF");
    e["PntT"] = desc_enum("FrFl", x.fill == StrokeFill::Gradient ? "GrFl" : "SClr");
    e["Md  "] = mode(x.mode);
    e["Opct"] = pct(x.opacity);
    e["Sz  "] = pxu(x.size);
    e["Clr "] = rgb_object(x.color);
    if (x.fill == StrokeFill::Gradient) {
      put_gradient(e, x.gradient);
    }
    e["overprint"] = false;
    return e;
  };
  auto solid = [&](const ColorOverlay &x) {
    Descriptor e = head("SoFi", x.enabled);
    e["Md  "] = mode(x.mode);
    e["Clr "] = rgb_object(x.color);
    e["Opct"] = pct(x.opacity);
    return e;
  };
  auto grad = [&](const GradientOverlay &x) {
    Descriptor e = head("GrFl", x.enabled);
    e["Md  "] = mode(x.mode);
    e["Opct"] = pct(x.opacity);
    put_gradient(e, x);
    return e;
  };
  auto put = [&](const char *single, const char *multi, const auto &first, const auto &more, auto make) {
    if (more.empty()) {
      d[single] = make(first);
      return;
    }
    Descriptor list = Descriptor::array();
    for (auto it = more.rbegin(); it != more.rend(); ++it) {
      list.push_back(make(*it));
      list.back()["present"] = true;
    }
    list.push_back(make(first));
    list.back()["present"] = true;
    d[multi] = list;
  };
  put("DrSh", "dropShadowMulti", st.shadow, st.more_shadows, drop);
  put("IrSh", "innerShadowMulti", st.inner, st.more_inner, inner);
  {
    const OuterGlow &x = st.glow;
    Descriptor e = head("OrGl", x.enabled);
    e["Md  "] = mode(x.mode);
    e["Clr "] = rgb_object(x.color);
    e["Opct"] = pct(x.opacity);
    e["GlwT"] = desc_enum("BETE", "SfBL");
    e["Ckmt"] = pxu(x.spread);
    e["blur"] = pxu(x.size);
    e["Nose"] = desc_unit("#Prc", x.noise * 100.0);
    e["ShdN"] = desc_unit("#Prc", x.jitter * 100.0);
    e["AntA"] = x.anti_aliased;
    e["TrnS"] = contour_descriptor(x.contour);
    e["Inpr"] = desc_unit("#Prc", static_cast<double>(x.range));
    if (x.gradient_fill) {
      e["Grad"] = gradient_descriptor(x.gradient);
    }
    d["OrGl"] = e;
  }
  {
    const InnerGlow &x = st.inner_glow;
    Descriptor e = head("IrGl", x.enabled);
    e["Md  "] = mode(x.mode);
    e["Clr "] = rgb_object(x.color);
    e["Opct"] = pct(x.opacity);
    e["GlwT"] = desc_enum("BETE", "SfBL");
    e["Ckmt"] = pxu(x.choke);
    e["blur"] = pxu(x.size);
    e["Nose"] = desc_unit("#Prc", x.noise * 100.0);
    e["ShdN"] = desc_unit("#Prc", x.jitter * 100.0);
    e["AntA"] = x.anti_aliased;
    e["TrnS"] = contour_descriptor(x.contour);
    e["Inpr"] = desc_unit("#Prc", static_cast<double>(x.range));
    if (x.gradient_fill) {
      e["Grad"] = gradient_descriptor(x.gradient);
    }
    e["glwS"] = desc_enum("IGSr", x.source == GlowSource::Center ? "SrcC" : "SrcE");
    d["IrGl"] = e;
  }
  {
    const BevelEmboss &x = st.bevel;
    Descriptor e = head("ebbl", x.enabled);
    e["hglM"] = mode(x.highlight_mode);
    e["hglC"] = rgb_object(x.highlight_color);
    e["hglO"] = pct(x.highlight_opacity);
    e["sdwM"] = mode(x.shadow_mode);
    e["sdwC"] = rgb_object(x.shadow_color);
    e["sdwO"] = pct(x.shadow_opacity);
    e["bvlT"] = desc_enum("bvlT", x.technique == BevelTechnique::ChiselHard   ? "PrBL"
                                  : x.technique == BevelTechnique::ChiselSoft ? "Slmt"
                                                                              : "SfBL");
    e["bvlS"] = desc_enum("BESl", x.style == BevelStyle::Outer    ? "OtrB"
                                  : x.style == BevelStyle::Emboss ? "Embs"
                                  : x.style == BevelStyle::Pillow ? "PlEb"
                                                                  : "InrB");
    e["uglg"] = false;
    e["lagl"] = desc_unit("#Ang", x.angle);
    e["Lald"] = desc_unit("#Ang", x.altitude);
    e["srgR"] = desc_unit("#Prc", static_cast<double>(x.depth));
    e["blur"] = pxu(x.size);
    e["bvlD"] = desc_enum("BESs", x.up ? "In  " : "Out ");
    e["TrnS"] = contour_descriptor(x.gloss);
    e["antialiasGloss"] = x.gloss_anti_aliased;
    e["Sftn"] = pxu(x.soften);
    e["useShape"] = x.contour_enabled;
    e["MpgS"] = contour_descriptor(x.contour);
    e["AntA"] = x.contour_anti_aliased;
    e["Inpr"] = desc_unit("#Prc", 50.0);
    e["useTexture"] = false;
    d["ebbl"] = e;
  }
  {
    const Satin &x = st.satin;
    Descriptor e = head("ChFX", x.enabled);
    e["Md  "] = mode(x.mode);
    e["Clr "] = rgb_object(x.color);
    e["AntA"] = x.anti_aliased;
    e["MpgS"] = contour_descriptor(x.contour);
    e["Invr"] = x.invert;
    e["Opct"] = pct(x.opacity);
    e["lagl"] = desc_unit("#Ang", x.angle);
    e["Dstn"] = pxu(x.distance);
    e["blur"] = pxu(x.size);
    d["ChFX"] = e;
  }
  put("FrFX", "frameFXMulti", st.stroke, st.more_strokes, frame);
  put("SoFi", "solidFillMulti", st.overlay, st.more_overlays, solid);
  put("GrFl", "gradientFillMulti", st.gradient, st.more_gradients, grad);
  return {{"lfx2", versioned_descriptor(d, 4)}};
}

}
