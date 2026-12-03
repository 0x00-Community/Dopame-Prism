#include "psd_filters_internal.hpp"

#include "editor/base/hex.hpp"
#include "editor/base/status.hpp"
#include "editor/document/args/filter_args.hpp"
#include "editor/document/psd/psd_layers.hpp"
#include "editor/document/smart_filter.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace editor {

namespace {

enum class Kind : std::uint8_t { Unit, Long, Double, Bool, Enum, Seed };

struct Choice {
  const char *ours;
  const char *ps;
};

struct Param {
  const char *arg;
  const char *key;
  Kind kind;
  const char *unit;
  double scale;
  double fallback;
  const Choice *choices = nullptr;
  std::size_t count = 0;
  bool integer = false;
};

enum class Colors : std::uint8_t { None, Both, Background };
enum class Special : std::uint8_t { None, Custom, Tiles, Wave, Ripple, Gallery };

struct FilterMap {
  const char *kind;
  const char *cls;
  std::int32_t id;
  const char *name;
  const Param *params;
  std::size_t count;
  Colors colors;
  Special special;
};

template <std::size_t N> constexpr std::size_t size_of(const Choice (&)[N]) { return N; }

constexpr Choice kQualityBlur[] = {{"low", "SBQL"}, {"medium", "SBQM"}, {"high", "SBQH"}};
constexpr Choice kSmartMode[] = {{"normal", "SBMN"}, {"edge_only", "SBME"}, {"overlay_edge", "SBMO"}};
constexpr Choice kBlurMethod[] = {{"spin", "Spn "}, {"zoom", "Zm  "}};
constexpr Choice kBlurQuality[] = {{"draft", "Drft"}, {"good", "Gd  "}, {"best", "Bst "}};
constexpr Choice kDistribution[] = {{"uniform", "Unfr"}, {"gaussian", "Gsn "}};
constexpr Choice kFillMode[] = {{"transparent", "Bckg"}, {"repeat", "Rpt "}, {"wrap", "Wrp "}};
constexpr Choice kWindMethod[] = {{"wind", "Wnd "}, {"blast", "Blst"}};
constexpr Choice kDirection[] = {{"left", "Left"}, {"right", "Rght"}};
constexpr Choice kEdge[] = {{"lower", "Lwr "}, {"upper", "Upr "}};
constexpr Choice kMezzotintTypes[] = {{"fine_dots", "FnDt"},     {"medium_dots", "MdmD"},    {"grainy_dots", "GrnD"},
                                 {"coarse_dots", "CrsD"},   {"short_lines", "ShrL"},    {"medium_lines", "MdmL"},
                                 {"long_lines", "LngL"},    {"short_strokes", "ShSt"},  {"medium_strokes", "MdmS"},
                                 {"long_strokes", "LngS"}};
constexpr Choice kNormal[] = {{"", "Nrml"}};
constexpr Choice kPolar[] = {{"rect_to_polar", "RctP"}, {"polar_to_rect", "PlrR"}};
constexpr Choice kZigZag[] = {{"around_center", "ArnC"}, {"out_from_center", "OtFr"}, {"pond_ripples", "PndR"}};
constexpr Choice kExtrudeType[] = {{"blocks", "Blks"}, {"pyramids", "Pyrm"}};
constexpr Choice kExtrudeDepth[] = {{"random", "Rndm"}, {"level", "LvlB"}};
constexpr Choice kEliminate[] = {{"odd", "ElmO"}, {"even", "ElmE"}};
constexpr Choice kCreate[] = {{"duplication", "CrtD"}, {"interpolation", "CrtI"}};
constexpr Choice kRippleSize[] = {{"8", "Sml "}, {"16", "Mdm "}, {"32", "Lrg "}};
constexpr Choice kWaveType[] = {{"sine", "WvSn"}, {"triangle", "WvTr"}, {"square", "WvSq"}};

constexpr Param kRadius[] = {{"radius", "Rds ", Kind::Unit, "#Pxl", 1.0, 1.0}};
constexpr Param kRadiusWhole[] = {{"radius", "Rds ", Kind::Unit, "#Pxl", 1.0, 1.0, nullptr, 0, true}};
constexpr Param kUnsharp[] = {{"amount", "Amnt", Kind::Unit, "#Prc", 100.0, 1.0},
                              {"radius", "Rds ", Kind::Unit, "#Pxl", 1.0, 1.0},
                              {"threshold", "Thsh", Kind::Long, "", 1.0, 0.0, nullptr, 0, true}};
constexpr Param kMotion[] = {{"angle", "Angl", Kind::Long, "", 1.0, 0.0, nullptr, 0, true},
                             {"distance", "Dstn", Kind::Unit, "#Pxl", 1.0, 10.0, nullptr, 0, true}};
constexpr Param kSurface[] = {{"radius", "Rds ", Kind::Unit, "#Pxl", 1.0, 5.0, nullptr, 0, true},
                              {"threshold", "Thsh", Kind::Long, "", 1.0, 15.0, nullptr, 0, true}};
constexpr Param kSmartBlur[] = {{"radius", "Rds ", Kind::Double, "", 1.0, 3.0},
                                {"threshold", "Thsh", Kind::Double, "", 1.0, 25.0},
                                {"quality", "SmBQ", Kind::Enum, "SmBQ", 0, 0, kQualityBlur, size_of(kQualityBlur)},
                                {"mode", "SmBM", Kind::Enum, "SmBM", 0, 0, kSmartMode, size_of(kSmartMode)}};
constexpr Param kRadial[] = {{"amount", "Amnt", Kind::Long, "", 1.0, 10.0, nullptr, 0, true},
                             {"method", "BlrM", Kind::Enum, "BlrM", 0, 0, kBlurMethod, size_of(kBlurMethod)},
                             {"quality", "BlrQ", Kind::Enum, "BlrQ", 0, 0, kBlurQuality, size_of(kBlurQuality)}};
constexpr Param kDust[] = {{"radius", "Rds ", Kind::Long, "", 1.0, 1.0, nullptr, 0, true},
                           {"threshold", "Thsh", Kind::Long, "", 1.0, 0.0, nullptr, 0, true}};
constexpr Param kAddNoise[] = {{"distribution", "Dstr", Kind::Enum, "Dstr", 0, 0, kDistribution, size_of(kDistribution)},
                               {"amount", "Nose", Kind::Unit, "#Prc", 100.0, 0.1},
                               {"monochromatic", "Mnch", Kind::Bool, "", 0, 0},
                               {"seed", "FlRs", Kind::Seed, "", 0, 0}};
constexpr Param kOffset[] = {{"horizontal", "Hrzn", Kind::Long, "", 1.0, 0.0, nullptr, 0, true},
                             {"vertical", "Vrtc", Kind::Long, "", 1.0, 0.0, nullptr, 0, true},
                             {"undefined", "Fl  ", Kind::Enum, "FlMd", 0, 0, kFillMode, size_of(kFillMode)}};
constexpr Param kEmboss[] = {{"angle", "Angl", Kind::Long, "", 1.0, 135.0, nullptr, 0, true},
                             {"height", "Hght", Kind::Long, "", 1.0, 3.0, nullptr, 0, true},
                             {"amount", "Amnt", Kind::Long, "", 100.0, 1.0}};
constexpr Param kWind[] = {{"method", "WndM", Kind::Enum, "WndM", 0, 0, kWindMethod, size_of(kWindMethod)},
                           {"direction", "Drct", Kind::Enum, "Drct", 0, 0, kDirection, size_of(kDirection)}};
constexpr Param kTrace[] = {{"level", "Lvl ", Kind::Long, "", 1.0, 128.0, nullptr, 0, true},
                            {"edge", "Edg ", Kind::Enum, "CntE", 0, 0, kEdge, size_of(kEdge)}};
constexpr Param kTiles[] = {{"count", "TlNm", Kind::Long, "", 1.0, 10.0, nullptr, 0, true},
                            {"max_offset", "TlOf", Kind::Long, "", 1.0, 10.0, nullptr, 0, true}};
constexpr Param kMosaic[] = {{"cell", "ClSz", Kind::Unit, "#Pxl", 1.0, 8.0, nullptr, 0, true}};
constexpr Param kCrystallize[] = {{"cell", "ClSz", Kind::Long, "", 1.0, 10.0, nullptr, 0, true},
                                  {nullptr, "FlRs", Kind::Seed, "", 0, 0}};
constexpr Param kPointillize[] = {{"cell", "ClSz", Kind::Long, "", 1.0, 8.0, nullptr, 0, true},
                                  {nullptr, "FlRs", Kind::Seed, "", 0, 0}};
constexpr Param kMezzotint[] = {{"type", "MztT", Kind::Enum, "MztT", 0, 0, kMezzotintTypes, size_of(kMezzotintTypes)},
                                {"seed", "FlRs", Kind::Seed, "", 0, 0}};
constexpr Param kHalftone[] = {{"radius", "Rds ", Kind::Long, "", 1.0, 8.0, nullptr, 0, true},
                               {"channel1", "Ang1", Kind::Long, "", 1.0, 108.0, nullptr, 0, true},
                               {"channel2", "Ang2", Kind::Long, "", 1.0, 162.0, nullptr, 0, true},
                               {"channel3", "Ang3", Kind::Long, "", 1.0, 90.0, nullptr, 0, true},
                               {"channel4", "Ang4", Kind::Long, "", 1.0, 45.0, nullptr, 0, true}};
constexpr Param kFibers[] = {{"variance", "Vrnc", Kind::Long, "", 1.0, 16.0, nullptr, 0, true},
                             {"strength", "Strg", Kind::Long, "", 1.0, 4.0, nullptr, 0, true},
                             {"seed", "RndS", Kind::Seed, "", 0, 0}};
constexpr Param kClouds[] = {{"seed", "FlRs", Kind::Seed, "", 0, 0}};
constexpr Param kTwirl[] = {{"angle", "Angl", Kind::Long, "", 1.0, 50.0, nullptr, 0, true}};
constexpr Param kPinch[] = {{"amount", "Amnt", Kind::Long, "", 100.0, 0.5}};
constexpr Param kSpherize[] = {{"amount", "Amnt", Kind::Long, "", 100.0, 0.5},
                               {nullptr, "SphM", Kind::Enum, "SphM", 0, 0, kNormal, size_of(kNormal)}};
constexpr Param kPolarParams[] = {{"mode", "Cnvr", Kind::Enum, "Cnvr", 0, 0, kPolar, size_of(kPolar)}};
constexpr Param kRipple[] = {{"amount", "Amnt", Kind::Long, "", 100.0, 1.0},
                             {"wavelength", "RplS", Kind::Enum, "RplS", 0, 0, kRippleSize, size_of(kRippleSize), true}};
constexpr Param kZigZagParams[] = {{"amount", "Amnt", Kind::Long, "", 100.0, 0.1},
                                   {"ridges", "NmbR", Kind::Long, "", 1.0, 5.0, nullptr, 0, true},
                                   {"style", "ZZTy", Kind::Enum, "ZZTy", 0, 0, kZigZag, size_of(kZigZag)}};
constexpr Param kExtrude[] = {{"size", "ExtS", Kind::Long, "", 1.0, 30.0, nullptr, 0, true},
                              {"depth", "ExtD", Kind::Long, "", 1.0, 30.0, nullptr, 0, true},
                              {"solid", "ExtF", Kind::Bool, "", 0, 0},
                              {"mask_incomplete", "ExtM", Kind::Bool, "", 0, 0},
                              {"type", "ExtT", Kind::Enum, "ExtT", 0, 0, kExtrudeType, size_of(kExtrudeType)},
                              {"depth_mode", "ExtR", Kind::Enum, "ExtR", 0, 0, kExtrudeDepth, size_of(kExtrudeDepth)},
                              {"seed", "FlRs", Kind::Seed, "", 0, 0}};
constexpr Param kDeInterlace[] = {{"eliminate", "IntE", Kind::Enum, "IntE", 0, 0, kEliminate, size_of(kEliminate)},
                                  {"create", "IntC", Kind::Enum, "IntC", 0, 0, kCreate, size_of(kCreate)}};
constexpr Param kDiffuse[] = {{nullptr, "Md  ", Kind::Enum, "DfsM", 0, 0, kNormal, size_of(kNormal)},
                              {nullptr, "FlRs", Kind::Seed, "", 0, 0}};

template <std::size_t N> constexpr FilterMap with(const char *kind, const char *cls, std::int32_t id, const char *name,
                                                  const Param (&params)[N], Colors colors = Colors::None,
                                                  Special special = Special::None) {
  return FilterMap{kind, cls, id, name, params, N, colors, special};
}

constexpr FilterMap plain(const char *kind, std::int32_t id, const char *name) {
  return FilterMap{kind, nullptr, id, name, nullptr, 0, Colors::None, Special::None};
}

constexpr FilterMap special(const char *kind, const char *cls, std::int32_t id, const char *name, Special s) {
  return FilterMap{kind, cls, id, name, nullptr, 0, Colors::None, s};
}

const FilterMap kFilters[] = {
    with("gaussian_blur", "GsnB", 1198747202, "Gaussian Blur...", kRadius),
    with("unsharp_mask", "UnsM", 1433301837, "Unsharp Mask...", kUnsharp),
    with("box_blur", "boxblur", 697, "Box Blur...", kRadiusWhole),
    with("motion_blur", "MtnB", 1299476034, "Motion Blur...", kMotion),
    with("surface_blur", "surfaceBlur", 701, "Surface Blur...", kSurface),
    with("smart_blur", "SmrB", 1399681602, "Smart Blur...", kSmartBlur),
    with("radial_blur", "RdlB", 1382313026, "Radial Blur...", kRadial),
    with("high_pass", "HghP", 1214736464, "High Pass...", kRadius),
    with("minimum", "Mnm ", 1299082528, "Minimum...", kRadiusWhole),
    with("maximum", "Mxm ", 1299737888, "Maximum...", kRadiusWhole),
    with("median", "Mdn ", 1298427424, "Median...", kRadiusWhole),
    with("dust_scratches", "DstS", 1148417107, "Dust && Scratches...", kDust),
    with("add_noise", "AdNs", 1097092723, "Add Noise...", kAddNoise),
    with("offset", "Ofst", 1332114292, "Offset...", kOffset),
    with("emboss", "Embs", 1164796531, "Emboss...", kEmboss),
    with("wind", "Wnd ", 1466852384, "Wind...", kWind),
    with("trace_contour", "TrcC", 1416782659, "Trace Contour...", kTrace),
    with("tiles", "Tls ", 1416393504, "Tiles...", kTiles, Colors::None, Special::Tiles),
    with("mosaic", "Msc ", 1299407648, "Mosaic...", kMosaic),
    with("crystallize", "Crst", 1131574132, "Crystallize...", kCrystallize),
    with("pointillize", "Pntl", 1349416044, "Pointillize...", kPointillize, Colors::Background),
    with("mezzotint", "Mztn", 1299870830, "Mezzotint...", kMezzotint),
    with("color_halftone", "ClrH", 1131180616, "Color Halftone...", kHalftone),
    with("fibers", "Fbrs", 1180856947, "Fibers...", kFibers, Colors::Both),
    with("clouds", "Clds", 1131177075, "Clouds", kClouds, Colors::Both),
    with("difference_clouds", "DfrC", 1147564611, "Difference Clouds", kClouds, Colors::Both),
    with("twirl", "Twrl", 1417114220, "Twirl...", kTwirl),
    with("pinch", "Pnch", 1349411688, "Pinch...", kPinch),
    with("spherize", "Sphr", 1399875698, "Spherize...", kSpherize),
    with("polar", "Plr ", 1349284384, "Polar Coordinates...", kPolarParams),
    with("ripple", "Rple", 1383099493, "Ripple...", kRipple),
    with("zigzag", "ZgZg", 1516722791, "ZigZag...", kZigZagParams),
    with("extrude", "Extr", 1165522034, "Extrude...", kExtrude),
    with("de_interlace", "Dntr", 1148089458, "De-Interlace...", kDeInterlace),
    with("diffuse", "Dfs ", 1147564832, "Diffuse...", kDiffuse),
    special("custom", "Cstm", 1131639917, "Custom...", Special::Custom),
    special("wave", "Wave", 1466005093, "Wave...", Special::Wave),
    plain("average", 1098281575, "Average"),
    plain("blur", 1114403360, "Blur"),
    plain("blur_more", 1114403405, "Blur More"),
    plain("despeckle", 1148416099, "Despeckle"),
    plain("facet", 1180922912, "Facet"),
    plain("fragment", 1181902701, "Fragment"),
    plain("sharpen", 1399353968, "Sharpen"),
    plain("sharpen_more", 1399353933, "Sharpen More"),
    plain("sharpen_edges", 1399353925, "Sharpen Edges"),
    plain("find_edges", 1181639749, "Find Edges"),
    plain("solarize", 1399616122, "Solarize"),
    plain("ntsc_colors", 1314149187, "NTSC Colors"),
};

struct GalleryKey {
  const char *arg;
  const char *key;
};

struct GalleryMap {
  const char *kind;
  const char *effect;
  std::array<GalleryKey, 3> keys;
  Colors colors;
};

constexpr std::int32_t kGalleryId = 1195730531;

const GalleryMap kGallery[] = {
    {"colored_pencil", "ClrP", {{{"pencil_width", "Pncl"}, {"stroke_pressure", "StrP"}, {"paper_brightness", "PprB"}}}, Colors::Background},
    {"cutout", "Ct  ", {{{"levels", "NmbL"}, {"simplicity", "EdgS"}, {"fidelity", "EdgF"}}}, Colors::None},
    {"dry_brush", "DryB", {{{"brush_size", "BrsS"}, {"brush_detail", "BrsD"}, {"texture", "Txtr"}}}, Colors::None},
    {"film_grain", "FlmG", {{{"grain", "Grn "}, {"highlight_area", "HghA"}, {"intensity", "Intn"}}}, Colors::None},
    {"fresco", "Frsc", {{{"brush_size", "BrsS"}, {"brush_detail", "BrsD"}, {"texture", "Txtr"}}}, Colors::None},
    {"neon_glow", "NGlw", {{{"glow_brightness", "Brgh"}, {nullptr, nullptr}, {nullptr, nullptr}}}, Colors::None},
    {"paint_daubs", "PntD", {{{"brush_size", "BrsS"}, {"sharpness", "Shrp"}, {nullptr, nullptr}}}, Colors::None},
    {"palette_knife", "PltK", {{{"stroke_size", "StrS"}, {"stroke_detail", "StDt"}, {"softness", "Sftn"}}}, Colors::None},
    {"plastic_wrap", "PlsW", {{{"highlight_strength", "HghS"}, {"detail", "Dtl "}, {"smoothness", "Smth"}}}, Colors::None},
    {"poster_edges", "PstE", {{{"thickness", "EdgT"}, {"intensity", "EdgI"}, {"posterization", "Pstr"}}}, Colors::None},
    {"rough_pastels", "RghP", {{{"stroke_length", "StrL"}, {"stroke_detail", "StDt"}, {"relief", "Rlf "}}}, Colors::None},
    {"smudge_stick", "SmdS", {{{"stroke_length", "StrL"}, {"highlight_area", "HghA"}, {"intensity", "Intn"}}}, Colors::None},
    {"sponge", "Spng", {{{"brush_size", "BrsS"}, {"definition", "Dfnt"}, {"smoothness", "Smth"}}}, Colors::None},
    {"underpainting", "Undr", {{{"brush_size", "BrsS"}, {"texture_coverage", "TxtC"}, {"relief", "Rlf "}}}, Colors::None},
    {"watercolor", "Wtrc", {{{"brush_detail", "BrsD"}, {"shadow_intensity", "ShdI"}, {"texture", "Txtr"}}}, Colors::None},
    {"accented_edges", "AccE", {{{"edge_width", "EdgW"}, {"edge_brightness", "EdgB"}, {"smoothness", "Smth"}}}, Colors::None},
    {"angled_strokes", "AngS", {{{"direction_balance", "DrcB"}, {"stroke_length", "StrL"}, {"sharpness", "Shrp"}}}, Colors::None},
    {"crosshatch", "Crsh", {{{"stroke_length", "StrL"}, {"sharpness", "Shrp"}, {"strength", "Strg"}}}, Colors::None},
    {"dark_strokes", "DrkS", {{{"balance", "Blnc"}, {"black_intensity", "BlcI"}, {"white_intensity", "WhtI"}}}, Colors::None},
    {"ink_outlines", "InkO", {{{"stroke_length", "StrL"}, {"dark", "DrkI"}, {"light", "LghI"}}}, Colors::None},
    {"spatter", "Spt ", {{{"spray_radius", "SprR"}, {"smoothness", "Smth"}, {nullptr, nullptr}}}, Colors::None},
    {"sprayed_strokes", "SprS", {{{"stroke_length", "StrL"}, {"spray_radius", "SprR"}, {nullptr, nullptr}}}, Colors::None},
    {"sumi_e", "Smie", {{{"stroke_width", "StrW"}, {"stroke_pressure", "StrP"}, {"contrast", "Cntr"}}}, Colors::None},
    {"diffuse_glow", "DfsG", {{{"graininess", "Grns"}, {"glow_amount", "GlwA"}, {"clear_amount", "ClrA"}}}, Colors::Background},
    {"glass", "Gls ", {{{"distortion", "Dstr"}, {"smoothness", "Smth"}, {"scaling", "Scln"}}}, Colors::None},
    {"ocean_ripple", "OcnR", {{{"ripple_size", "RplS"}, {"ripple_magnitude", "RplM"}, {nullptr, nullptr}}}, Colors::None},
    {"bas_relief", "BsRl", {{{"detail", "Dtl "}, {"smoothness", "Smth"}, {nullptr, nullptr}}}, Colors::Both},
    {"chalk_charcoal", "ChlC", {{{"charcoal_area", "ChrA"}, {"chalk_area", "ChlA"}, {"pressure", "Prs "}}}, Colors::Both},
    {"charcoal", "Chrc", {{{"thickness", "ChAm"}, {"detail", "Dtl "}, {"balance", "LgDr"}}}, Colors::Both},
    {"chrome", "Chrm", {{{"detail", "Dtl "}, {"smoothness", "Smth"}, {nullptr, nullptr}}}, Colors::None},
    {"conte_crayon", "CntC", {{{"foreground_level", "FrgL"}, {"background_level", "BckL"}, {nullptr, nullptr}}}, Colors::Both},
    {"graphic_pen", "GraP", {{{"stroke_length", "StrL"}, {"balance", "LgDr"}, {nullptr, nullptr}}}, Colors::Both},
    {"halftone_pattern", "HlfS", {{{"size", "HlSz"}, {"contrast", "Cntr"}, {nullptr, nullptr}}}, Colors::Both},
    {"note_paper", "NtPr", {{{"image_balance", "ImgB"}, {"graininess", "Grns"}, {"relief", "Rlf "}}}, Colors::Both},
    {"photocopy", "Phtc", {{{"detail", "Dtl "}, {"darkness", "Drkn"}, {nullptr, nullptr}}}, Colors::None},
    {"plaster", "Plst", {{{"image_balance", "ImgB"}, {"smoothness", "Smth"}, {nullptr, nullptr}}}, Colors::Both},
    {"reticulation", "Rtcl", {{{"density", "Dnst"}, {"foreground_level", "FrgL"}, {"background_level", "BckL"}}}, Colors::Both},
    {"stamp", "Stmp", {{{"light_dark_balance", "LgDr"}, {"smoothness", "Smth"}, {nullptr, nullptr}}}, Colors::Both},
    {"torn_edges", "TrnE", {{{"image_balance", "ImgB"}, {"smoothness", "Smth"}, {"contrast", "Cntr"}}}, Colors::Both},
    {"water_paper", "WtrP", {{{"fiber_length", "FbrL"}, {"brightness", "Brgh"}, {"contrast", "Cntr"}}}, Colors::None},
    {"craquelure", "Crql", {{{"crack_spacing", "CrcS"}, {"crack_depth", "CrcD"}, {"crack_brightness", "CrcB"}}}, Colors::None},
    {"grain", "Grn ", {{{"intensity", "Intn"}, {"contrast", "Cntr"}, {nullptr, nullptr}}}, Colors::None},
    {"mosaic_tiles", "MscT", {{{"tile_size", "TlSz"}, {"grout_width", "GrtW"}, {"lighten_grout", "LghG"}}}, Colors::None},
    {"patchwork", "Ptch", {{{"square_size", "SqrS"}, {"relief", "Rlf "}, {nullptr, nullptr}}}, Colors::None},
    {"stained_glass", "StnG", {{{"cell_size", "ClSz"}, {"border_thickness", "BrdT"}, {"light_intensity", "LghI"}}}, Colors::None},
    {"texturizer", "Txtz", {{{"scaling", "Scln"}, {"relief", "Rlf "}, {nullptr, nullptr}}}, Colors::None},
    {"glowing_edges", "GlwE", {{{"width", "EdgW"}, {"brightness", "Brgh"}, {"smoothness", "Smth"}}}, Colors::None},
};

const char *const kGalleryName = "Filter Gallery...";

struct Unmapped : std::runtime_error {
  using std::runtime_error::runtime_error;
};

std::string strip_nul(std::string s) {
  while (!s.empty() && s.back() == '\0') {
    s.pop_back();
  }
  return s;
}

const FilterMap *map_for_kind(const std::string &kind) {
  for (const FilterMap &m : kFilters) {
    if (kind == m.kind) {
      return &m;
    }
  }
  return nullptr;
}

const GalleryMap *gallery_for_kind(const std::string &kind) {
  for (const GalleryMap &g : kGallery) {
    if (kind == g.kind) {
      return &g;
    }
  }
  return nullptr;
}

Descriptor rgb_color(const std::array<int, 3> &c) {
  Descriptor d = desc_object("RGBC");
  d["Rd  "] = static_cast<double>(c[0]);
  d["Grn "] = static_cast<double>(c[1]);
  d["Bl  "] = static_cast<double>(c[2]);
  return d;
}

std::array<int, 3> color_arg(const Json &args, const char *key, std::array<int, 3> fallback) {
  if (!args.contains(key) || !args[key].is_array() || args[key].size() < 3) {
    return fallback;
  }
  std::array<int, 3> c{};
  for (std::size_t i = 0; i < 3; ++i) {
    c[i] = static_cast<int>(std::lround(args[key][i].get<double>()));
  }
  return c;
}

std::optional<std::array<int, 3>> color_of(const Descriptor &item, const char *key) {
  if (!item.contains(key) || !item[key].is_object() || item[key].value("_class", std::string()) != "RGBC") {
    return std::nullopt;
  }
  const Descriptor &c = item[key];
  std::array<int, 3> out{};
  const char *keys[3] = {"Rd  ", "Grn ", "Bl  "};
  for (std::size_t i = 0; i < 3; ++i) {
    const double v = desc_number(c, keys[i], -1.0);
    if (!(v >= 0.0 && v <= 255.5)) {
      return std::nullopt;
    }
    out[i] = static_cast<int>(std::lround(v));
  }
  return out;
}

Json color_json(const std::array<int, 3> &c) { return Json::array({c[0], c[1], c[2]}); }

double number_arg(const Json &args, const char *key, double fallback) {
  if (!args.contains(key) || !args[key].is_number()) {
    return fallback;
  }
  return args[key].get<double>();
}

Descriptor put_param(const Param &p, const Json &args) {
  switch (p.kind) {
  case Kind::Unit:
    return desc_unit(p.unit, number_arg(args, p.arg, p.fallback) * p.scale);
  case Kind::Long:
    return static_cast<std::int32_t>(std::lround(number_arg(args, p.arg, p.fallback) * p.scale));
  case Kind::Double:
    return number_arg(args, p.arg, p.fallback) * p.scale;
  case Kind::Bool:
    return p.arg && args.contains(p.arg) && args[p.arg].is_boolean() && args[p.arg].get<bool>();
  case Kind::Seed: {
    const double seed = p.arg ? number_arg(args, p.arg, 0.0) : 0.0;
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(std::llround(seed)));
  }
  case Kind::Enum: {
    std::string ours;
    if (p.arg && p.integer) {
      ours = std::to_string(std::lround(number_arg(args, p.arg, 16.0)));
    } else if (p.arg && args.contains(p.arg) && args[p.arg].is_string()) {
      ours = args[p.arg].get<std::string>();
    } else {
      ours = p.choices[0].ours;
    }
    for (std::size_t i = 0; i < p.count; ++i) {
      if (ours == p.choices[i].ours) {
        return desc_enum(p.unit, p.choices[i].ps);
      }
    }
    if (!p.arg || !args.contains(p.arg)) {
      return desc_enum(p.unit, p.choices[0].ps);
    }
    throw Unmapped(std::string(p.arg) + " " + ours + " has no Photoshop setting");
  }
  }
  return Descriptor();
}

