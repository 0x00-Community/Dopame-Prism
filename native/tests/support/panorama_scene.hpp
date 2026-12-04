#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace panorama_scene {

struct Image {
  int width = 0;
  int height = 0;
  std::vector<std::uint8_t> rgba;
  const std::uint8_t *at(int x, int y) const {
    return rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
  }
};

class Lcg {
public:
  explicit Lcg(std::uint64_t seed) : s_(seed * 6364136223846793005ull + 1442695040888963407ull) {}
  std::uint32_t next() {
    s_ = s_ * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<std::uint32_t>(s_ >> 33);
  }
  double uniform() { return next() / 2147483648.0; }

private:
  std::uint64_t s_;
};

inline std::uint32_t hash2(int x, int y, std::uint32_t seed) {
  std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u + static_cast<std::uint32_t>(y) * 668265263u + seed * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

inline double value_noise(double x, double y, std::uint32_t seed) {
  const int x0 = static_cast<int>(std::floor(x));
  const int y0 = static_cast<int>(std::floor(y));
  const double fx = x - x0;
  const double fy = y - y0;
  const double sx = fx * fx * (3 - 2 * fx);
  const double sy = fy * fy * (3 - 2 * fy);
  auto v = [&](int a, int b) { return (hash2(a, b, seed) & 0xFFFF) / 65535.0; };
  const double top = v(x0, y0) + (v(x0 + 1, y0) - v(x0, y0)) * sx;
  const double bottom = v(x0, y0 + 1) + (v(x0 + 1, y0 + 1) - v(x0, y0 + 1)) * sx;
  return top + (bottom - top) * sy;
}

inline Image make_scene(int width, int height, std::uint64_t seed) {
  Image img;
  img.width = width;
  img.height = height;
  img.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
  const double unit = std::max(width, height) / 32.0;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      std::uint8_t *p = img.rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
      for (int c = 0; c < 3; ++c) {
        double v = 0.0;
        double amp = 0.5;
        double freq = 1.0 / unit;
        for (int o = 0; o < 4; ++o) {
          v += amp * value_noise(x * freq, y * freq, static_cast<std::uint32_t>(seed * 7 + static_cast<std::uint64_t>(c * 4 + o)));
          amp *= 0.5;
          freq *= 2.0;
        }
        p[c] = static_cast<std::uint8_t>(std::clamp(40.0 + 180.0 * v, 0.0, 255.0));
      }
      p[3] = 255;
    }
  }
  Lcg rng(seed);
  const int shapes = static_cast<int>(static_cast<double>(width) * height / 900.0);
  for (int s = 0; s < shapes; ++s) {
    const double cx = rng.uniform() * width;
    const double cy = rng.uniform() * height;
    const double rx = 3.0 + rng.uniform() * unit * 0.6;
    const double ry = 3.0 + rng.uniform() * unit * 0.6;
    const double ang = rng.uniform() * 3.14159;
    const bool ellipse = rng.next() & 1;
    const std::uint8_t col[3] = {static_cast<std::uint8_t>(rng.next() & 255), static_cast<std::uint8_t>(rng.next() & 255),
                                 static_cast<std::uint8_t>(rng.next() & 255)};
    const double ca = std::cos(ang);
    const double sa = std::sin(ang);
    const double reach = std::max(rx, ry) + 1;
    for (int y = std::max(0, static_cast<int>(cy - reach)); y < std::min(height, static_cast<int>(cy + reach) + 1); ++y) {
      for (int x = std::max(0, static_cast<int>(cx - reach)); x < std::min(width, static_cast<int>(cx + reach) + 1); ++x) {
        const double dx = x + 0.5 - cx;
        const double dy = y + 0.5 - cy;
        const double u = (dx * ca + dy * sa) / rx;
        const double v = (-dx * sa + dy * ca) / ry;
        const bool in = ellipse ? u * u + v * v <= 1.0 : std::fabs(u) <= 1.0 && std::fabs(v) <= 1.0;
        if (in) {
          std::uint8_t *p = img.rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
          p[0] = col[0];
          p[1] = col[1];
          p[2] = col[2];
        }
      }
    }
  }
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      std::uint8_t *p = img.rgba.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
      const int grain = static_cast<int>(hash2(x, y, static_cast<std::uint32_t>(seed) + 99u) % 13u) - 6;
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(p[c]) + grain, 0, 255));
      }
    }
  }
  return img;
}

using Mat = std::array<double, 9>;

inline Mat rotation_ypr(double yaw, double pitch, double roll) {
  const double cy = std::cos(yaw);
  const double sy = std::sin(yaw);
  const double cp = std::cos(pitch);
  const double sp = std::sin(pitch);
  const double cr = std::cos(roll);
  const double sr = std::sin(roll);
  const Mat ry{cy, 0, -sy, 0, 1, 0, sy, 0, cy};
  const Mat rx{1, 0, 0, 0, cp, sp, 0, -sp, cp};
  const Mat rz{cr, sr, 0, -sr, cr, 0, 0, 0, 1};
  auto mul = [](const Mat &a, const Mat &b) {
    Mat r{};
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
  };
  return mul(rz, mul(rx, ry));
}

