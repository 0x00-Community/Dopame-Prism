#include "editor/operators/stitch/features.hpp"

#include "stitch_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace editor {

namespace {

constexpr int kOrientRadius = 15;
constexpr int kPairRadius = 13;
constexpr int kBorder = 20;
constexpr int kAngleBins = 30;
constexpr int kPairs = 256;
constexpr float kPi = 3.14159265358979f;

const int kCircle[16][2] = {{0, -3}, {1, -3}, {2, -2}, {3, -1}, {3, 0},  {3, 1},  {2, 2},   {1, 3},
                            {0, 3},  {-1, 3}, {-2, 2}, {-3, 1}, {-3, 0}, {-3, -1}, {-2, -2}, {-1, -3}};

struct PatternBins {
  std::vector<std::array<std::int8_t, 4>> bins[kAngleBins];
};

const PatternBins &pattern() {
  static const PatternBins table = [] {
    PatternBins t;
    stitch::Rng rng(0x0B5EEDB21EFull);
    std::vector<std::array<double, 4>> base;
    while (static_cast<int>(base.size()) < kPairs) {
      std::array<double, 4> p{};
      bool ok = true;
      for (double &v : p) {
        v = rng.normal() * (31.0 / 5.0);
        if (std::fabs(v) > kPairRadius) {
          ok = false;
        }
      }
      if (ok && (std::lround(p[0]) != std::lround(p[2]) || std::lround(p[1]) != std::lround(p[3]))) {
        base.push_back(p);
      }
    }
    for (int b = 0; b < kAngleBins; ++b) {
      const double a = 2.0 * 3.141592653589793 * b / kAngleBins;
      const double c = std::cos(a);
      const double s = std::sin(a);
      auto &bin = t.bins[b];
      bin.resize(kPairs);
      for (int i = 0; i < kPairs; ++i) {
        const auto &p = base[static_cast<std::size_t>(i)];
        bin[static_cast<std::size_t>(i)] = {static_cast<std::int8_t>(std::lround(c * p[0] - s * p[1])),
                                            static_cast<std::int8_t>(std::lround(s * p[0] + c * p[1])),
                                            static_cast<std::int8_t>(std::lround(c * p[2] - s * p[3])),
                                            static_cast<std::int8_t>(std::lround(s * p[2] + c * p[3]))};
      }
    }
    return t;
  }();
  return table;
}

GrayImage downscale(const GrayImage &src, float factor) {
  GrayImage out;
  out.width = std::max(1, static_cast<int>(std::lround(src.width / factor)));
  out.height = std::max(1, static_cast<int>(std::lround(src.height / factor)));
  out.px.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height));
  const float sx = static_cast<float>(src.width) / static_cast<float>(out.width);
  const float sy = static_cast<float>(src.height) / static_cast<float>(out.height);
  for (int y = 0; y < out.height; ++y) {
    const float fy = std::clamp((y + 0.5f) * sy - 0.5f, 0.0f, static_cast<float>(src.height - 1));
    const int y0 = static_cast<int>(fy);
    const int y1 = std::min(y0 + 1, src.height - 1);
    const float ay = fy - static_cast<float>(y0);
    for (int x = 0; x < out.width; ++x) {
      const float fx = std::clamp((x + 0.5f) * sx - 0.5f, 0.0f, static_cast<float>(src.width - 1));
      const int x0 = static_cast<int>(fx);
      const int x1 = std::min(x0 + 1, src.width - 1);
      const float ax = fx - static_cast<float>(x0);
      auto at = [&](int xx, int yy) {
        return static_cast<float>(src.px[static_cast<std::size_t>(yy) * static_cast<std::size_t>(src.width) +
                                         static_cast<std::size_t>(xx)]);
      };
      const float top = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * ax;
      const float bottom = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * ax;
      out.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) + static_cast<std::size_t>(x)] =
          static_cast<std::uint8_t>(std::lround(std::clamp(top + (bottom - top) * ay, 0.0f, 255.0f)));
    }
  }
  return out;
}

