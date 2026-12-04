#include "editor/operators/stitch/photomerge.hpp"

#include "stitch_math.hpp"

#include <cmath>
#include <cstddef>

namespace editor {

namespace {

constexpr double kPi = 3.141592653589793;

double wrap_angle(double a) {
  while (a > kPi) {
    a -= 2.0 * kPi;
  }
  while (a <= -kPi) {
    a += 2.0 * kPi;
  }
  return a;
}

}

bool PanoMap::to_source(int k, double cx, double cy, double &sx, double &sy) const {
  const std::size_t i = static_cast<std::size_t>(k);
  const PanoView &v = views[i];
  const double u = (cx + ox) / q;
  const double w = (cy + oy) / q;
  double x = 0.0;
  double y = 0.0;
  if (projection == PanoProjection::Planar) {
    if (!stitch::apply_h(planar_inv[i], u, w, x, y)) {
      return false;
    }
    const Homography &h = planar_inv[i];
    if (h[6] * u + h[7] * w + h[8] <= 0.0) {
      return false;
    }
  } else {
    double d[3];
    const double a = u / s;
    const double b = w / s;
    switch (projection) {
    case PanoProjection::Perspective:
      d[0] = a;
      d[1] = b;
      d[2] = 1.0;
      break;
    case PanoProjection::Cylindrical:
      d[0] = std::sin(a);
      d[1] = b;
      d[2] = std::cos(a);
      break;
    default:
      d[0] = std::sin(a) * std::cos(b);
      d[1] = std::sin(b);
      d[2] = std::cos(a) * std::cos(b);
      break;
    }
    const Homography &r = rotation[i];
    const double c0 = r[0] * d[0] + r[1] * d[1] + r[2] * d[2];
    const double c1 = r[3] * d[0] + r[4] * d[1] + r[5] * d[2];
    const double c2 = r[6] * d[0] + r[7] * d[1] + r[8] * d[2];
    if (!(c2 > 1e-6)) {
      return false;
    }
    const double radius = 0.5 * std::hypot(static_cast<double>(v.width), static_cast<double>(v.height));
    distort_point(k1, radius, focal[i] * c0 / c2, focal[i] * c1 / c2, x, y);
  }
  sx = x + 0.5 * (v.width - 1);
  sy = y + 0.5 * (v.height - 1);
  return std::isfinite(sx) && std::isfinite(sy);
}

bool PanoMap::to_canvas(int k, double sx, double sy, double &cx, double &cy) const {
  const std::size_t i = static_cast<std::size_t>(k);
  const PanoView &v = views[i];
  const double x = sx - 0.5 * (v.width - 1);
  const double y = sy - 0.5 * (v.height - 1);
  double u = 0.0;
  double w = 0.0;
  if (projection == PanoProjection::Planar) {
    const Homography &h = planar[i];
    if (h[6] * x + h[7] * y + h[8] <= 0.0 || !stitch::apply_h(h, x, y, u, w)) {
      return false;
    }
  } else {
    const double radius = 0.5 * std::hypot(static_cast<double>(v.width), static_cast<double>(v.height));
    double ux = 0.0;
    double uy = 0.0;
    if (!undistort_point(k1, radius, x, y, ux, uy)) {
      return false;
    }
    const double cam[3] = {ux / focal[i], uy / focal[i], 1.0};
    const Homography &r = rotation[i];
    const double d0 = r[0] * cam[0] + r[3] * cam[1] + r[6] * cam[2];
    const double d1 = r[1] * cam[0] + r[4] * cam[1] + r[7] * cam[2];
    const double d2 = r[2] * cam[0] + r[5] * cam[1] + r[8] * cam[2];
    if (projection == PanoProjection::Perspective) {
      if (!(d2 > 1e-6)) {
        return false;
      }
      u = s * d0 / d2;
      w = s * d1 / d2;
    } else {
      const double tc = theta_center.empty() ? 0.0 : theta_center[i];
      const double theta = tc + wrap_angle(std::atan2(d0, d2) - tc);
      const double flat = std::hypot(d0, d2);
      u = s * theta;
      if (projection == PanoProjection::Cylindrical) {
        if (!(flat > 1e-6)) {
          return false;
        }
        w = s * d1 / flat;
      } else {
        w = s * std::atan2(d1, flat);
      }
    }
  }
  cx = u * q - ox;
  cy = w * q - oy;
  return std::isfinite(cx) && std::isfinite(cy);
}

const char *pano_layout_name(PanoLayout layout) {
  switch (layout) {
  case PanoLayout::Auto:
    return "auto";
  case PanoLayout::Perspective:
    return "perspective";
  case PanoLayout::Cylindrical:
    return "cylindrical";
  case PanoLayout::Spherical:
    return "spherical";
  case PanoLayout::Collage:
    return "collage";
  case PanoLayout::Reposition:
    break;
  }
  return "reposition";
}

const char *pano_projection_name(PanoProjection projection) {
  switch (projection) {
  case PanoProjection::Planar:
    return "planar";
  case PanoProjection::Perspective:
    return "perspective";
  case PanoProjection::Cylindrical:
    return "cylindrical";
  case PanoProjection::Spherical:
    break;
  }
  return "spherical";
}

}