void get_param(const Param &p, const Descriptor &fltr, Json &args) {
  const bool present = fltr.contains(p.key);
  switch (p.kind) {
  case Kind::Unit:
  case Kind::Long:
  case Kind::Double: {
    if (!present) {
      return;
    }
    const double v = desc_number(fltr, p.key, p.fallback * p.scale) / p.scale;
    if (p.integer) {
      args[p.arg] = static_cast<std::int64_t>(std::llround(v));
    } else {
      args[p.arg] = v;
    }
    return;
  }
  case Kind::Bool:
    if (present && p.arg) {
      args[p.arg] = desc_bool(fltr, p.key, false);
    }
    return;
  case Kind::Seed:
    if (present && p.arg) {
      args[p.arg] = static_cast<std::int64_t>(static_cast<std::uint32_t>(fltr[p.key].get<std::int32_t>()));
    }
    return;
  case Kind::Enum: {
    if (!present) {
      return;
    }
    const std::string v = desc_enum_value(fltr, p.key);
    for (std::size_t i = 0; i < p.count; ++i) {
      if (v == p.choices[i].ps) {
        if (!p.arg) {
          return;
        }
        if (p.integer) {
          args[p.arg] = std::stoll(p.choices[i].ours);
        } else {
          args[p.arg] = p.choices[i].ours;
        }
        return;
      }
    }
    throw Unmapped(std::string(p.key) + " " + v + " is not supported");
  }
  }
}