struct View {
  Mat rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
  double focal = 500.0;
  double gain = 1.0;
  double vignette = 0.0;
  double k1 = 0.0;
};

inline void sample_scene(const Image &scene, double x, double y, double out[3]) {
  x = std::fmod(x, static_cast<double>(scene.width));
  if (x < 0) {
    x += scene.width;
  }
  y = std::clamp(y, 0.0, static_cast<double>(scene.height - 1));
  const int x0 = static_cast<int>(std::floor(x));
  const int y0 = static_cast<int>(std::floor(y));
  const double fx = x - x0;
  const double fy = y - y0;
  const int x1 = (x0 + 1) % scene.width;
  const int y1 = std::min(y0 + 1, scene.height - 1);
  for (int c = 0; c < 3; ++c) {
    const double a = scene.at(x0 % scene.width, y0)[c];
    const double b = scene.at(x1, y0)[c];
    const double d = scene.at(x0 % scene.width, y1)[c];
    const double e = scene.at(x1, y1)[c];
    const double top = a + (b - a) * fx;
    const double bottom = d + (e - d) * fx;
    out[c] = top + (bottom - top) * fy;
  }
}

struct Grain {
  double amplitude = 0.0;
  double period = 2.0;
};

inline void render_rows(const Image &scene, double scene_radius, const View &v, int width, int height, int y0, int y1,
                        std::uint8_t *out, const Grain &grain = Grain{}) {
  const double cx = 0.5 * (width - 1);
  const double cy = 0.5 * (height - 1);
  const double half_diag = 0.5 * std::hypot(width, height);
  const Mat &r = v.rotation;
  for (int y = y0; y < y1; ++y) {
    for (int x = 0; x < width; ++x) {
      double px = x - cx;
      double py = y - cy;
      if (v.k1 != 0.0) {
        double ux = px;
        double uy = py;
        for (int it = 0; it < 10; ++it) {
          const double f = 1.0 + v.k1 * (ux * ux + uy * uy) / (half_diag * half_diag);
          ux = px / f;
          uy = py / f;
        }
        px = ux;
        py = uy;
      }
      const double cam[3] = {px / v.focal, py / v.focal, 1.0};
      const double wx = r[0] * cam[0] + r[3] * cam[1] + r[6] * cam[2];
      const double wy = r[1] * cam[0] + r[4] * cam[1] + r[7] * cam[2];
      const double wz = r[2] * cam[0] + r[5] * cam[1] + r[8] * cam[2];
      const double theta = std::atan2(wx, wz);
      const double h = wy / std::hypot(wx, wz);
      const double sx = scene.width * 0.5 + theta * scene_radius;
      const double sy = scene.height * 0.5 + h * scene_radius;
      double c[3];
      sample_scene(scene, sx, sy, c);
      double g = 0.0;
      if (grain.amplitude > 0.0) {
        const double u = theta * scene_radius / grain.period;
        const double w = h * scene_radius / grain.period;
        g = grain.amplitude * (value_noise(u, w, 5u) + 0.5 * value_noise(u * 2.0, w * 2.0, 6u) - 0.75);
      }
      const double rr = std::hypot(x - cx, y - cy) / half_diag;
      const double k = v.gain * (1.0 - v.vignette * rr * rr);
      std::uint8_t *p = out + (static_cast<std::size_t>(y - y0) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
      for (int ch = 0; ch < 3; ++ch) {
        p[ch] = static_cast<std::uint8_t>(std::lround(std::clamp((c[ch] + g) * k, 0.0, 255.0)));
      }
      p[3] = 255;
    }
  }
}

inline Image render_view(const Image &scene, double scene_radius, const View &v, int width, int height) {
  Image img;
  img.width = width;
  img.height = height;
  img.rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
  render_rows(scene, scene_radius, v, width, height, 0, height, img.rgba.data());
  return img;
}

inline bool true_map(const View &a, const View &b, int wa, int ha, int wb, int hb, double x, double y, double &ox, double &oy) {
  const double ax = x - 0.5 * (wa - 1);
  const double ay = y - 0.5 * (ha - 1);
  const double cam[3] = {ax / a.focal, ay / a.focal, 1.0};
  const Mat &ra = a.rotation;
  const Mat &rb = b.rotation;
  double w[3];
  for (int i = 0; i < 3; ++i) {
    w[i] = ra[static_cast<std::size_t>(i)] * cam[0] + ra[static_cast<std::size_t>(3 + i)] * cam[1] + ra[static_cast<std::size_t>(6 + i)] * cam[2];
  }
  double c[3];
  for (int i = 0; i < 3; ++i) {
    c[i] = rb[static_cast<std::size_t>(i * 3)] * w[0] + rb[static_cast<std::size_t>(i * 3 + 1)] * w[1] + rb[static_cast<std::size_t>(i * 3 + 2)] * w[2];
  }
  if (c[2] <= 1e-9) {
    return false;
  }
  ox = b.focal * c[0] / c[2] + 0.5 * (wb - 1);
  oy = b.focal * c[1] / c[2] + 0.5 * (hb - 1);
  return ox >= 0 && oy >= 0 && ox <= wb - 1 && oy <= hb - 1;
}

}
