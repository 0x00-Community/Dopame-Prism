#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace editor {

enum class TextAlign : std::uint8_t { Left, Center, Right };

enum class TextAntialias : std::uint8_t { Smooth, Sharp, Crisp, Strong };

enum class TextKerning : std::uint8_t { Metrics, Optical, Manual };

enum class TextCaps : std::uint8_t { Normal, Small, All };

enum class TextPosition : std::uint8_t { Normal, Super, Sub };

struct TextStyleSpec {
  std::optional<std::string> font;
  std::optional<double> size;
  std::optional<std::array<std::uint8_t, 3>> color;
  std::optional<double> tracking;
  std::optional<double> baseline_shift;
  std::optional<bool> faux_bold;
  std::optional<bool> faux_italic;
  std::optional<bool> underline;
  std::optional<bool> strike;
  std::optional<bool> upright_roman;
  std::optional<bool> tcy;
  std::optional<TextKerning> kerning;
  std::optional<double> kern;
  std::optional<double> h_scale;
  std::optional<double> v_scale;
  std::optional<TextCaps> caps;
  std::optional<TextPosition> position;
  std::optional<bool> ligatures;
  std::optional<bool> dligatures;
  std::optional<bool> contextual;
  std::optional<bool> swash;
  std::optional<bool> stylistic;
  std::optional<bool> titling;
  std::optional<bool> ordinals;
  std::optional<bool> fractions;
  std::optional<bool> oldstyle;
};

struct TextRunSpec {
  std::size_t length = 0;
  TextStyleSpec style;
};

enum class TextPathMode : std::uint8_t { On, In };

struct TextSubpath {
  bool closed = false;
  std::vector<std::array<double, 6>> anchors;
};

struct TextPathSpec {
  TextPathMode mode = TextPathMode::On;
  std::vector<TextSubpath> subpaths;
  double start = 0.0;
  std::optional<double> end;
  bool flip = false;
};

struct TextBoxSpec {
  double w = 0.0;
  double h = 0.0;
};

struct TextSpec {
  std::string content;
  TextStyleSpec style;
  std::vector<TextRunSpec> runs;
  std::optional<double> leading;
  double x = 0.0;
  double y = 0.0;
  std::optional<TextBoxSpec> box;
  std::optional<TextPathSpec> path;
  bool justify = false;
  TextAlign align = TextAlign::Left;
  double indent_left = 0.0;
  double indent_right = 0.0;
  double indent_first = 0.0;
  double space_before = 0.0;
  double space_after = 0.0;
  bool vertical = false;
  bool antialias = true;
  TextAntialias aa = TextAntialias::Smooth;
};

}