Descriptor custom_fltr(const Json &args) {
  Descriptor d = desc_object("Cstm");
  d["Scl "] = static_cast<std::int32_t>(std::lround(number_arg(args, "scale", 1.0)));
  d["Ofst"] = static_cast<std::int32_t>(std::lround(number_arg(args, "offset", 0.0)));
  Descriptor m = Descriptor::array();
  if (args.contains("kernel") && args["kernel"].is_array()) {
    for (const Json &v : args["kernel"]) {
      m.push_back(static_cast<std::int32_t>(std::lround(v.get<double>())));
    }
  }
  d["Mtrx"] = m;
  return d;
}

Json custom_args(const Descriptor &fltr) {
  Json args{{"kind", "custom"}};
  args["scale"] = static_cast<std::int64_t>(desc_number(fltr, "Scl ", 1.0));
  args["offset"] = static_cast<std::int64_t>(desc_number(fltr, "Ofst", 0.0));
  Json kernel = Json::array();
  if (fltr.contains("Mtrx") && fltr["Mtrx"].is_array()) {
    for (const Descriptor &v : fltr["Mtrx"]) {
      kernel.push_back(v.is_number() ? v.get<std::int64_t>() : 0);
    }
  }
  args["kernel"] = kernel;
  return args;
}

Descriptor wave_fltr(const Json &args) {
  const auto wavelength = static_cast<std::int32_t>(std::lround(number_arg(args, "wavelength", 40.0)));
  const auto amplitude = static_cast<std::int32_t>(std::lround(number_arg(args, "amplitude", 10.0)));
  Descriptor d = desc_object("Wave");
  const Param type{"type", "Wvtp", Kind::Enum, "Wvtp", 0, 0, kWaveType, size_of(kWaveType)};
  d["Wvtp"] = put_param(type, args);
  d["NmbG"] = 1;
  d["WLMn"] = wavelength;
  d["WLMx"] = wavelength;
  d["AmMn"] = amplitude;
  d["AmMx"] = amplitude;
  d["SclH"] = 100;
  d["SclV"] = 100;
  d["UndA"] = desc_enum("UndA", "RptE");
  d["RndS"] = 0;
  return d;
}

