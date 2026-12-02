#include "editor/model/gradient.hpp"

#include <utility>

namespace editor {

bool parse_gradient_interpolation(const std::string &name, GradientInterpolation &method) {
  static const std::pair<const char *, GradientInterpolation> kNames[] = {
      {"classic", GradientInterpolation::Classic},
      {"linear", GradientInterpolation::Linear},
      {"perceptual", GradientInterpolation::Perceptual}};
  for (const auto &[n, m] : kNames) {
    if (name == n) {
      method = m;
      return true;
    }
  }
  return false;
}

const char *gradient_interpolation_name(GradientInterpolation method) {
  switch (method) {
  case GradientInterpolation::Linear:
    return "linear";
  case GradientInterpolation::Perceptual:
    return "perceptual";
  case GradientInterpolation::Classic:
    break;
  }
  return "classic";
}

}
