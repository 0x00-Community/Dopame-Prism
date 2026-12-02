#pragma once

#include "editor/base/geometry.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <variant>
#include <vector>

namespace editor {

enum class FilterKind : std::uint8_t {
  GaussianBlur,
  UnsharpMask,
  AddNoise,
  BoxBlur,
  MotionBlur,
  HighPass,
  Minimum,
  Maximum,
  Emboss,
  FindEdges,
  Twirl,
  Pinch,
  Spherize,
  Polar,
  Ripple,
  Clouds,
  DifferenceClouds,
  Mosaic,
  Solarize,
  Wave,
  ZigZag,
  Crystallize,
  Pointillize,
  Blur,
  BlurMore,
  Sharpen,
  SharpenMore,
  Average,
  Median,
  Diffuse,
  Wind,
  Offset,
  DustScratches,
  TraceContour,
  Tiles,
  Custom,
  Fibers,
  Despeckle,
  HsbHsl,
  SurfaceBlur,
  ShadowsHighlights,
  LensFlare,
  TiltShift,
  IrisBlur,
  FieldBlur,
  CameraRaw,
  SmartSharpen,
  ReduceNoise,
  ColorHalftone,
  OilPaint,
  HdrToning,
  LensCorrection,
  Cutout,
  PosterEdges,
  GlowingEdges,
  Photocopy,
  Grain,
  InkOutlines,
  RadialBlur,
  Facet,
  Fragment,
  Mezzotint,
  SmartBlur,
  Glass,
  OceanRipple,
  DiffuseGlow,
  ColorLookup,
  Stamp,
  TornEdges,
  Reticulation,
  NotePaper,
  FilmGrain,
  DryBrush,
  PlasticWrap,
  Watercolor,
  AccentedEdges,
  DarkStrokes,
  Spatter,
  Crosshatch,
  StainedGlass,
  Craquelure,
  MosaicTiles,
  Patchwork,
  Charcoal,
  ChalkCharcoal,
  BasRelief,
  Chrome,
  PaintDaubs,
  PaletteKnife,
  Sponge,
  NeonGlow,
  GraphicPen,
  HalftonePattern,
  Plaster,
  WaterPaper,
  ConteCrayon,
  AngledStrokes,
  SprayedStrokes,
  SumiE,
  ColoredPencil,
  Fresco,
  RoughPastels,
  SmudgeStick,
  Underpainting,
  Texturizer,
  LensBlur,
  SharpenEdges,
  DeInterlace,
  NtscColors,
  Shear,
  LightingEffects,
  Displace,
  ShapeBlur,
  Extrude,
  Tree,
  PictureFrame,
  Flame
};


enum class FlameStyle : std::uint8_t { Along, Multiple, Directed, Candle };

struct FlameParams {
  FlameStyle style = FlameStyle::Multiple;
  std::uint32_t seed = 1;
  double length = 120.0;
  double width = 40.0;
  double interval = 40.0;
  double turbulence = 50.0;
  double angle = -90.0;
  bool custom = false;
  std::array<std::uint8_t, 3> color{{255, 120, 20}};
  std::vector<std::vector<double>> path;
};

enum class FrameStyle : std::uint8_t { Bevel, Vine, Flowers, Dots };

struct FrameParams {
  FrameStyle style = FrameStyle::Vine;
  std::uint32_t seed = 1;
  double margin = 4.0;
  double size = 100.0;
  double density = 50.0;
  std::array<std::uint8_t, 3> color{{70, 110, 40}};
  std::array<std::uint8_t, 3> accent{{230, 90, 120}};
};

enum class TreeKind : std::uint8_t { Oak, Maple, Birch, Pine, Cherry, Bare };

struct TreeParams {
  TreeKind kind = TreeKind::Oak;
  std::uint32_t seed = 1;
  double light = 45.0;
  double leaves = 70.0;
  double leaf_size = 100.0;
  double height = 100.0;
  double thickness = 100.0;
};

enum class LightType : std::uint8_t { Spot, Point, Infinite };

struct LightingParams {
  LightType type = LightType::Spot;
  double x = 0.5;
  double y = 0.5;
  double angle = -45.0;
  double radius = 0.35;
  double intensity = 35.0;
  double hotspot = 50.0;
  double exposure = 0.0;
  double gloss = 0.0;
  double metallic = 0.0;
  double ambience = 8.0;
  double height = 1.0;
  int texture = -1;
  std::array<std::uint8_t, 3> color{255, 255, 255};
  std::array<std::uint8_t, 3> colorize{255, 255, 255};
};

struct ExtrudeParams {
  bool pyramids = false;
  int size = 30;
  int depth = 30;
  bool level = false;
  bool solid = false;
  bool mask_incomplete = false;
  std::uint32_t seed = 0;
};

struct RadiusParams {
  double radius = 1.0;
};

struct UnsharpMaskParams {
  double radius = 1.0;
  double amount = 1.0;
  int threshold = 0;
};

struct MotionBlurParams {
  double angle = 0.0;
  int distance = 10;
};

struct SurfaceBlurParams {
  double radius = 1.0;
  int threshold = 0;
};

struct SmartBlurParams {
  double radius = 3.0;
  double threshold = 25.0;
  int quality = 2;
  int mode = 0;
};

struct TiltShiftParams {
  double x = 0.0;
  double y = 0.0;
  double angle = 0.0;
  double focus = 100.0;
  double transition = 100.0;
  double blur = 1.0;
};

struct IrisBlurParams {
  double x = 0.0;
  double y = 0.0;
  double angle = 0.0;
  double radius_x = 100.0;
  double radius_y = 100.0;
  double focus = 100.0;
  double blur = 1.0;
};

struct FieldBlurParams {
  std::vector<std::array<double, 3>> pins;
  double blur = 0.0;
};

struct LensBlurParams {
  double radius = 15.0;
  double blades = 6.0;
  double curvature = 0.0;
  double rotation = 0.0;
  double brightness = 0.0;
  double threshold = 255.0;
  double noise = 0.0;
  double focal = 0.0;
  bool invert = false;
  int depth = 0;
  std::shared_ptr<const std::vector<std::uint8_t>> depth_map;
};

struct RadialBlurParams {
  double amount = 10.0;
  bool zoom = false;
  int quality = 1;
  double center_x = 0.5;
  double center_y = 0.5;
};

struct ShapeBlurParams {
  int radius = 1;
  std::vector<std::array<int, 3>> runs;
  int area = 0;
};

struct SmartSharpenParams {
  double amount = 1.0;
  double radius = 1.0;
  int reduce_noise = 0;
  int remove = 0;
  double angle = 0.0;
};

struct AddNoiseParams {
  double amount = 1.0;
  bool gaussian = false;
  bool monochromatic = false;
  std::uint32_t seed = 0;
};

struct MedianParams {
  double radius = 1.0;
  int threshold = 0;
};

struct ReduceNoiseParams {
  double strength = 1.0;
  int preserve = 0;
  int color = 1;
  int sharpen = 0;
};

struct DistortParams {
  IRect box;
  double angle = 0.0;
  double amount = 1.0;
  int wavelength = 10;
  double amplitude = 1.0;
  int ridges = 10;
  int polar_mode = 0;
  int wave_type = 0;
  int zigzag_style = 0;
};

struct ShearParams {
  std::vector<std::array<double, 2>> curve;
  bool wrap = true;
};

struct DisplaceParams {
  double horizontal = 10.0;
  double vertical = 10.0;
  bool tile = false;
  bool wrap = true;
  std::shared_ptr<const std::vector<std::uint8_t>> map;
  int map_w = 0;
  int map_h = 0;
};

struct LensCorrectionParams {
  double distortion = 0.0;
  double red_cyan = 0.0;
  double blue_yellow = 0.0;
  double vignette = 0.0;
  double midpoint = 50.0;
  double scale = 100.0;
  double angle = 0.0;
};

struct OffsetParams {
  int horizontal = 10;
  int vertical = 0;
  int undefined = 0;
};

struct EmbossParams {
  double angle = 0.0;
  int height = 10;
  double amount = 1.0;
};

struct WindParams {
  int length = 10;
  int direction = 1;
};

struct TraceContourParams {
  int level = 0;
  bool upper = false;
};

struct TilesParams {
  int size = 10;
  double max_offset = 1.0;
  std::array<std::uint8_t, 3> background{255, 255, 255};
  int count = 1;
};

struct MosaicParams {
  int cell = 10;
};

struct CrystallizeParams {
  int cell = 10;
  std::array<std::uint8_t, 3> background{255, 255, 255};
};

struct MezzotintParams {
  int type = 0;
  std::uint32_t seed = 0;
};

struct ColorHalftoneParams {
  double radius = 1.0;
  std::array<double, 4> angles{108.0, 162.0, 90.0, 45.0};
};

struct CloudsParams {
  std::uint32_t seed = 0;
  std::array<std::uint8_t, 3> foreground{0, 0, 0};
  std::array<std::uint8_t, 3> background{255, 255, 255};
};

struct FibersParams {
  int variance = 10;
  int strength = 0;
  std::uint32_t seed = 0;
  std::array<std::uint8_t, 3> foreground{0, 0, 0};
  std::array<std::uint8_t, 3> background{255, 255, 255};
};

struct LensFlareParams {
  double brightness = 1.0;
  int lens = 0;
  double x = 0.0;
  double y = 0.0;
};

struct GalleryParams {
  std::array<double, 3> sliders{4.0, 4.0, 2.0};
  std::array<std::uint8_t, 3> foreground{0, 0, 0};
  std::array<std::uint8_t, 3> background{255, 255, 255};
};

struct OilPaintParams {
  double stylization = 2.5;
  double cleanliness = 5.0;
  double shine = 1.0;
  double angle = 0.0;
};

struct HdrToningParams {
  double radius = 16.0;
  double strength = 0.52;
  double gamma = 1.0;
  double exposure = 0.0;
  double detail = 30.0;
  double shadow = 0.0;
  double highlight = 0.0;
  double vibrance = 0.0;
  double saturation = 0.0;
};

struct CameraRawParams {
  double temperature = 0.0;
  double tint = 0.0;
  double exposure = 0.0;
  double contrast = 0.0;
  double highlights = 0.0;
  double shadows = 0.0;
  double whites = 0.0;
  double blacks = 0.0;
  double clarity = 0.0;
  double vibrance = 0.0;
  double saturation = 0.0;
};

struct ShadowsHighlightsParams {
  double shadow_amount = 0.35;
  double shadow_tone = 0.5;
  double shadow_radius = 30.0;
  double highlight_amount = 0.0;
  double highlight_tone = 0.5;
  double highlight_radius = 30.0;
};

struct ColorLookupParams {
  int size = 0;
  std::vector<float> table;
  std::array<float, 6> domain{0, 0, 0, 1, 1, 1};
};

struct CustomParams {
  std::array<int, 25> kernel{};
  int scale = 1;
  int offset = 0;
};

struct HsbHslParams {
  bool hsl = false;
};

struct DeInterlaceParams {
  bool odd_field = true;
  bool interpolate = true;
};

using FilterArgs =
    std::variant<std::monostate, RadiusParams, UnsharpMaskParams, MotionBlurParams, SurfaceBlurParams, SmartBlurParams,
                 TiltShiftParams, IrisBlurParams, FieldBlurParams, LensBlurParams, RadialBlurParams, ShapeBlurParams,
                 SmartSharpenParams, AddNoiseParams, MedianParams, ReduceNoiseParams, DistortParams, ShearParams,
                 DisplaceParams, LensCorrectionParams, OffsetParams, EmbossParams, WindParams, TraceContourParams,
                 TilesParams, ExtrudeParams, MosaicParams, CrystallizeParams, MezzotintParams, ColorHalftoneParams,
                 CloudsParams, FibersParams, LensFlareParams, LightingParams, TreeParams, FrameParams, FlameParams,
                 GalleryParams, OilPaintParams, HdrToningParams, CameraRawParams, ShadowsHighlightsParams,
                 ColorLookupParams, CustomParams, HsbHslParams, DeInterlaceParams>;

struct FilterParams {
  FilterParams() = default;
  FilterParams(FilterKind k, FilterArgs a) : kind(k), args(std::move(a)) {}
  template <typename T> const T &as() const { return std::get<T>(args); }
  template <typename T> T &as() { return std::get<T>(args); }
  FilterKind kind = FilterKind::GaussianBlur;
  FilterArgs args = RadiusParams{};
};

}