Json wave_args(const Descriptor &fltr) {
  const double lo = desc_number(fltr, "WLMn", 40.0);
  const double amp = desc_number(fltr, "AmMn", 10.0);
  if (desc_number(fltr, "NmbG", 1.0) != 1.0 || desc_number(fltr, "WLMx", lo) != lo ||
      desc_number(fltr, "AmMx", amp) != amp || desc_number(fltr, "SclH", 100.0) != 100.0 ||
      desc_number(fltr, "SclV", 100.0) != 100.0) {
    throw Unmapped("only one generator with one wavelength and amplitude is supported");
  }
  Json args{{"kind", "wave"}};
  args["wavelength"] = static_cast<std::int64_t>(lo);
  args["amplitude"] = static_cast<std::int64_t>(amp);
  const Param type{"type", "Wvtp", Kind::Enum, "Wvtp", 0, 0, kWaveType, size_of(kWaveType)};
  get_param(type, fltr, args);
  return args;
}

Descriptor gallery_fltr(const GalleryMap &g, const Json &args) {
  Descriptor effect = desc_object("GEfc");
  effect["GEfk"] = desc_enum("GEft", g.effect);
  for (const GalleryKey &k : g.keys) {
    if (k.arg && args.contains(k.arg) && args[k.arg].is_number()) {
      effect[k.key] = static_cast<std::int32_t>(std::lround(args[k.arg].get<double>()));
    }
  }
  Descriptor d = desc_object("GEfc");
  d["GEfs"] = Descriptor::array({effect});
  return d;
}