GrayImage smooth(const GrayImage &src) {
  GrayImage tmp = src;
  GrayImage out = src;
  const int w = src.width;
  const int h = src.height;
  for (int pass = 0; pass < 2; ++pass) {
    const GrayImage &in = pass == 0 ? src : out;
    for (int y = 0; y < h; ++y) {
      const std::uint8_t *row = in.px.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
      std::uint8_t *o = tmp.px.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
      for (int x = 0; x < w; ++x) {
        const int a = row[std::max(x - 2, 0)];
        const int b = row[std::max(x - 1, 0)];
        const int c = row[x];
        const int d = row[std::min(x + 1, w - 1)];
        const int e = row[std::min(x + 2, w - 1)];
        o[x] = static_cast<std::uint8_t>((a + 4 * b + 6 * c + 4 * d + e + 8) >> 4);
      }
    }
    for (int y = 0; y < h; ++y) {
      std::uint8_t *o = out.px.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
      auto row = [&](int yy) {
        return tmp.px.data() + static_cast<std::size_t>(std::clamp(yy, 0, h - 1)) * static_cast<std::size_t>(w);
      };
      const std::uint8_t *r0 = row(y - 2);
      const std::uint8_t *r1 = row(y - 1);
      const std::uint8_t *r2 = row(y);
      const std::uint8_t *r3 = row(y + 1);
      const std::uint8_t *r4 = row(y + 2);
      for (int x = 0; x < w; ++x) {
        o[x] = static_cast<std::uint8_t>((r0[x] + 4 * r1[x] + 6 * r2[x] + 4 * r3[x] + r4[x] + 8) >> 4);
      }
    }
  }
  return out;
}

bool fast9(const std::uint8_t *p, const int *offsets, int threshold) {
  const int c = *p;
  const int hi = c + threshold;
  const int lo = c - threshold;
  int bright = 0;
  int dark = 0;
  for (int k = 0; k < 16; k += 4) {
    const int v = p[offsets[k]];
    bright += v > hi;
    dark += v < lo;
  }
  if (bright < 2 && dark < 2) {
    return false;
  }
  std::uint32_t bm = 0;
  std::uint32_t dm = 0;
  for (int k = 0; k < 16; ++k) {
    const int v = p[offsets[k]];
    bm |= static_cast<std::uint32_t>(v > hi) << k;
    dm |= static_cast<std::uint32_t>(v < lo) << k;
  }
  auto run9 = [](std::uint32_t m) {
    std::uint32_t x = m | (m << 16);
    for (int i = 0; i < 8; ++i) {
      x &= x >> 1;
    }
    return (x & 0xFFFFu) != 0;
  };
  return run9(bm) || run9(dm);
}

float harris(const GrayImage &img, int x, int y) {
  const int w = img.width;
  double a = 0.0;
  double b = 0.0;
  double c = 0.0;
  for (int dy = -3; dy <= 3; ++dy) {
    const std::uint8_t *row = img.px.data() + static_cast<std::size_t>(y + dy) * static_cast<std::size_t>(w);
    const std::uint8_t *up = row - w;
    const std::uint8_t *down = row + w;
    for (int dx = -3; dx <= 3; ++dx) {
      const int xx = x + dx;
      const double ix = (static_cast<int>(row[xx + 1]) - static_cast<int>(row[xx - 1])) * 2 +
                        (static_cast<int>(up[xx + 1]) - static_cast<int>(up[xx - 1])) +
                        (static_cast<int>(down[xx + 1]) - static_cast<int>(down[xx - 1]));
      const double iy = (static_cast<int>(down[xx]) - static_cast<int>(up[xx])) * 2 +
                        (static_cast<int>(down[xx - 1]) - static_cast<int>(up[xx - 1])) +
                        (static_cast<int>(down[xx + 1]) - static_cast<int>(up[xx + 1]));
      a += ix * ix;
      b += iy * iy;
      c += ix * iy;
    }
  }
  const double k = 1.0 / (49.0 * 64.0 * 255.0 * 255.0);
  a *= k;
  b *= k;
  c *= k;
  return static_cast<float>((a * b - c * c) - 0.04 * (a + b) * (a + b));
}

float orientation(const GrayImage &img, int x, int y) {
  const int w = img.width;
  double m10 = 0.0;
  double m01 = 0.0;
  for (int dy = -kOrientRadius; dy <= kOrientRadius; ++dy) {
    const int span = static_cast<int>(std::sqrt(static_cast<double>(kOrientRadius * kOrientRadius - dy * dy)));
    const std::uint8_t *row = img.px.data() + static_cast<std::size_t>(y + dy) * static_cast<std::size_t>(w);
    for (int dx = -span; dx <= span; ++dx) {
      const double v = row[x + dx];
      m10 += dx * v;
      m01 += dy * v;
    }
  }
  return static_cast<float>(std::atan2(m01, m10));
}

