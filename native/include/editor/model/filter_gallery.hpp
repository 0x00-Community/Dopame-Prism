#pragma once

#include "editor/model/filter_kind.hpp"

#include <array>
#include <cstdint>
#include <variant>

namespace editor {
namespace gallery {

struct Cutout {
  static constexpr FilterKind kKind = FilterKind::Cutout;
  double levels = 4.0;
  double simplicity = 4.0;
  double fidelity = 2.0;
  template <typename F> void each(F &&f) {
    f("levels", levels, 2.0, 8.0);
    f("simplicity", simplicity, 0.0, 10.0);
    f("fidelity", fidelity, 1.0, 3.0);
  }
};

struct PosterEdges {
  static constexpr FilterKind kKind = FilterKind::PosterEdges;
  double thickness = 2.0;
  double intensity = 1.0;
  double posterization = 2.0;
  template <typename F> void each(F &&f) {
    f("thickness", thickness, 0.0, 10.0);
    f("intensity", intensity, 0.0, 10.0);
    f("posterization", posterization, 0.0, 6.0);
  }
};

struct GlowingEdges {
  static constexpr FilterKind kKind = FilterKind::GlowingEdges;
  double width = 2.0;
  double brightness = 6.0;
  double smoothness = 5.0;
  template <typename F> void each(F &&f) {
    f("width", width, 1.0, 14.0);
    f("brightness", brightness, 0.0, 20.0);
    f("smoothness", smoothness, 1.0, 15.0);
  }
};

struct Photocopy {
  static constexpr FilterKind kKind = FilterKind::Photocopy;
  double detail = 7.0;
  double darkness = 8.0;
  template <typename F> void each(F &&f) {
    f("detail", detail, 1.0, 24.0);
    f("darkness", darkness, 1.0, 50.0);
  }
};

struct Grain {
  static constexpr FilterKind kKind = FilterKind::Grain;
  double intensity = 40.0;
  double contrast = 50.0;
  template <typename F> void each(F &&f) {
    f("intensity", intensity, 0.0, 100.0);
    f("contrast", contrast, 0.0, 100.0);
  }
};

struct InkOutlines {
  static constexpr FilterKind kKind = FilterKind::InkOutlines;
  double stroke_length = 4.0;
  double dark = 20.0;
  double light = 10.0;
  template <typename F> void each(F &&f) {
    f("stroke_length", stroke_length, 1.0, 50.0);
    f("dark", dark, 0.0, 50.0);
    f("light", light, 0.0, 50.0);
  }
};

struct Glass {
  static constexpr FilterKind kKind = FilterKind::Glass;
  double distortion = 5.0;
  double smoothness = 3.0;
  double scaling = 100.0;
  template <typename F> void each(F &&f) {
    f("distortion", distortion, 0.0, 20.0);
    f("smoothness", smoothness, 1.0, 15.0);
    f("scaling", scaling, 50.0, 200.0);
  }
};

struct OceanRipple {
  static constexpr FilterKind kKind = FilterKind::OceanRipple;
  double ripple_size = 9.0;
  double ripple_magnitude = 9.0;
  template <typename F> void each(F &&f) {
    f("ripple_size", ripple_size, 1.0, 15.0);
    f("ripple_magnitude", ripple_magnitude, 0.0, 20.0);
  }
};

struct DiffuseGlow {
  static constexpr FilterKind kKind = FilterKind::DiffuseGlow;
  double graininess = 6.0;
  double glow_amount = 10.0;
  double clear_amount = 15.0;
  template <typename F> void each(F &&f) {
    f("graininess", graininess, 0.0, 10.0);
    f("glow_amount", glow_amount, 0.0, 20.0);
    f("clear_amount", clear_amount, 0.0, 20.0);
  }
};

struct Stamp {
  static constexpr FilterKind kKind = FilterKind::Stamp;
  double light_dark_balance = 25.0;
  double smoothness = 5.0;
  template <typename F> void each(F &&f) {
    f("light_dark_balance", light_dark_balance, 0.0, 50.0);
    f("smoothness", smoothness, 1.0, 50.0);
  }
};

struct TornEdges {
  static constexpr FilterKind kKind = FilterKind::TornEdges;
  double image_balance = 25.0;
  double smoothness = 11.0;
  double contrast = 17.0;
  template <typename F> void each(F &&f) {
    f("image_balance", image_balance, 0.0, 50.0);
    f("smoothness", smoothness, 1.0, 15.0);
    f("contrast", contrast, 1.0, 25.0);
  }
};

struct Reticulation {
  static constexpr FilterKind kKind = FilterKind::Reticulation;
  double density = 12.0;
  double foreground_level = 40.0;
  double background_level = 5.0;
  template <typename F> void each(F &&f) {
    f("density", density, 0.0, 50.0);
    f("foreground_level", foreground_level, 0.0, 50.0);
    f("background_level", background_level, 0.0, 50.0);
  }
};

struct NotePaper {
  static constexpr FilterKind kKind = FilterKind::NotePaper;
  double image_balance = 25.0;
  double graininess = 10.0;
  double relief = 11.0;
  template <typename F> void each(F &&f) {
    f("image_balance", image_balance, 0.0, 50.0);
    f("graininess", graininess, 0.0, 20.0);
    f("relief", relief, 0.0, 25.0);
  }
};

struct FilmGrain {
  static constexpr FilterKind kKind = FilterKind::FilmGrain;
  double grain = 4.0;
  double highlight_area = 0.0;
  double intensity = 10.0;
  template <typename F> void each(F &&f) {
    f("grain", grain, 0.0, 20.0);
    f("highlight_area", highlight_area, 0.0, 20.0);
    f("intensity", intensity, 0.0, 10.0);
  }
};

struct DryBrush {
  static constexpr FilterKind kKind = FilterKind::DryBrush;
  double brush_size = 2.0;
  double brush_detail = 8.0;
  double texture = 1.0;
  template <typename F> void each(F &&f) {
    f("brush_size", brush_size, 0.0, 10.0);
    f("brush_detail", brush_detail, 0.0, 10.0);
    f("texture", texture, 1.0, 3.0);
  }
};

struct PlasticWrap {
  static constexpr FilterKind kKind = FilterKind::PlasticWrap;
  double highlight_strength = 15.0;
  double detail = 9.0;
  double smoothness = 7.0;
  template <typename F> void each(F &&f) {
    f("highlight_strength", highlight_strength, 0.0, 20.0);
    f("detail", detail, 1.0, 15.0);
    f("smoothness", smoothness, 1.0, 15.0);
  }
};

struct Watercolor {
  static constexpr FilterKind kKind = FilterKind::Watercolor;
  double brush_detail = 9.0;
  double shadow_intensity = 1.0;
  double texture = 1.0;
  template <typename F> void each(F &&f) {
    f("brush_detail", brush_detail, 1.0, 14.0);
    f("shadow_intensity", shadow_intensity, 0.0, 10.0);
    f("texture", texture, 1.0, 3.0);
  }
};

struct AccentedEdges {
  static constexpr FilterKind kKind = FilterKind::AccentedEdges;
  double edge_width = 2.0;
  double edge_brightness = 38.0;
  double smoothness = 5.0;
  template <typename F> void each(F &&f) {
    f("edge_width", edge_width, 1.0, 14.0);
    f("edge_brightness", edge_brightness, 0.0, 50.0);
    f("smoothness", smoothness, 1.0, 15.0);
  }
};

struct DarkStrokes {
  static constexpr FilterKind kKind = FilterKind::DarkStrokes;
  double balance = 5.0;
  double black_intensity = 6.0;
  double white_intensity = 2.0;
  template <typename F> void each(F &&f) {
    f("balance", balance, 0.0, 10.0);
    f("black_intensity", black_intensity, 0.0, 10.0);
    f("white_intensity", white_intensity, 0.0, 10.0);
  }
};

struct Spatter {
  static constexpr FilterKind kKind = FilterKind::Spatter;
  double spray_radius = 10.0;
  double smoothness = 5.0;
  template <typename F> void each(F &&f) {
    f("spray_radius", spray_radius, 0.0, 25.0);
    f("smoothness", smoothness, 1.0, 15.0);
  }
};

struct Crosshatch {
  static constexpr FilterKind kKind = FilterKind::Crosshatch;
  double stroke_length = 9.0;
  double sharpness = 6.0;
  double strength = 1.0;
  template <typename F> void each(F &&f) {
    f("stroke_length", stroke_length, 3.0, 50.0);
    f("sharpness", sharpness, 0.0, 20.0);
    f("strength", strength, 1.0, 3.0);
  }
};

struct StainedGlass {
  static constexpr FilterKind kKind = FilterKind::StainedGlass;
  double cell_size = 10.0;
  double border_thickness = 4.0;
  double light_intensity = 3.0;
  template <typename F> void each(F &&f) {
    f("cell_size", cell_size, 2.0, 50.0);
    f("border_thickness", border_thickness, 1.0, 20.0);
    f("light_intensity", light_intensity, 0.0, 10.0);
  }
};

struct Craquelure {
  static constexpr FilterKind kKind = FilterKind::Craquelure;
  double crack_spacing = 15.0;
  double crack_depth = 6.0;
  double crack_brightness = 9.0;
  template <typename F> void each(F &&f) {
    f("crack_spacing", crack_spacing, 2.0, 100.0);
    f("crack_depth", crack_depth, 0.0, 10.0);
    f("crack_brightness", crack_brightness, 0.0, 10.0);
  }
};

struct MosaicTiles {
  static constexpr FilterKind kKind = FilterKind::MosaicTiles;
  double tile_size = 12.0;
  double grout_width = 3.0;
  double lighten_grout = 9.0;
  template <typename F> void each(F &&f) {
    f("tile_size", tile_size, 2.0, 100.0);
    f("grout_width", grout_width, 1.0, 15.0);
    f("lighten_grout", lighten_grout, 0.0, 10.0);
  }
};

struct Patchwork {
  static constexpr FilterKind kKind = FilterKind::Patchwork;
  double square_size = 4.0;
  double relief = 8.0;
  template <typename F> void each(F &&f) {
    f("square_size", square_size, 0.0, 10.0);
    f("relief", relief, 0.0, 25.0);
  }
};

struct Charcoal {
  static constexpr FilterKind kKind = FilterKind::Charcoal;
  double thickness = 1.0;
  double detail = 5.0;
  double balance = 50.0;
  template <typename F> void each(F &&f) {
    f("thickness", thickness, 1.0, 7.0);
    f("detail", detail, 0.0, 5.0);
    f("balance", balance, 0.0, 100.0);
  }
};

struct ChalkCharcoal {
  static constexpr FilterKind kKind = FilterKind::ChalkCharcoal;
  double charcoal_area = 6.0;
  double chalk_area = 6.0;
  double pressure = 1.0;
  template <typename F> void each(F &&f) {
    f("charcoal_area", charcoal_area, 0.0, 20.0);
    f("chalk_area", chalk_area, 0.0, 20.0);
    f("pressure", pressure, 0.0, 5.0);
  }
};

struct BasRelief {
  static constexpr FilterKind kKind = FilterKind::BasRelief;
  double detail = 13.0;
  double smoothness = 3.0;
  double light = 0.0;
  template <typename F> void each(F &&f) {
    f("detail", detail, 1.0, 15.0);
    f("smoothness", smoothness, 1.0, 15.0);
    f("light", light, 0.0, 7.0);
  }
};

struct Chrome {
  static constexpr FilterKind kKind = FilterKind::Chrome;
  double detail = 4.0;
  double smoothness = 7.0;
  template <typename F> void each(F &&f) {
    f("detail", detail, 0.0, 10.0);
    f("smoothness", smoothness, 0.0, 10.0);
  }
};

struct PaintDaubs {
  static constexpr FilterKind kKind = FilterKind::PaintDaubs;
  double brush_size = 8.0;
  double sharpness = 7.0;
  double brush_type = 0.0;
  template <typename F> void each(F &&f) {
    f("brush_size", brush_size, 1.0, 50.0);
    f("sharpness", sharpness, 0.0, 40.0);
    f("brush_type", brush_type, 0.0, 5.0);
  }
};

struct PaletteKnife {
  static constexpr FilterKind kKind = FilterKind::PaletteKnife;
  double stroke_size = 25.0;
  double stroke_detail = 3.0;
  double softness = 0.0;
  template <typename F> void each(F &&f) {
    f("stroke_size", stroke_size, 1.0, 50.0);
    f("stroke_detail", stroke_detail, 1.0, 3.0);
    f("softness", softness, 0.0, 10.0);
  }
};

struct Sponge {
  static constexpr FilterKind kKind = FilterKind::Sponge;
  double brush_size = 2.0;
  double definition = 12.0;
  double smoothness = 5.0;
  template <typename F> void each(F &&f) {
    f("brush_size", brush_size, 0.0, 10.0);
    f("definition", definition, 0.0, 25.0);
    f("smoothness", smoothness, 1.0, 15.0);
  }
};

struct NeonGlow {
  static constexpr FilterKind kKind = FilterKind::NeonGlow;
  double glow_size = 5.0;
  double glow_brightness = 15.0;
  template <typename F> void each(F &&f) {
    f("glow_size", glow_size, -24.0, 24.0);
    f("glow_brightness", glow_brightness, 0.0, 50.0);
  }
};

struct GraphicPen {
  static constexpr FilterKind kKind = FilterKind::GraphicPen;
  double stroke_length = 15.0;
  double balance = 50.0;
  double direction = 0.0;
  template <typename F> void each(F &&f) {
    f("stroke_length", stroke_length, 1.0, 15.0);
    f("balance", balance, 0.0, 100.0);
    f("direction", direction, 0.0, 3.0);
  }
};

struct HalftonePattern {
  static constexpr FilterKind kKind = FilterKind::HalftonePattern;
  double size = 1.0;
  double contrast = 5.0;
  double pattern = 0.0;
  template <typename F> void each(F &&f) {
    f("size", size, 1.0, 12.0);
    f("contrast", contrast, 0.0, 50.0);
    f("pattern", pattern, 0.0, 2.0);
  }
};

struct Plaster {
  static constexpr FilterKind kKind = FilterKind::Plaster;
  double image_balance = 20.0;
  double smoothness = 2.0;
  double light = 4.0;
  template <typename F> void each(F &&f) {
    f("image_balance", image_balance, 0.0, 50.0);
    f("smoothness", smoothness, 1.0, 15.0);
    f("light", light, 0.0, 7.0);
  }
};

struct WaterPaper {
  static constexpr FilterKind kKind = FilterKind::WaterPaper;
  double fiber_length = 15.0;
  double brightness = 60.0;
  double contrast = 80.0;
  template <typename F> void each(F &&f) {
    f("fiber_length", fiber_length, 3.0, 50.0);
    f("brightness", brightness, 0.0, 100.0);
    f("contrast", contrast, 0.0, 100.0);
  }
};

struct ConteCrayon {
  static constexpr FilterKind kKind = FilterKind::ConteCrayon;
  double foreground_level = 11.0;
  double background_level = 7.0;
  template <typename F> void each(F &&f) {
    f("foreground_level", foreground_level, 1.0, 15.0);
    f("background_level", background_level, 1.0, 15.0);
  }
};

struct AngledStrokes {
  static constexpr FilterKind kKind = FilterKind::AngledStrokes;
  double direction_balance = 50.0;
  double stroke_length = 15.0;
  double sharpness = 3.0;
  template <typename F> void each(F &&f) {
    f("direction_balance", direction_balance, 0.0, 100.0);
    f("stroke_length", stroke_length, 3.0, 50.0);
    f("sharpness", sharpness, 0.0, 10.0);
  }
};

struct SprayedStrokes {
  static constexpr FilterKind kKind = FilterKind::SprayedStrokes;
  double stroke_length = 12.0;
  double spray_radius = 7.0;
  double direction = 0.0;
  template <typename F> void each(F &&f) {
    f("stroke_length", stroke_length, 0.0, 20.0);
    f("spray_radius", spray_radius, 0.0, 25.0);
    f("direction", direction, 0.0, 3.0);
  }
};

struct SumiE {
  static constexpr FilterKind kKind = FilterKind::SumiE;
  double stroke_width = 10.0;
  double stroke_pressure = 2.0;
  double contrast = 16.0;
  template <typename F> void each(F &&f) {
    f("stroke_width", stroke_width, 3.0, 15.0);
    f("stroke_pressure", stroke_pressure, 0.0, 15.0);
    f("contrast", contrast, 0.0, 40.0);
  }
};

struct ColoredPencil {
  static constexpr FilterKind kKind = FilterKind::ColoredPencil;
  double pencil_width = 4.0;
  double stroke_pressure = 8.0;
  double paper_brightness = 25.0;
  template <typename F> void each(F &&f) {
    f("pencil_width", pencil_width, 1.0, 24.0);
    f("stroke_pressure", stroke_pressure, 0.0, 15.0);
    f("paper_brightness", paper_brightness, 0.0, 50.0);
  }
};

struct Fresco {
  static constexpr FilterKind kKind = FilterKind::Fresco;
  double brush_size = 2.0;
  double brush_detail = 8.0;
  double texture = 1.0;
  template <typename F> void each(F &&f) {
    f("brush_size", brush_size, 0.0, 10.0);
    f("brush_detail", brush_detail, 0.0, 10.0);
    f("texture", texture, 1.0, 3.0);
  }
};

struct RoughPastels {
  static constexpr FilterKind kKind = FilterKind::RoughPastels;
  double stroke_length = 6.0;
  double stroke_detail = 4.0;
  double relief = 20.0;
  template <typename F> void each(F &&f) {
    f("stroke_length", stroke_length, 0.0, 40.0);
    f("stroke_detail", stroke_detail, 1.0, 20.0);
    f("relief", relief, 0.0, 50.0);
  }
};

struct SmudgeStick {
  static constexpr FilterKind kKind = FilterKind::SmudgeStick;
  double stroke_length = 2.0;
  double highlight_area = 0.0;
  double intensity = 10.0;
  template <typename F> void each(F &&f) {
    f("stroke_length", stroke_length, 0.0, 10.0);
    f("highlight_area", highlight_area, 0.0, 20.0);
    f("intensity", intensity, 0.0, 10.0);
  }
};

struct Underpainting {
  static constexpr FilterKind kKind = FilterKind::Underpainting;
  double brush_size = 6.0;
  double texture_coverage = 16.0;
  double relief = 4.0;
  template <typename F> void each(F &&f) {
    f("brush_size", brush_size, 0.0, 40.0);
    f("texture_coverage", texture_coverage, 0.0, 40.0);
    f("relief", relief, 0.0, 50.0);
  }
};

struct Texturizer {
  static constexpr FilterKind kKind = FilterKind::Texturizer;
  double scaling = 100.0;
  double relief = 4.0;
  double texture = 2.0;
  template <typename F> void each(F &&f) {
    f("scaling", scaling, 50.0, 200.0);
    f("relief", relief, 0.0, 50.0);
    f("texture", texture, 0.0, 3.0);
  }
};

}

using GallerySettings =
    std::variant<gallery::Cutout, gallery::PosterEdges, gallery::GlowingEdges, gallery::Photocopy, gallery::Grain,
                 gallery::InkOutlines, gallery::Glass, gallery::OceanRipple, gallery::DiffuseGlow, gallery::Stamp,
                 gallery::TornEdges, gallery::Reticulation, gallery::NotePaper, gallery::FilmGrain, gallery::DryBrush,
                 gallery::PlasticWrap, gallery::Watercolor, gallery::AccentedEdges, gallery::DarkStrokes,
                 gallery::Spatter, gallery::Crosshatch, gallery::StainedGlass, gallery::Craquelure,
                 gallery::MosaicTiles, gallery::Patchwork, gallery::Charcoal, gallery::ChalkCharcoal,
                 gallery::BasRelief, gallery::Chrome, gallery::PaintDaubs, gallery::PaletteKnife, gallery::Sponge,
                 gallery::NeonGlow, gallery::GraphicPen, gallery::HalftonePattern, gallery::Plaster,
                 gallery::WaterPaper, gallery::ConteCrayon, gallery::AngledStrokes, gallery::SprayedStrokes,
                 gallery::SumiE, gallery::ColoredPencil, gallery::Fresco, gallery::RoughPastels, gallery::SmudgeStick,
                 gallery::Underpainting, gallery::Texturizer>;

struct GalleryParams {
  GallerySettings settings;
  std::array<std::uint8_t, 3> foreground{0, 0, 0};
  std::array<std::uint8_t, 3> background{255, 255, 255};
};

}