Json gallery_args(const Descriptor &fltr) {
  if (!fltr.contains("GEfs") || !fltr["GEfs"].is_array() || fltr["GEfs"].size() != 1) {
    throw Unmapped("only a Filter Gallery with one effect is supported");
  }
  const Descriptor &effect = fltr["GEfs"][0];
  const std::string id = desc_enum_value(effect, "GEfk");
  for (const GalleryMap &g : kGallery) {
    if (id == g.effect) {
      Json args{{"kind", g.kind}};
      for (const GalleryKey &k : g.keys) {
        if (k.arg && effect.contains(k.key) && effect[k.key].is_number()) {
          args[k.arg] = effect[k.key].get<double>();
        }
      }
      return args;
    }
  }
  throw Unmapped("Filter Gallery effect " + id + " is not supported");
}

struct Mapped {
  Descriptor fltr;
  bool has_fltr = false;
  std::int32_t id = 0;
  std::string name;
  Colors colors = Colors::None;
};

Mapped map_filter(const Json &args) {
  const std::string kind = args.value("kind", std::string());
  Mapped out;
  if (const GalleryMap *g = gallery_for_kind(kind)) {
    out.fltr = gallery_fltr(*g, args);
    out.has_fltr = true;
    out.id = kGalleryId;
    out.name = kGalleryName;
    out.colors = g->colors;
    return out;
  }
  const FilterMap *m = map_for_kind(kind);
  if (!m) {
    throw Unmapped("it has no Photoshop counterpart");
  }
  out.id = m->id;
  out.name = m->name;
  out.colors = m->colors;
  if (!m->cls) {
    return out;
  }
  out.has_fltr = true;
  if (m->special == Special::Custom) {
    out.fltr = custom_fltr(args);
    return out;
  }
  if (m->special == Special::Wave) {
    out.fltr = wave_fltr(args);
    return out;
  }
  out.fltr = desc_object(m->cls);
  for (std::size_t i = 0; i < m->count; ++i) {
    out.fltr[m->params[i].key] = put_param(m->params[i], args);
  }
  if (m->special == Special::Tiles) {
    out.fltr["FlCl"] = desc_enum("FlCl", "FlBc");
    out.fltr["FlRs"] = 0;
    out.colors = Colors::Background;
  }
  if (kind == "radial_blur" &&
      (number_arg(args, "center_x", 0.5) != 0.5 || number_arg(args, "center_y", 0.5) != 0.5)) {
    throw Unmapped("an off-centre Radial Blur has no Photoshop setting");
  }
  return out;
}

