#include "editor/operators/filter/filter.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "filter_internal.hpp"

namespace editor {

using namespace filter_internal;

namespace {


double smooth(double t) {
  t = std::clamp(t, 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

}

void lighting_value(const LightingParams &light, int width, int height, double px, double py, const float *surface,
                    float nx, float ny, float *out) {
  const double scale = std::max(width, height);
  const double lx = light.x * width;
  const double ly = light.y * height;
  const double reach = std::max(1.0, light.radius * scale);
  const double theta = light.angle * kPi / 180.0;
  const double dirx = std::cos(theta);
  const double diry = -std::sin(theta);
  double vx = 0.0;
  double vy = 0.0;
  double vz = 1.0;
  double falloff = 1.0;
  if (light.type == LightType::Infinite) {
    const double alt = 45.0 * kPi / 180.0;
    vx = dirx * std::cos(alt);
    vy = diry * std::cos(alt);
    vz = std::sin(alt);
  } else {
    double sx = lx;
    double sy = ly;
    double sz = reach * 0.5;
    if (light.type == LightType::Spot) {
      const double ux = px - lx;
      const double uy = py - ly;
      const double along = ux * dirx + uy * diry;
      const double across = -ux * diry + uy * dirx;
      const double e = std::hypot(along / reach, across / (reach * 0.6));
      const double hot = std::clamp(light.hotspot / 100.0, 0.0, 0.99);
      falloff = 1.0 - smooth((e - hot) / (1.0 - hot));
      sx = lx - dirx * reach * 0.8;
      sy = ly - diry * reach * 0.8;
      sz = reach * 0.6;
    } else {
      falloff = 1.0 - smooth(std::hypot(px - lx, py - ly) / reach);
    }
    vx = sx - px;
    vy = sy - py;
    vz = sz;
    const double len = std::sqrt(vx * vx + vy * vy + vz * vz);
    vx /= len;
    vy /= len;
    vz /= len;
  }
  const double nz = 1.0;
  const double nlen = std::sqrt(static_cast<double>(nx) * nx + static_cast<double>(ny) * ny + nz * nz);
  const double n[3] = {nx / nlen, ny / nlen, nz / nlen};
  const double diffuse = std::max(0.0, n[0] * vx + n[1] * vy + n[2] * vz);
  const double hx = vx;
  const double hy = vy;
  const double hz = vz + 1.0;
  const double hlen = std::sqrt(hx * hx + hy * hy + hz * hz);
  const double nh = std::max(0.0, (n[0] * hx + n[1] * hy + n[2] * hz) / hlen);
  const double gloss = (std::clamp(light.gloss, -100.0, 100.0) + 100.0) / 200.0;
  const double shininess = std::pow(2.0, 1.0 + gloss * 7.0);
  const double specular = std::pow(nh, shininess) * gloss * 0.6;
  const double metal = (std::clamp(light.metallic, -100.0, 100.0) + 100.0) / 200.0;
  const double amb = std::pow((std::clamp(light.ambience, -100.0, 100.0) + 100.0) / 200.0, 2.0) * 0.5;
  const double strength = light.intensity / 50.0 * std::pow(2.0, light.exposure / 50.0) * falloff;
  for (int c = 0; c < 3; ++c) {
    const double lc = light.color[static_cast<std::size_t>(c)] / 255.0;
    const double ac = light.colorize[static_cast<std::size_t>(c)] / 255.0;
    const double s = surface[c];
    const double spec_color = lc + (s - lc) * metal;
    const double v = s * (amb * ac + diffuse * lc * strength) + specular * spec_color * strength;
    out[c] = static_cast<float>(std::clamp(v, 0.0, 1.0));
  }
}

namespace filter_internal {

IRect apply_lighting(Raster &raster, const FilterParams &params, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.canvas();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  const Raster source = raster;
  const IRect canvas = raster.canvas();
  const LightingParams &light = params.as<LightingParams>();
  const int channel = light.texture;
  const float bump = static_cast<float>(std::clamp(light.height, 0.0, 100.0) / 100.0 * 20.0);
  auto heightAt = [&](int x, int y) {
    const std::uint8_t *p = source.pixel(std::clamp(x, 0, canvas.w - 1), std::clamp(y, 0, canvas.h - 1));
    return p ? unorm8(p[channel]) * bump : 0.0f;
  };
  return run_pixel_filter(raster, source, region, pool, selection,
                          [&](int x, int y, const std::uint8_t *orig, float *filtered) {
                            float nx = 0.0f;
                            float ny = 0.0f;
                            if (channel >= 0 && channel <= 3) {
                              nx = -(heightAt(x + 1, y) - heightAt(x - 1, y)) * 0.5f;
                              ny = -(heightAt(x, y + 1) - heightAt(x, y - 1)) * 0.5f;
                            }
                            const float surface[3] = {unorm8(orig[0]), unorm8(orig[1]), unorm8(orig[2])};
                            lighting_value(light, canvas.w, canvas.h, x + 0.5, y + 0.5, surface, nx, ny, filtered);
                            filtered[3] = unorm8(orig[3]);
                          });
}

}

}