struct Candidate {
  int x;
  int y;
  float score;
};

void detect_level(const GrayImage &img, const GrayImage &smoothed, int level, float level_scale, int budget,
                  const FeatureParams &params, FeatureSet &out) {
  const int w = img.width;
  const int h = img.height;
  if (w <= 2 * kBorder || h <= 2 * kBorder || budget <= 0) {
    return;
  }
  int offsets[16];
  for (int k = 0; k < 16; ++k) {
    offsets[k] = kCircle[k][1] * w + kCircle[k][0];
  }
  std::vector<float> score(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0.0f);
  std::vector<Candidate> cands;
  int threshold = params.fast_threshold;
  for (int attempt = 0; attempt < 3; ++attempt) {
    cands.clear();
    for (int y = kBorder; y < h - kBorder; ++y) {
      const std::uint8_t *row = img.px.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
      for (int x = kBorder; x < w - kBorder; ++x) {
        if (fast9(row + x, offsets, threshold)) {
          cands.push_back({x, y, 0.0f});
        }
      }
    }
    if (static_cast<int>(cands.size()) >= budget * 2 || threshold <= 6) {
      break;
    }
    threshold = std::max(6, threshold / 2);
  }
  for (Candidate &c : cands) {
    c.score = harris(img, c.x, c.y);
    score[static_cast<std::size_t>(c.y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(c.x)] = c.score;
  }
  std::vector<Candidate> kept;
  for (const Candidate &c : cands) {
    if (c.score <= 0.0f) {
      continue;
    }
    bool peak = true;
    for (int dy = -1; dy <= 1 && peak; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        if (dx == 0 && dy == 0) {
          continue;
        }
        const float v =
            score[static_cast<std::size_t>(c.y + dy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(c.x + dx)];
        const bool before = dy < 0 || (dy == 0 && dx < 0);
        if (before ? v >= c.score : v > c.score) {
          peak = false;
          break;
        }
      }
    }
    if (peak) {
      kept.push_back(c);
    }
  }
  std::vector<std::size_t> order(kept.size());
  std::iota(order.begin(), order.end(), 0);
  std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return kept[a].score > kept[b].score; });
  const int grid = std::max(1, params.grid);
  const int cap = std::max(2, (2 * budget) / (grid * grid) + 1);
  std::vector<int> used(static_cast<std::size_t>(grid * grid), 0);
  const PatternBins &pat = pattern();
  int taken = 0;
  for (std::size_t oi : order) {
    if (taken >= budget) {
      break;
    }
    const Candidate &c = kept[oi];
    const int gx = std::min(grid - 1, c.x * grid / w);
    const int gy = std::min(grid - 1, c.y * grid / h);
    int &n = used[static_cast<std::size_t>(gy * grid + gx)];
    if (n >= cap) {
      continue;
    }
    ++n;
    ++taken;
    float ox = 0.0f;
    float oy = 0.0f;
    {
      float r[3][3];
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          r[dy + 1][dx + 1] = harris(img, c.x + dx, c.y + dy);
        }
      }
      const double gxv = (r[1][2] - r[1][0]) * 0.5;
      const double gyv = (r[2][1] - r[0][1]) * 0.5;
      const double hxx = r[1][2] - 2.0 * r[1][1] + r[1][0];
      const double hyy = r[2][1] - 2.0 * r[1][1] + r[0][1];
      const double hxy = (r[2][2] - r[2][0] - r[0][2] + r[0][0]) * 0.25;
      const double det = hxx * hyy - hxy * hxy;
      if (det > 1e-30 && hxx < 0) {
        const double sx = -(hyy * gxv - hxy * gyv) / det;
        const double sy = -(hxx * gyv - hxy * gxv) / det;
        if (std::fabs(sx) <= 0.75 && std::fabs(sy) <= 0.75) {
          ox = static_cast<float>(std::clamp(sx, -0.5, 0.5));
          oy = static_cast<float>(std::clamp(sy, -0.5, 0.5));
        }
      }
    }
    const float angle = orientation(img, c.x, c.y);
    float a = angle < 0 ? angle + 2.0f * kPi : angle;
    int bin = static_cast<int>(std::lround(a / (2.0f * kPi) * kAngleBins)) % kAngleBins;
    const auto &pairs = pat.bins[bin];
    Descriptor d{};
    const std::uint8_t *center =
        smoothed.px.data() + static_cast<std::size_t>(c.y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(c.x);
    for (int i = 0; i < kPairs; ++i) {
      const auto &p = pairs[static_cast<std::size_t>(i)];
      const int v1 = center[p[1] * w + p[0]];
      const int v2 = center[p[3] * w + p[2]];
      if (v1 < v2) {
        d[static_cast<std::size_t>(i >> 6)] |= std::uint64_t{1} << (i & 63);
      }
    }
    Keypoint k;
    k.x = (static_cast<float>(c.x) + ox + 0.5f) * level_scale - 0.5f;
    k.y = (static_cast<float>(c.y) + oy + 0.5f) * level_scale - 0.5f;
    k.angle = angle;
    k.response = c.score;
    k.level = level;
    out.points.push_back(k);
    out.descriptors.push_back(d);
  }
}