Json unmap_filter(const Descriptor &item) {
  const std::int32_t id = item.contains("filterID") && item["filterID"].is_number_integer()
                              ? item["filterID"].get<std::int32_t>()
                              : 0;
  const bool has_fltr = item.contains("Fltr") && item["Fltr"].is_object();
  const std::string cls = has_fltr ? item["Fltr"].value("_class", std::string()) : std::string();
  if (has_fltr && cls == "GEfc") {
    Json args = gallery_args(item["Fltr"]);
    const GalleryMap *g = gallery_for_kind(args["kind"].get<std::string>());
    if (g->colors != Colors::None) {
      const std::optional<std::array<int, 3>> bg = color_of(item, "BckC");
      if (bg) {
        args["background"] = color_json(*bg);
      }
    }
    if (g->colors == Colors::Both) {
      const std::optional<std::array<int, 3>> fg = color_of(item, "FrgC");
      if (fg) {
        args["foreground"] = color_json(*fg);
      }
    }
    return args;
  }
  for (const FilterMap &m : kFilters) {
    const bool match = m.cls ? (has_fltr && cls == m.cls) : (!has_fltr && id == m.id);
    if (!match) {
      continue;
    }
    if (m.special == Special::Custom) {
      return custom_args(item["Fltr"]);
    }
    if (m.special == Special::Wave) {
      return wave_args(item["Fltr"]);
    }
    Json args{{"kind", m.kind}};
    for (std::size_t i = 0; i < m.count; ++i) {
      get_param(m.params[i], item["Fltr"], args);
    }
    Colors colors = m.colors;
    if (m.special == Special::Tiles) {
      const std::string fill = desc_enum_value(item["Fltr"], "FlCl");
      if (fill == "FlBc") {
        colors = Colors::Background;
      } else if (fill == "FlFr") {
        const std::optional<std::array<int, 3>> fg = color_of(item, "FrgC");
        if (!fg) {
          throw Unmapped("its foreground color is not RGB");
        }
        args["background"] = color_json(*fg);
      } else {
        throw Unmapped("Tiles filled with " + fill + " are not supported");
      }
    }
    if (colors == Colors::Both) {
      const std::optional<std::array<int, 3>> fg = color_of(item, "FrgC");
      if (!fg) {
        throw Unmapped("its foreground color is not RGB");
      }
      args["foreground"] = color_json(*fg);
    }
    if (colors != Colors::None) {
      const std::optional<std::array<int, 3>> bg = color_of(item, "BckC");
      if (!bg) {
        throw Unmapped("its background color is not RGB");
      }
      args["background"] = color_json(*bg);
    }
    return args;
  }
  throw Unmapped("it is not supported");
}

