#include "harness.hpp"
#include "precision_env.hpp"
#include "precision_ref.hpp"
#include "service_env.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using namespace editor;
using precision_env::commit;
using precision_env::layer_samples;
using precision_env::op;
using precision_env::open_samples;
using precision_env::Opened;
using precision_ref::Samples16;
using precision_ref::Stats;
using service_env::Env;

namespace {

using Plane = std::vector<double>;

struct Span {
  int left = 0;
  int right = 0;
};

std::vector<Span> box_spans(double sigma) {
  const int d = static_cast<int>(std::floor(sigma * 3.0 * std::sqrt(2.0 * 3.14159265358979323846) / 4.0 + 0.5));
  if (d % 2 == 1) {
    return {{(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}, {(d - 1) / 2, (d - 1) / 2}};
  }
  return {{d / 2, d / 2 - 1}, {d / 2 - 1, d / 2}, {d / 2, d / 2}};
}

std::vector<double> line_box(const std::vector<double> &in, const Span &s) {
  const int n = static_cast<int>(in.size());
  std::vector<double> out(in.size());
  for (int i = 0; i < n; ++i) {
    double sum = 0.0;
    for (int j = -s.left; j <= s.right; ++j) {
      sum += in[static_cast<std::size_t>(std::clamp(i + j, 0, n - 1))];
    }
    out[static_cast<std::size_t>(i)] = sum / static_cast<double>(s.left + s.right + 1);
  }
  return out;
}

std::vector<double> line_taps(const std::vector<double> &in, const std::vector<double> &w) {
  const int n = static_cast<int>(in.size());
  const int r = static_cast<int>(w.size() / 2);
  std::vector<double> out(in.size());
  for (int i = 0; i < n; ++i) {
    double sum = 0.0;
    for (int j = -r; j <= r; ++j) {
      sum += w[static_cast<std::size_t>(j + r)] * in[static_cast<std::size_t>(std::clamp(i + j, 0, n - 1))];
    }
    out[static_cast<std::size_t>(i)] = sum;
  }
  return out;
}

std::vector<double> gauss_taps(double radius) {
  const int r = std::max(1, static_cast<int>(std::ceil(3.0 * radius)));
  std::vector<double> w(static_cast<std::size_t>(2 * r + 1));
  double sum = 0.0;
  for (int i = -r; i <= r; ++i) {
    w[static_cast<std::size_t>(i + r)] = std::exp(-static_cast<double>(i) * i / (2.0 * radius * radius));
    sum += w[static_cast<std::size_t>(i + r)];
  }
  for (double &v : w) {
    v /= sum;
  }
  return w;
}

std::vector<double> blur_line(const std::vector<double> &in, const std::string &kind, double radius) {
  if (kind == "box_blur") {
    const int r = static_cast<int>(std::lround(radius));
    return line_box(in, {r, r});
  }
  if (radius >= 2.0) {
    std::vector<double> v = in;
    for (const Span &s : box_spans(radius)) {
      v = line_box(v, s);
    }
    return v;
  }
  return line_taps(in, gauss_taps(radius));
}

std::vector<double> blur_reference(const Samples16 &src, int w, int h, const std::string &kind, double radius) {
  std::array<Plane, 4> p;
  for (int c = 0; c < 4; ++c) {
    p[static_cast<std::size_t>(c)].resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  }
  for (std::size_t i = 0; i < p[0].size(); ++i) {
    const double a = src[i * 4 + 3] / 65535.0;
    for (std::size_t c = 0; c < 3; ++c) {
      p[c][i] = src[i * 4 + c] / 65535.0 * a;
    }
    p[3][i] = a;
  }
  for (Plane &plane : p) {
    for (int y = 0; y < h; ++y) {
      std::vector<double> row(plane.begin() + static_cast<std::ptrdiff_t>(y) * w, plane.begin() + static_cast<std::ptrdiff_t>(y + 1) * w);
      row = blur_line(row, kind, radius);
      std::copy(row.begin(), row.end(), plane.begin() + static_cast<std::ptrdiff_t>(y) * w);
    }
    for (int x = 0; x < w; ++x) {
      std::vector<double> col(static_cast<std::size_t>(h));
      for (int y = 0; y < h; ++y) {
        col[static_cast<std::size_t>(y)] = plane[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
      }
      col = blur_line(col, kind, radius);
      for (int y = 0; y < h; ++y) {
        plane[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] = col[static_cast<std::size_t>(y)];
      }
    }
  }
  std::vector<double> out(src.size());
  for (std::size_t i = 0; i < p[0].size(); ++i) {
    const double a = p[3][i];
    for (std::size_t c = 0; c < 3; ++c) {
      out[i * 4 + c] = (a > 0.0 ? std::min(1.0, p[c][i] / a) : 0.0) * 65535.0;
    }
    out[i * 4 + 3] = a * 65535.0;
  }
  return out;
}

Stats compare(const Samples16 &got, const std::vector<double> &want, double tolerance) {
  Stats s;
  s.tolerance = tolerance;
  for (std::size_t p = 0; p * 4 < got.size(); ++p) {
    if (want[p * 4 + 3] < 0.5) {
      continue;
    }
    for (std::size_t c = 0; c < 4; ++c) {
      s.add(got[p * 4 + c], want[p * 4 + c]);
    }
  }
  return s;
}

}

TEST(precision_gaussian_and_box_blur_match_float64) {
  Env env;
  const int w = 300;
  const int h = 200;
  struct Case {
    const char *kind;
    double radius;
  };
  const Case cases[] = {{"gaussian_blur", 1.5}, {"gaussian_blur", 6.0}, {"box_blur", 4.0}};
  for (bool opaque : {true, false}) {
    const Samples16 source = precision_ref::noise(w, h, opaque ? 81u : 82u, !opaque);
    for (const Case &k : cases) {
      Opened o = open_samples(env, w, h, source);
      REQUIRE(!o.id.empty());
      REQUIRE(commit(env, o, {op("filter.apply", o.layer, {{"kind", k.kind}, {"radius", k.radius}})}));
      const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
      const Stats s = compare(got, blur_reference(source, w, h, k.kind, k.radius), 1.0);
      const std::string what = std::string(k.kind) + " r" + std::to_string(k.radius).substr(0, 3) +
                               (opaque ? ", opaque" : ", translucent");
      s.print(what.c_str(), "LSB16");
      CHECK_EQ(s.over, std::size_t{0});
    }
  }
}

TEST(precision_blur_then_levels_keeps_the_ramp_on_a_sixteen_bit_band) {
  Env env;
  const int w = 4096;
  const int h = 8;
  const Samples16 source = precision_ref::ramp(w, h, 0x2000);
  Opened o = open_samples(env, w, h, source);
  REQUIRE(!o.id.empty());
  REQUIRE(commit(env, o, {op("filter.apply", o.layer, {{"kind", "gaussian_blur"}, {"radius", 3.0}})}));
  REQUIRE(commit(env, o, {op("adjust.apply", o.layer, {{"kind", "levels"}, {"in_black", 32}, {"in_white", 47}})}));
  const Samples16 got = layer_samples(env.kernel.documents().get(o.id)->state.layers[0]);
  const std::vector<double> blurred = blur_reference(source, w, h, "gaussian_blur", 3.0);
  std::vector<long> mine;
  std::vector<long> reference;
  for (int x = 0; x < w; ++x) {
    const std::size_t at = (static_cast<std::size_t>(h / 2) * w + static_cast<std::size_t>(x)) * 4;
    mine.push_back(got[at]);
    const double t = std::clamp((std::round(blurred[at]) / 65535.0 - 32.0 / 255.0) / (15.0 / 255.0), 0.0, 1.0);
    reference.push_back(std::lround(t * 65535.0));
  }
  const std::size_t have = precision_ref::distinct(mine);
  const std::size_t want = precision_ref::distinct(reference);
  std::printf("    gaussian r3 then levels on a 4096-value 16-bit ramp: %zu distinct outputs, float64 reference %zu (%.1f %%)\n",
              have, want, 100.0 * static_cast<double>(have) / static_cast<double>(want));
  CHECK(have * 10 >= want * 9);
}