int hamming(const Descriptor &a, const Descriptor &b) {
  return __builtin_popcountll(a[0] ^ b[0]) + __builtin_popcountll(a[1] ^ b[1]) + __builtin_popcountll(a[2] ^ b[2]) +
         __builtin_popcountll(a[3] ^ b[3]);
}

void best_two(const FeatureSet &q, const FeatureSet &t, std::vector<int> &best, std::vector<int> &d1,
              std::vector<int> &d2) {
  const std::size_t n = q.descriptors.size();
  best.assign(n, -1);
  d1.assign(n, 1 << 20);
  d2.assign(n, 1 << 20);
  for (std::size_t i = 0; i < n; ++i) {
    const Descriptor &a = q.descriptors[i];
    int b1 = 1 << 20;
    int b2 = 1 << 20;
    int bi = -1;
    for (std::size_t j = 0; j < t.descriptors.size(); ++j) {
      const int d = hamming(a, t.descriptors[j]);
      if (d < b1) {
        b2 = b1;
        b1 = d;
        bi = static_cast<int>(j);
      } else if (d < b2) {
        b2 = d;
      }
    }
    best[i] = bi;
    d1[i] = b1;
    d2[i] = b2;
  }
}

}

FeatureSet detect_features(const GrayImage &image, const FeatureParams &params) {
  FeatureSet out;
  if (image.width <= 0 || image.height <= 0) {
    return out;
  }
  const int levels = std::max(1, params.levels);
  std::vector<double> share(static_cast<std::size_t>(levels));
  double total = 0.0;
  for (int l = 0; l < levels; ++l) {
    share[static_cast<std::size_t>(l)] = std::pow(1.0 / (params.scale * params.scale), l);
    total += share[static_cast<std::size_t>(l)];
  }
  GrayImage level = image;
  for (int l = 0; l < levels; ++l) {
    if (l > 0) {
      level = downscale(level, params.scale);
    }
    const float level_scale = static_cast<float>(image.width) / static_cast<float>(level.width);
    const int budget = static_cast<int>(std::lround(params.max_points * share[static_cast<std::size_t>(l)] / total));
    const GrayImage smoothed = smooth(level);
    detect_level(level, smoothed, l, level_scale, budget, params, out);
    if (level.width < 4 * kBorder || level.height < 4 * kBorder) {
      break;
    }
  }
  return out;
}

std::vector<FeatureMatch> match_features(const FeatureSet &a, const FeatureSet &b, float ratio, int max_distance) {
  std::vector<FeatureMatch> out;
  if (a.descriptors.empty() || b.descriptors.size() < 2) {
    return out;
  }
  std::vector<int> ab;
  std::vector<int> ad1;
  std::vector<int> ad2;
  std::vector<int> ba;
  std::vector<int> bd1;
  std::vector<int> bd2;
  best_two(a, b, ab, ad1, ad2);
  best_two(b, a, ba, bd1, bd2);
  for (std::size_t i = 0; i < ab.size(); ++i) {
    const int j = ab[i];
    if (j < 0 || ad1[i] > max_distance || static_cast<float>(ad1[i]) >= ratio * static_cast<float>(ad2[i])) {
      continue;
    }
    if (ba[static_cast<std::size_t>(j)] != static_cast<int>(i)) {
      continue;
    }
    out.push_back({static_cast<int>(i), j, ad1[i]});
  }
  return out;
}

}