Descriptor filter_item(const SmartFilter &f, const Json &args) {
  const Mapped m = map_filter(args);
  Descriptor item = desc_object("filterFX");
  item["Nm  "] = m.name;
  Descriptor blend = desc_object("blendOptions");
  blend["Opct"] = desc_unit("#Prc", f.opacity * 100.0);
  blend["Md  "] = desc_enum("BlnM", psd_blend_enum(f.blend));
  item["blendOptions"] = std::move(blend);
  item["enab"] = f.enabled;
  item["hasoptions"] = m.has_fltr;
  item["FrgC"] = rgb_color(color_arg(args, args.contains("foreground") ? "foreground" : "color", {0, 0, 0}));
  item["BckC"] = rgb_color(color_arg(args, "background", {255, 255, 255}));
  if (m.has_fltr) {
    item["Fltr"] = m.fltr;
  }
  item["filterID"] = m.id;
  item["dopameArgs"] = args.dump();
  return item;
}

std::vector<std::uint8_t> bytes_of(const std::string &hex) {
  std::vector<std::uint8_t> out;
  out.reserve(hex.size() / 2);
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
  }
  return out;
}

Descriptor kept_item(const Json &args, bool enabled) {
  const std::vector<std::uint8_t> bytes = bytes_of(args.value("descriptor", std::string()));
  Descriptor item;
  std::size_t pos = 0;
  std::string error;
  if (!read_descriptor(bytes.data(), bytes.size(), pos, item, error)) {
    throw Unmapped("its kept Photoshop data could not be read");
  }
  item["enab"] = enabled;
  return item;
}

bool same_key(const Descriptor &a, const Descriptor &b, const char *key) {
  const bool in_a = a.contains(key);
  return in_a == b.contains(key) && (!in_a || a[key] == b[key]);
}

std::optional<Json> own_args(const Descriptor &item) {
  if (!item.contains("dopameArgs") || !item["dopameArgs"].is_string()) {
    return std::nullopt;
  }
  Json args = Json::parse(strip_nul(item["dopameArgs"].get<std::string>()), nullptr, false);
  if (!args.is_object() || !args.contains("kind") || !args["kind"].is_string()) {
    return std::nullopt;
  }
  try {
    const Descriptor again = filter_item(SmartFilter(), args);
    if (!same_key(again, item, "Fltr") || !same_key(again, item, "filterID")) {
      return std::nullopt;
    }
  } catch (const Unmapped &) {
    return std::nullopt;
  }
  return args;
}

}

PsdFilterStack filters_from_psd(const Descriptor &style) {
  PsdFilterStack out;
  const bool stack_on = desc_bool(style, "enab", true);
  out.mask_enabled = desc_bool(style, "filterMaskEnable", true);
  out.mask_linked = desc_bool(style, "filterMaskLinked", false);
  if (!style.contains("filterFXList") || !style["filterFXList"].is_array()) {
    return out;
  }
  for (const Descriptor &item : style["filterFXList"]) {
    if (!item.is_object()) {
      continue;
    }
    const std::string name = strip_nul(item.value("Nm  ", std::string()));
    std::string why;
    std::optional<Json> args = own_args(item);
    if (!args) {
      try {
        args = unmap_filter(item);
      } catch (const Unmapped &e) {
        why = e.what();
      } catch (const std::out_of_range &) {
        why = "its settings could not be read";
      }
    }
    std::optional<FilterParams> params;
    if (args) {
      try {
        params = parse_filter_params(*args);
      } catch (const Error &e) {
        why = std::string("its settings are out of range (") + e.what() + ")";
        args.reset();
      }
    }
    SmartFilter f;
    if (args && params) {
      f = make_smart_filter(std::move(*params), std::move(*args), stack_on && desc_bool(item, "enab", true));
    } else {
      std::vector<std::uint8_t> bytes;
      write_descriptor(bytes, item);
      const std::string cls =
          item.contains("Fltr") && item["Fltr"].is_object() ? item["Fltr"].value("_class", std::string()) : "";
      Json kept{{"kind", "psd_kept"},
                {"name", name.empty() ? cls : name},
                {"class", cls},
                {"enabled", desc_bool(item, "enab", true)},
                {"descriptor", to_hex(bytes.data(), bytes.size())}};
      f = make_smart_filter(Parsed<FilterParams>::from([&]() -> FilterParams { throw Unmapped(why); }),
                            std::move(kept), false);
      out.notes.push_back("smart filter '" + (name.empty() ? cls : name) + "' kept but not applied (" + why + ")");
    }
    if (item.contains("blendOptions") && item["blendOptions"].is_object()) {
      const Descriptor &blend = item["blendOptions"];
      f.opacity = std::clamp(desc_number(blend, "Opct", 100.0) / 100.0, 0.0, 1.0);
      BlendMode mode = BlendMode::Normal;
      if (psd_blend_from_enum(desc_enum_value(blend, "Md  "), mode)) {
        f.blend = mode;
      }
    }
    out.filters.push_back(std::move(f));
  }
  return out;
}

Descriptor filters_to_psd(const SmartObject &smart, std::vector<std::string> &notes) {
  Descriptor list = Descriptor::array();
  for (const SmartFilter &f : smart.filters) {
    const Json &args = f.args ? f.args->json : Json::object();
    const std::string kind = args.value("kind", std::string());
    try {
      list.push_back(kind == "psd_kept" ? kept_item(args, f.enabled) : filter_item(f, args));
    } catch (const Unmapped &e) {
      notes.push_back("smart filter " + kind + " saved only in the pixels (" + e.what() + ")");
    }
  }
  if (list.empty()) {
    return Descriptor();
  }
  Descriptor style = desc_object("filterFXStyle");
  style["enab"] = true;
  style["validAtPosition"] = true;
  style["filterMaskEnable"] = smart.mask ? smart.mask->enabled : false;
  style["filterMaskLinked"] = smart.mask ? smart.mask->linked : false;
  style["filterMaskExtendWithWhite"] = true;
  style["filterFXList"] = std::move(list);
  return style;
}

}
