#include "editor/operators/paint/content_aware.hpp"

#include "content_aware_internal.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/kernels/hash.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

namespace editor {

namespace content_aware_internal {

namespace {

float luma(const Level &l, int x, int y) {
  x = std::clamp(x, 0, l.w - 1);
  y = std::clamp(y, 0, l.h - 1);
  const float *p = &l.img[l.at(x, y) * kChannels];
  return luma601(p[0], p[1], p[2]);
}

void feature_at(Level &l, int x, int y) {
  const std::size_t i = l.at(x, y);
  float *f = &l.feat[i * kFeatures];
  const float *c = &l.img[i * kChannels];
  for (int k = 0; k < 4; ++k) {
    f[k] = c[k];
  }
  f[4] = kGradientWeight * 0.5f * (luma(l, x + 1, y) - luma(l, x - 1, y));
  f[5] = kGradientWeight * 0.5f * (luma(l, x, y + 1) - luma(l, x, y - 1));
  f[6] = l.texture * c[4];
  f[7] = l.texture * c[5];
}

}

void features(Level &l, bool all) {
  l.feat.resize(static_cast<std::size_t>(l.w) * l.h * kFeatures);
  if (!all) {
    for (int p : l.targets) {
      feature_at(l, p % l.w, p / l.w);
    }
    return;
  }
  for (int y = 0; y < l.h; ++y) {
    for (int x = 0; x < l.w; ++x) {
      feature_at(l, x, y);
    }
  }
}

}

namespace {

using namespace content_aware_internal;

constexpr int kMinLevelSide = 24;

void texture_channels(Level &l, ThreadPool &pool) {
  const int w = l.w;
  const int h = l.h;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::vector<float> lum(n);
  for (std::size_t i = 0; i < n; ++i) {
    const float *c = &l.img[i * kChannels];
    lum[i] = luma601(c[0], c[1], c[2]);
  }
  std::vector<float> edge(n * 3, 0.0f);
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    for (int x = 0; x < w; ++x) {
      const int xl = std::max(0, x - 1);
      const int xr = std::min(w - 1, x + 1);
      const int yu = std::max(0, y - 1);
      const int yd = std::min(h - 1, y + 1);
      if (l.hole[l.at(x, y)] || l.hole[l.at(xl, y)] || l.hole[l.at(xr, y)] || l.hole[l.at(x, yu)] ||
          l.hole[l.at(x, yd)]) {
        continue;
      }
      float *e = &edge[l.at(x, y) * 3];
      e[0] = 0.5f * std::fabs(lum[l.at(xr, y)] - lum[l.at(xl, y)]);
      e[1] = 0.5f * std::fabs(lum[l.at(x, yd)] - lum[l.at(x, yu)]);
      e[2] = 1.0f;
    }
  });
  std::vector<float> rows(n * 3, 0.0f);
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    for (int x = 0; x < w; ++x) {
      float s[3] = {0, 0, 0};
      for (int xx = std::max(0, x - kTextureRadius); xx <= std::min(w - 1, x + kTextureRadius); ++xx) {
        const float *e = &edge[l.at(xx, y) * 3];
        s[0] += e[0];
        s[1] += e[1];
        s[2] += e[2];
      }
      float *o = &rows[l.at(x, y) * 3];
      o[0] = s[0];
      o[1] = s[1];
      o[2] = s[2];
    }
  });
  pool.parallel_for(static_cast<std::size_t>(h), [&](std::size_t yy) {
    const int y = static_cast<int>(yy);
    for (int x = 0; x < w; ++x) {
      float s[3] = {0, 0, 0};
      for (int ty = std::max(0, y - kTextureRadius); ty <= std::min(h - 1, y + kTextureRadius); ++ty) {
        const float *e = &rows[l.at(x, ty) * 3];
        s[0] += e[0];
        s[1] += e[1];
        s[2] += e[2];
      }
      float *c = &l.img[l.at(x, y) * kChannels];
      c[4] = s[2] > 0.0f ? s[0] / s[2] : 0.0f;
      c[5] = s[2] > 0.0f ? s[1] / s[2] : 0.0f;
    }
  });
}

Level downsample(const Level &f) {
  Level c;
  c.w = (f.w + 1) / 2;
  c.h = (f.h + 1) / 2;
  c.img.assign(static_cast<std::size_t>(c.w) * c.h * kChannels, 0.0f);
  c.hole.assign(static_cast<std::size_t>(c.w) * c.h, 0);
  if (!f.allow.empty()) {
    c.allow.assign(static_cast<std::size_t>(c.w) * c.h, 0);
    for (int y = 0; y < f.h; ++y) {
      for (int x = 0; x < f.w; ++x) {
        if (f.allow[f.at(x, y)]) {
          c.allow[c.at(x / 2, y / 2)] = 1;
        }
      }
    }
  }
  for (int y = 0; y < c.h; ++y) {
    for (int x = 0; x < c.w; ++x) {
      float sum[kChannels] = {};
      int n = 0;
      int seen = 0;
      for (int dy = 0; dy < 2; ++dy) {
        for (int dx = 0; dx < 2; ++dx) {
          const int fx = 2 * x + dx;
          const int fy = 2 * y + dy;
          if (fx >= f.w || fy >= f.h) {
            continue;
          }
          ++seen;
          const std::size_t i = f.at(fx, fy);
          if (f.hole[i]) {
            continue;
          }
          for (int k = 0; k < kChannels; ++k) {
            sum[k] += f.img[i * kChannels + k];
          }
          ++n;
        }
      }
      const std::size_t o = c.at(x, y);
      if (n == 0 && seen > 0) {
        c.hole[o] = 1;
        continue;
      }
      for (int k = 0; k < kChannels; ++k) {
        c.img[o * kChannels + k] = sum[k] / static_cast<float>(std::max(n, 1));
      }
    }
  }
  return c;
}

void prepare(Level &l, int r) {
  const std::size_t n = static_cast<std::size_t>(l.w) * l.h;
  std::vector<int> row_near(n, 0);
  for (int y = 0; y < l.h; ++y) {
    int last = -1000000;
    for (int x = 0; x < l.w; ++x) {
      if (l.hole[l.at(x, y)]) {
        last = x;
      }
      row_near[l.at(x, y)] = last;
    }
  }
  std::vector<std::uint8_t> near_x(n, 0);
  for (int y = 0; y < l.h; ++y) {
    int next = 1000000;
    for (int x = l.w - 1; x >= 0; --x) {
      if (l.hole[l.at(x, y)]) {
        next = x;
      }
      const int prev = row_near[l.at(x, y)];
      near_x[l.at(x, y)] = (x - prev <= r || next - x <= r) ? 1 : 0;
    }
  }
  l.target.assign(n, 0);
  l.center_ok.assign(n, 0);
  l.targets.clear();
  l.centers.clear();
  for (int y = 0; y < l.h; ++y) {
    for (int x = 0; x < l.w; ++x) {
      bool near = false;
      for (int dy = -r; dy <= r && !near; ++dy) {
        const int yy = y + dy;
        if (yy >= 0 && yy < l.h && near_x[l.at(x, yy)]) {
          near = true;
        }
      }
      const std::size_t i = l.at(x, y);
      if (near) {
        l.target[i] = 1;
        l.targets.push_back(static_cast<int>(i));
      } else if (x >= r && y >= r && x < l.w - r && y < l.h - r && (l.allow.empty() || l.allow[i])) {
        l.center_ok[i] = 1;
        l.centers.push_back(static_cast<int>(i));
      }
    }
  }
  l.holes.clear();
  for (std::size_t i = 0; i < n; ++i) {
    if (l.hole[i]) {
      l.holes.push_back(static_cast<int>(i));
    }
  }
  const int bands = (l.h + kBand - 1) / kBand;
  l.band_start.assign(static_cast<std::size_t>(bands) + 1, l.targets.size());
  std::size_t k = 0;
  for (int b = 0; b < bands; ++b) {
    while (k < l.targets.size() && l.targets[k] / l.w < b * kBand) {
      ++k;
    }
    l.band_start[static_cast<std::size_t>(b)] = k;
  }
}

void diffuse_fill(Level &l) {
  std::vector<std::uint8_t> known(l.hole.size());
  for (std::size_t i = 0; i < known.size(); ++i) {
    known[i] = l.hole[i] ? 0 : 1;
  }
  bool changed = true;
  while (changed) {
    changed = false;
    std::vector<std::uint8_t> next = known;
    for (int y = 0; y < l.h; ++y) {
      for (int x = 0; x < l.w; ++x) {
        const std::size_t i = l.at(x, y);
        if (known[i]) {
          continue;
        }
        float sum[kChannels] = {};
        int n = 0;
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            const int xx = x + dx;
            const int yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= l.w || yy >= l.h || !known[l.at(xx, yy)]) {
              continue;
            }
            for (int k = 0; k < kChannels; ++k) {
              sum[k] += l.img[l.at(xx, yy) * kChannels + k];
            }
            ++n;
          }
        }
        if (n > 0) {
          for (int k = 0; k < kChannels; ++k) {
            l.img[i * kChannels + k] = sum[k] / static_cast<float>(n);
          }
          next[i] = 1;
          changed = true;
        }
      }
    }
    known.swap(next);
  }
}

class Matcher {
public:
  Matcher(Level &l, int r, std::uint32_t seed, ThreadPool &pool) : l_(l), r_(r), seed_(seed), pool_(pool) {
    nnf_.assign(l.img.size() / 4, -1);
    dist_.assign(nnf_.size(), std::numeric_limits<float>::max());
  }

  std::vector<int> &nnf() { return nnf_; }

  void set_known(std::vector<std::uint8_t> *known) { known_ = known; }

  void set_winners(std::vector<int> *winners) {
    winners_ = winners;
    if (winners_) {
      winners_->assign(l_.holes.size(), -1);
    }
  }

  template <typename F> void each_target(const F &fn) {
    constexpr std::size_t kChunk = 256;
    const std::size_t count = l_.targets.size();
    pool_.parallel_for((count + kChunk - 1) / kChunk, [&](std::size_t chunk) {
      const std::size_t end = std::min(count, (chunk + 1) * kChunk);
      for (std::size_t k = chunk * kChunk; k < end; ++k) {
        fn(k);
      }
    });
  }

  void randomize(std::uint32_t round) {
    each_target([&](std::size_t k) {
      const int p = l_.targets[k];
      if (nnf_[static_cast<std::size_t>(p)] < 0 ||
          !l_.center_ok[static_cast<std::size_t>(nnf_[static_cast<std::size_t>(p)])]) {
        nnf_[static_cast<std::size_t>(p)] = random_center(static_cast<std::uint32_t>(p), round);
      }
      dist_[static_cast<std::size_t>(p)] =
          distance(p, nnf_[static_cast<std::size_t>(p)], std::numeric_limits<float>::max());
    });
  }

  void search(int pass) {
    const int bands = (l_.h + kBand - 1) / kBand;
    pool_.parallel_for(static_cast<std::size_t>(bands), [&](std::size_t b) {
      const int y0 = static_cast<int>(b) * kBand;
      const int y1 = std::min(l_.h, y0 + kBand);
      const bool forward = pass % 2 == 0;
      const int step = forward ? 1 : -1;
      const std::size_t from = l_.band_start[b];
      const std::size_t to = l_.band_start[b + 1];
      for (std::size_t j = 0; j < to - from; ++j) {
        const int p = l_.targets[forward ? from + j : to - 1 - j];
        const int x = p % l_.w;
        const int y = p / l_.w;
        improve(p, x - step, y, y0, y1, step, 0);
        improve(p, x, y - step, y0, y1, 0, step);
        random_search(p, static_cast<std::uint32_t>(pass));
      }
    });
  }

  float sigma2() const {
    std::vector<float> d;
    d.reserve(l_.targets.size());
    for (int p : l_.targets) {
      if (dist_[static_cast<std::size_t>(p)] < std::numeric_limits<float>::max()) {
        d.push_back(dist_[static_cast<std::size_t>(p)]);
      }
    }
    if (d.empty()) {
      return 1.0f;
    }
    std::nth_element(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(d.size() / 4), d.end());
    return std::max(d[d.size() / 4], 1e-6f);
  }

  void vote(bool winner = false) {
    const float s2 = sigma2();
    weight_.resize(nnf_.size());
    each_target([&](std::size_t k) {
      const std::size_t p = static_cast<std::size_t>(l_.targets[k]);
      weight_[p] = static_cast<float>(std::exp(-static_cast<double>(dist_[p]) / (2.0 * s2)));
    });
    const std::size_t holes = l_.holes.size();
    std::vector<float> fresh(holes * kChannels);
    std::vector<std::uint8_t> got(holes, 0);
    constexpr std::size_t kChunk = 1024;
    pool_.parallel_for((holes + kChunk - 1) / kChunk, [&](std::size_t chunk) {
      const std::size_t end = std::min(holes, (chunk + 1) * kChunk);
      for (std::size_t h = chunk * kChunk; h < end; ++h) {
        const int q = l_.holes[h];
        const int x = q % l_.w;
        const int y = q / l_.w;
        double acc[kChannels] = {};
        double plain[kChannels] = {};
        double wsum = 0;
        int count = 0;
        double best = -1;
        for (int dy = -r_; dy <= r_; ++dy) {
          for (int dx = -r_; dx <= r_; ++dx) {
            const int px = x - dx;
            const int py = y - dy;
            if (px < 0 || py < 0 || px >= l_.w || py >= l_.h) {
              continue;
            }
            const std::size_t p = l_.at(px, py);
            const int s = nnf_[p];
            if (s < 0 || (known_ && dist_[p] == std::numeric_limits<float>::max())) {
              continue;
            }
            const double w = weight_[p];
            const std::size_t si = l_.at(s % l_.w + dx, s / l_.w + dy);
            if (winner) {
              if (w > best) {
                best = w;
                for (int k = 0; k < kChannels; ++k) {
                  acc[k] = l_.img[si * kChannels + k];
                }
                wsum = 1;
                if (winners_) {
                  (*winners_)[h] = static_cast<int>(si);
                }
              }
              continue;
            }
            for (int k = 0; k < kChannels; ++k) {
              acc[k] += w * l_.img[si * kChannels + k];
              plain[k] += l_.img[si * kChannels + k];
            }
            wsum += w;
            ++count;
          }
        }
        if (wsum > 0) {
          for (int k = 0; k < kChannels; ++k) {
            fresh[h * kChannels + k] = static_cast<float>(acc[k] / wsum);
          }
          got[h] = 1;
        } else if (count > 0) {
          for (int k = 0; k < kChannels; ++k) {
            fresh[h * kChannels + k] = static_cast<float>(plain[k] / count);
          }
          got[h] = 1;
        }
      }
    });
    for (std::size_t h = 0; h < holes; ++h) {
      if (!got[h]) {
        continue;
      }
      const std::size_t q = static_cast<std::size_t>(l_.holes[h]);
      for (int k = 0; k < kChannels; ++k) {
        l_.img[q * kChannels + k] = fresh[h * kChannels + k];
      }
      if (known_) {
        (*known_)[q] = 1;
      }
    }
    features(l_, false);
    each_target([&](std::size_t k) {
      const int p = l_.targets[k];
      dist_[static_cast<std::size_t>(p)] =
          distance(p, nnf_[static_cast<std::size_t>(p)], std::numeric_limits<float>::max());
    });
  }

private:
  int random_center(std::uint32_t p, std::uint32_t round) const {
    return l_.centers[hash3(p, round, seed_) % l_.centers.size()];
  }

  float distance(int p, int s, float bound) const {
    const int px = p % l_.w;
    const int py = p / l_.w;
    const int sx = s % l_.w;
    const int sy = s / l_.w;
    const int dx0 = std::max(-r_, -px);
    const int dx1 = std::min(r_, l_.w - 1 - px);
    float lanes[kFeatures] = {};
    int n = 0;
    const float limit = bound * static_cast<float>((2 * r_ + 1) * (2 * r_ + 1));
    for (int dy = -r_; dy <= r_; ++dy) {
      const int y = py + dy;
      if (y < 0 || y >= l_.h) {
        continue;
      }
      const float *a = &l_.feat[l_.at(px + dx0, y) * kFeatures];
      const float *b = &l_.feat[l_.at(sx + dx0, sy + dy) * kFeatures];
      if (known_) {
        const std::uint8_t *known = &(*known_)[l_.at(px + dx0, y)];
        for (int dx = 0; dx <= dx1 - dx0; ++dx) {
          if (!known[dx]) {
            continue;
          }
          for (int k = 0; k < kFeatures; ++k) {
            const float e = a[dx * kFeatures + k] - b[dx * kFeatures + k];
            lanes[k] += e * e;
          }
          ++n;
        }
      } else {
        for (int dx = 0; dx <= dx1 - dx0; ++dx) {
          for (int k = 0; k < kFeatures; ++k) {
            const float e = a[dx * kFeatures + k] - b[dx * kFeatures + k];
            lanes[k] += e * e;
          }
        }
        n += dx1 - dx0 + 1;
      }
      float sum = 0;
      for (int k = 0; k < kFeatures; ++k) {
        sum += lanes[k];
      }
      if (sum > limit) {
        return std::numeric_limits<float>::max();
      }
    }
    if (n == 0 || (known_ && n * 3 < (2 * r_ + 1) * (2 * r_ + 1))) {
      return std::numeric_limits<float>::max();
    }
    float sum = 0;
    for (int k = 0; k < kFeatures; ++k) {
      sum += lanes[k];
    }
    return sum / static_cast<float>(n);
  }

  void try_candidate(int p, int s) {
    if (s < 0 || static_cast<std::size_t>(s) >= l_.center_ok.size() || !l_.center_ok[static_cast<std::size_t>(s)] ||
        s == nnf_[static_cast<std::size_t>(p)]) {
      return;
    }
    const float d = distance(p, s, dist_[static_cast<std::size_t>(p)]);
    if (d < dist_[static_cast<std::size_t>(p)]) {
      dist_[static_cast<std::size_t>(p)] = d;
      nnf_[static_cast<std::size_t>(p)] = s;
    }
  }

  void improve(int p, int nx, int ny, int y0, int y1, int ox, int oy) {
    if (nx < 0 || ny < y0 || nx >= l_.w || ny >= y1) {
      return;
    }
    const std::size_t n = l_.at(nx, ny);
    if (!l_.target[n] || nnf_[n] < 0) {
      return;
    }
    const int s = nnf_[n];
    const int sx = s % l_.w + ox;
    const int sy = s / l_.w + oy;
    if (sx < 0 || sy < 0 || sx >= l_.w || sy >= l_.h) {
      return;
    }
    try_candidate(p, static_cast<int>(l_.at(sx, sy)));
  }

  void random_search(int p, std::uint32_t pass) {
    const int s = nnf_[static_cast<std::size_t>(p)];
    if (s < 0) {
      return;
    }
    const int bx = s % l_.w;
    const int by = s / l_.w;
    std::uint32_t k = 0;
    for (int radius = std::max(l_.w, l_.h); radius >= 1; radius /= 2, ++k) {
      const std::uint32_t h = hash3(static_cast<std::uint32_t>(p), pass * 64 + k, seed_ ^ 0xA5A5A5A5u);
      const int x = bx + static_cast<int>(h % static_cast<std::uint32_t>(2 * radius + 1)) - radius;
      const int y = by + static_cast<int>((h >> 16) % static_cast<std::uint32_t>(2 * radius + 1)) - radius;
      if (x < 0 || y < 0 || x >= l_.w || y >= l_.h) {
        continue;
      }
      try_candidate(p, static_cast<int>(l_.at(x, y)));
    }
    try_candidate(p, random_center(static_cast<std::uint32_t>(p), pass + 1000));
  }

  Level &l_;
  int r_;
  std::uint32_t seed_;
  ThreadPool &pool_;
  std::vector<std::uint8_t> *known_ = nullptr;
  std::vector<int> *winners_ = nullptr;
  std::vector<float> weight_;
  std::vector<int> nnf_;
  std::vector<float> dist_;
};

struct Membrane {
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> free;
  std::vector<float> rhs;
  std::vector<float> c;

  std::size_t at(int x, int y) const { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x; }
};

void relax_membrane(Membrane &m, int iterations, ThreadPool &pool) {
  const float omega = 1.8f;
  for (int it = 0; it < iterations; ++it) {
    for (int colour = 0; colour < 2; ++colour) {
      pool.parallel_for(static_cast<std::size_t>(m.h), [&](std::size_t yy) {
        const int y = static_cast<int>(yy);
        for (int x = (y + colour) % 2; x < m.w; x += 2) {
          const std::size_t i = m.at(x, y);
          if (!m.free[i]) {
            continue;
          }
          float sum[4] = {0, 0, 0, 0};
          int deg = 0;
          const auto add = [&](int nx, int ny) {
            if (nx < 0 || ny < 0 || nx >= m.w || ny >= m.h) {
              return;
            }
            const float *n = &m.c[m.at(nx, ny) * 4];
            for (int k = 0; k < 4; ++k) {
              sum[k] += n[k];
            }
            ++deg;
          };
          add(x - 1, y);
          add(x + 1, y);
          add(x, y - 1);
          add(x, y + 1);
          if (deg == 0) {
            continue;
          }
          for (int k = 0; k < 4; ++k) {
            const float target = (sum[k] + m.rhs[i * 4 + k]) / static_cast<float>(deg);
            m.c[i * 4 + k] += omega * (target - m.c[i * 4 + k]);
          }
        }
      });
    }
  }
}

void solve_membrane(Membrane &m, ThreadPool &pool) {
  const auto count = std::count(m.free.begin(), m.free.end(), static_cast<std::uint8_t>(1));
  if (count == 0) {
    return;
  }
  if (std::min(m.w, m.h) >= 16 && count >= 64) {
    Membrane c;
    c.w = (m.w + 1) / 2;
    c.h = (m.h + 1) / 2;
    c.free.assign(static_cast<std::size_t>(c.w) * c.h, 0);
    c.rhs.assign(c.free.size() * 4, 0.0f);
    c.c.assign(c.free.size() * 4, 0.0f);
    for (int y = 0; y < c.h; ++y) {
      for (int x = 0; x < c.w; ++x) {
        bool all = true;
        float sum[4] = {0, 0, 0, 0};
        float fixed[4] = {0, 0, 0, 0};
        int held = 0;
        for (int dy = 0; dy < 2; ++dy) {
          for (int dx = 0; dx < 2; ++dx) {
            const int fx = 2 * x + dx;
            const int fy = 2 * y + dy;
            if (fx >= m.w || fy >= m.h) {
              continue;
            }
            const std::size_t i = m.at(fx, fy);
            all = all && m.free[i];
            for (int k = 0; k < 4; ++k) {
              sum[k] += m.rhs[i * 4 + k];
            }
            if (!m.free[i]) {
              for (int k = 0; k < 4; ++k) {
                fixed[k] += m.c[i * 4 + k];
              }
              ++held;
            }
          }
        }
        const std::size_t o = c.at(x, y);
        c.free[o] = all ? 1 : 0;
        for (int k = 0; k < 4; ++k) {
          c.rhs[o * 4 + k] = all ? sum[k] : 0.0f;
          c.c[o * 4 + k] = held > 0 ? fixed[k] / static_cast<float>(held) : 0.0f;
        }
      }
    }
    solve_membrane(c, pool);
    for (int y = 0; y < m.h; ++y) {
      for (int x = 0; x < m.w; ++x) {
        const std::size_t i = m.at(x, y);
        if (!m.free[i]) {
          continue;
        }
        const std::size_t o = c.at(std::min(x / 2, c.w - 1), std::min(y / 2, c.h - 1));
        for (int k = 0; k < 4; ++k) {
          m.c[i * 4 + k] = c.c[o * 4 + k];
        }
      }
    }
    relax_membrane(m, 24, pool);
    return;
  }
  relax_membrane(m, std::max(64, 4 * std::max(m.w, m.h)), pool);
}

template <typename Source>
void pin_boundary(const Level &l, Membrane &m, const std::vector<int> &hix, int x0, int y0, const Source &source) {
  std::vector<float> sum(m.c.size(), 0.0f);
  std::vector<int> count(m.free.size(), 0);
  for (int y = 0; y < m.h; ++y) {
    for (int x = 0; x < m.w; ++x) {
      const std::size_t i = m.at(x, y);
      if (!m.free[i]) {
        continue;
      }
      const float *fq = &l.img[l.at(x + x0, y + y0) * kChannels];
      const int nx[4] = {x - 1, x + 1, x, x};
      const int ny[4] = {y, y, y - 1, y + 1};
      for (int e = 0; e < 4; ++e) {
        if (nx[e] < 0 || ny[e] < 0 || nx[e] >= m.w || ny[e] >= m.h) {
          continue;
        }
        const std::size_t j = m.at(nx[e], ny[e]);
        float step[4];
        if (m.free[j] || !source(static_cast<std::size_t>(hix[i]), nx[e] - x, ny[e] - y, step)) {
          continue;
        }
        const float *fk = &l.img[l.at(nx[e] + x0, ny[e] + y0) * kChannels];
        for (int k = 0; k < 4; ++k) {
          sum[j * 4 + k] += fk[k] - step[k] - fq[k];
        }
        ++count[j];
      }
    }
  }
  std::vector<int> queue;
  for (std::size_t i = 0; i < m.free.size(); ++i) {
    if (count[i] > 0) {
      for (int k = 0; k < 4; ++k) {
        m.c[i * 4 + k] = sum[i * 4 + k] / static_cast<float>(count[i]);
      }
      queue.push_back(static_cast<int>(i));
    }
  }
  for (std::size_t head = 0; head < queue.size(); ++head) {
    const int i = queue[head];
    const int x = i % m.w;
    const int y = i / m.w;
    const int nx[4] = {x - 1, x + 1, x, x};
    const int ny[4] = {y, y, y - 1, y + 1};
    for (int e = 0; e < 4; ++e) {
      if (nx[e] < 0 || ny[e] < 0 || nx[e] >= m.w || ny[e] >= m.h) {
        continue;
      }
      const std::size_t j = m.at(nx[e], ny[e]);
      if (m.free[j] || count[j] != 0) {
        continue;
      }
      count[j] = -1;
      for (int k = 0; k < 4; ++k) {
        m.c[j * 4 + k] = m.c[static_cast<std::size_t>(i) * 4 + k];
      }
      queue.push_back(static_cast<int>(j));
    }
  }
}

template <typename Source>
void adapt_colours(Level &l, std::size_t count, const Source &source, float strength, bool seamless,
                   ThreadPool &pool) {
  if (l.holes.empty() || count != l.holes.size()) {
    return;
  }
  int x0 = l.w;
  int y0 = l.h;
  int x1 = -1;
  int y1 = -1;
  for (int q : l.holes) {
    x0 = std::min(x0, q % l.w);
    x1 = std::max(x1, q % l.w);
    y0 = std::min(y0, q / l.w);
    y1 = std::max(y1, q / l.w);
  }
  x0 = std::max(0, x0 - 1);
  y0 = std::max(0, y0 - 1);
  x1 = std::min(l.w - 1, x1 + 1);
  y1 = std::min(l.h - 1, y1 + 1);
  Membrane m;
  m.w = x1 - x0 + 1;
  m.h = y1 - y0 + 1;
  m.free.assign(static_cast<std::size_t>(m.w) * m.h, 0);
  m.rhs.assign(m.free.size() * 4, 0.0f);
  m.c.assign(m.free.size() * 4, 0.0f);
  std::vector<int> hix(m.free.size(), -1);
  for (std::size_t h = 0; h < l.holes.size(); ++h) {
    const int q = l.holes[h];
    const std::size_t i = m.at(q % l.w - x0, q / l.w - y0);
    m.free[i] = 1;
    hix[i] = static_cast<int>(h);
  }
  const auto guide = [&](int ax, int ay, int bx, int by, float *out) {
    const std::size_t ia = m.at(ax, ay);
    const std::size_t ib = m.at(bx, by);
    const float *fa = &l.img[l.at(ax + x0, ay + y0) * kChannels];
    const float *fb = &l.img[l.at(bx + x0, by + y0) * kChannels];
    for (int k = 0; k < 4; ++k) {
      out[k] = fb[k] - fa[k];
    }
    if (!m.free[ia] || !m.free[ib] || hix[ia] < 0) {
      return;
    }
    float step[4];
    if (source(static_cast<std::size_t>(hix[ia]), bx - ax, by - ay, step)) {
      for (int k = 0; k < 4; ++k) {
        out[k] = step[k];
      }
    }
  };
  for (int y = 0; y < m.h; ++y) {
    for (int x = 0; x < m.w; ++x) {
      const std::size_t i = m.at(x, y);
      if (!m.free[i]) {
        continue;
      }
      const float *fq = &l.img[l.at(x + x0, y + y0) * kChannels];
      float d[4];
      const auto edge = [&](int nx, int ny) {
        if (nx < 0 || ny < 0 || nx >= m.w || ny >= m.h) {
          return;
        }
        const float *fn = &l.img[l.at(nx + x0, ny + y0) * kChannels];
        if (nx > x || ny > y) {
          guide(x, y, nx, ny, d);
          for (int k = 0; k < 4; ++k) {
            m.rhs[i * 4 + k] += fn[k] - fq[k] - d[k];
          }
        } else {
          guide(nx, ny, x, y, d);
          for (int k = 0; k < 4; ++k) {
            m.rhs[i * 4 + k] += fn[k] - fq[k] + d[k];
          }
        }
      };
      edge(x - 1, y);
      edge(x + 1, y);
      edge(x, y - 1);
      edge(x, y + 1);
    }
  }
  if (seamless) {
    pin_boundary(l, m, hix, x0, y0, source);
  }
  solve_membrane(m, pool);
  for (int q : l.holes) {
    const std::size_t i = m.at(q % l.w - x0, q / l.w - y0);
    for (int k = 0; k < 4; ++k) {
      l.img[static_cast<std::size_t>(q) * kChannels + k] += m.c[i * 4 + k] * strength;
    }
  }
}

struct Timing {
  double search = 0;
  double vote = 0;
};

void run_plain(std::vector<Level> &levels, int r, const ContentAwareParams &params, ThreadPool &pool,
               std::vector<int> &winners, Timing &timing) {
  diffuse_fill(levels.back());
  features(levels.back(), true);
  std::vector<int> carried;
  for (std::size_t li = levels.size(); li-- > 0;) {
    Level &l = levels[li];
    if (l.centers.empty()) {
      continue;
    }
    if (!carried.empty()) {
      const Level &c = levels[li + 1];
      for (int q : l.holes) {
        const int cx = std::min((q % l.w) / 2, c.w - 1);
        const int cy = std::min((q / l.w) / 2, c.h - 1);
        const std::size_t ci = c.at(cx, cy);
        for (int k = 0; k < kChannels; ++k) {
          l.img[static_cast<std::size_t>(q) * kChannels + static_cast<std::size_t>(k)] =
              c.img[ci * kChannels + static_cast<std::size_t>(k)];
        }
      }
      features(l, false);
    }
    Matcher m(l, r, params.seed + static_cast<std::uint32_t>(li) * 7919u, pool);
    if (!carried.empty()) {
      const Level &c = levels[li + 1];
      std::vector<int> &nnf = m.nnf();
      for (int p : l.targets) {
        const int x = p % l.w;
        const int y = p / l.w;
        const int cx = std::min(x / 2, c.w - 1);
        const int cy = std::min(y / 2, c.h - 1);
        const int cs = carried[c.at(cx, cy)];
        if (cs < 0) {
          continue;
        }
        const int sx = (cs % c.w) * 2 + (x % 2);
        const int sy = (cs / c.w) * 2 + (y % 2);
        if (sx < l.w && sy < l.h) {
          nnf[static_cast<std::size_t>(p)] = static_cast<int>(l.at(sx, sy));
        }
      }
      m.randomize(0);
      m.vote();
    } else {
      std::vector<std::uint8_t> known(l.hole.size());
      for (std::size_t i = 0; i < known.size(); ++i) {
        known[i] = l.hole[i] ? 0 : 1;
      }
      m.set_known(&known);
      m.randomize(0);
      for (int peel = 0; peel < 64 && std::find(known.begin(), known.end(), 0) != known.end(); ++peel) {
        m.search(2 * peel);
        m.search(2 * peel + 1);
        m.vote();
      }
      m.set_known(nullptr);
      m.randomize(1);
    }
    const bool finest = li == 0;
    const int rounds = li + 1 == levels.size() ? 20 : finest ? 6 : 8;
    for (int it = 0; it < rounds; ++it) {
      const auto ts = std::chrono::steady_clock::now();
      m.search(2 * it);
      m.search(2 * it + 1);
      const auto tv = std::chrono::steady_clock::now();
      const bool last = finest && it + 1 == rounds;
      if (last && params.adapt) {
        m.set_winners(&winners);
      }
      m.vote(last);
      timing.search += std::chrono::duration<double, std::milli>(tv - ts).count();
      timing.vote += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tv).count();
    }
    carried = m.nnf();
  }
}

Adaptation adaptation_at(const ContentAwareParams &params, std::size_t li) {
  const float scale = 1.0f / static_cast<float>(1u << li);
  Adaptation a;
  a.rotation = params.rotation;
  a.scale = params.scale ? kContentAwareScaleRange : 1.0f;
  a.mirror = params.mirror;
  a.gain = params.gain;
  a.bias = params.bias;
  a.anchored = params.reach >= 0;
  a.anchor_x = static_cast<float>(params.anchor_dx) * scale;
  a.anchor_y = static_cast<float>(params.anchor_dy) * scale;
  a.reach = static_cast<float>(std::max(0, params.reach)) * scale;
  return a;
}

void anchor_fill(Level &l, const Adaptation &a) {
  const int ax = static_cast<int>(std::lround(a.anchor_x));
  const int ay = static_cast<int>(std::lround(a.anchor_y));
  for (int q : l.holes) {
    const int sx = std::clamp(q % l.w + ax, 0, l.w - 1);
    const int sy = std::clamp(q / l.w + ay, 0, l.h - 1);
    const std::size_t si = l.at(sx, sy);
    for (int k = 0; k < kChannels; ++k) {
      l.img[static_cast<std::size_t>(q) * kChannels + k] = l.img[si * kChannels + k];
    }
  }
}

void run_transformed(std::vector<Level> &levels, int r, const ContentAwareParams &params, ThreadPool &pool,
                     std::vector<Winner> &winners, Timing &timing) {
  const Adaptation coarsest = adaptation_at(params, levels.size() - 1);
  if (coarsest.anchored) {
    anchor_fill(levels.back(), coarsest);
  } else {
    diffuse_fill(levels.back());
  }
  features(levels.back(), true);
  std::unique_ptr<TransformMatcher> prev;
  for (std::size_t li = levels.size(); li-- > 0;) {
    Level &l = levels[li];
    if (l.centers.empty()) {
      continue;
    }
    const Adaptation a = adaptation_at(params, li);
    if (prev) {
      const Level &c = levels[li + 1];
      for (int q : l.holes) {
        const int cx = std::min((q % l.w) / 2, c.w - 1);
        const int cy = std::min((q / l.w) / 2, c.h - 1);
        const std::size_t ci = c.at(cx, cy);
        for (int k = 0; k < kChannels; ++k) {
          l.img[static_cast<std::size_t>(q) * kChannels + static_cast<std::size_t>(k)] =
              c.img[ci * kChannels + static_cast<std::size_t>(k)];
        }
      }
      features(l, false);
    }
    auto m = std::make_unique<TransformMatcher>(l, r, params.seed + static_cast<std::uint32_t>(li) * 7919u, a, pool);
    if (prev) {
      m->carry(*prev);
      m->randomize(0);
      m->vote();
    } else if (a.anchored) {
      m->randomize(0);
    } else {
      std::vector<std::uint8_t> known(l.hole.size());
      for (std::size_t i = 0; i < known.size(); ++i) {
        known[i] = l.hole[i] ? 0 : 1;
      }
      m->set_known(&known);
      m->randomize(0);
      for (int peel = 0; peel < 64 && std::find(known.begin(), known.end(), 0) != known.end(); ++peel) {
        m->search(2 * peel);
        m->search(2 * peel + 1);
        m->vote();
      }
      m->set_known(nullptr);
      m->randomize(1);
    }
    const bool finest = li == 0;
    const int rounds = li + 1 == levels.size() ? 20 : finest ? 4 : 8;
    for (int it = 0; it < rounds; ++it) {
      const auto ts = std::chrono::steady_clock::now();
      m->search(2 * it);
      m->search(2 * it + 1);
      const auto tv = std::chrono::steady_clock::now();
      const bool last = finest && it + 1 == rounds;
      if (last && params.adapt) {
        m->set_winners(&winners);
      }
      m->vote(last);
      timing.search += std::chrono::duration<double, std::milli>(tv - ts).count();
      timing.vote += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tv).count();
    }
    prev = std::move(m);
  }
}

}

IRect content_aware_fill(Raster &raster, const Mask &selection, const ContentAwareParams &params, ThreadPool &pool,
                         ContentAwareStats *stats, std::string &error) {
  const auto t0 = std::chrono::steady_clock::now();
  const IRect canvas = raster.canvas();
  const IRect sel = intersect(selection.bounds(), canvas);
  if (sel.empty()) {
    error = "the selection is empty";
    return {};
  }
  const int r = std::max(1, params.patch / 2);
  const int margin = params.context > 0 ? params.context : std::max({64, sel.w, sel.h});
  const IRect area = intersect(expand(sel, margin), canvas);
  const std::size_t n = static_cast<std::size_t>(area.w) * static_cast<std::size_t>(area.h);
  std::vector<std::uint8_t> rgba(n * 4);
  read_pixels(raster, area, rgba.data(), static_cast<std::size_t>(area.w) * 4, pool);
  std::vector<std::uint8_t> cover(n, 0);
  read_selection(selection, area, cover.data(), static_cast<std::size_t>(area.w), pool);

  std::vector<Level> levels(1);
  levels.reserve(32);
  Level &base = levels[0];
  base.w = area.w;
  base.h = area.h;
  base.img.assign(n * kChannels, 0.0f);
  base.hole.resize(n);
  int hole_pixels = 0;
  for (std::size_t i = 0; i < n; ++i) {
    base.hole[i] = cover[i] > 0 ? 1 : 0;
    hole_pixels += base.hole[i];
    for (int k = 0; k < 4; ++k) {
      base.img[i * kChannels + k] = static_cast<float>(rgba[i * 4 + k]);
    }
  }
  if (params.texture) {
    texture_channels(base, pool);
  }
  if (params.sample) {
    std::vector<std::uint8_t> allowed(n, 0);
    read_selection(*params.sample, area, allowed.data(), static_cast<std::size_t>(area.w), pool);
    base.allow.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
      base.allow[i] = allowed[i] >= 128 && !base.hole[i] ? 1 : 0;
    }
  }
  if (hole_pixels == static_cast<int>(n)) {
    error = "content-aware fill needs pixels outside the selection to sample from";
    return {};
  }
  const int hole_side = std::max(sel.w, sel.h);
  while (std::min(levels.back().w, levels.back().h) / 2 >= kMinLevelSide &&
         (hole_side >> levels.size()) >= 2 * params.patch) {
    Level next = downsample(levels.back());
    if (std::find(next.hole.begin(), next.hole.end(), 1) == next.hole.end()) {
      break;
    }
    levels.push_back(std::move(next));
  }
  for (Level &l : levels) {
    l.texture = params.texture ? kTextureWeight : 0.0f;
    prepare(l, r);
    features(l, true);
  }
  while (levels.size() > 1 && levels.back().centers.empty()) {
    levels.pop_back();
  }
  if (levels.back().centers.empty()) {
    error = "the area around the selection is too small to sample from";
    return {};
  }
  Timing timing;
  double adapt_ms = 0;
  const bool transformed = params.rotation > 0.0f || params.scale || params.mirror || params.gain > 1.0f ||
                           params.bias > 0.0f || params.reach >= 0;
  if (transformed) {
    std::vector<Winner> winners;
    run_transformed(levels, r, params, pool, winners, timing);
    if (params.adapt) {
      const auto ta = std::chrono::steady_clock::now();
      const Level &l = levels[0];
      adapt_colours(
          levels[0], winners.size(),
          [&](std::size_t h, int ox, int oy, float *out) { return source_step(l, winners[h], ox, oy, out); },
          params.adapt_strength, params.seamless, pool);
      adapt_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ta).count();
    }
  } else {
    std::vector<int> winners;
    run_plain(levels, r, params, pool, winners, timing);
    if (params.adapt) {
      const auto ta = std::chrono::steady_clock::now();
      const Level &l = levels[0];
      const auto source = [&](std::size_t h, int ox, int oy, float *out) {
        const int s = winners[h];
        if (s < 0) {
          return false;
        }
        const int sx = s % l.w + ox;
        const int sy = s / l.w + oy;
        if (sx < 0 || sy < 0 || sx >= l.w || sy >= l.h || l.hole[l.at(sx, sy)]) {
          return false;
        }
        const float *a = &l.img[static_cast<std::size_t>(s) * kChannels];
        const float *b = &l.img[l.at(sx, sy) * kChannels];
        for (int k = 0; k < 4; ++k) {
          out[k] = b[k] - a[k];
        }
        return true;
      };
      adapt_colours(levels[0], winners.size(), source, params.adapt_strength, false, pool);
      adapt_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ta).count();
    }
  }
  const Level &finest = levels[0];
  std::vector<std::uint8_t> out = rgba;
  IRect changed;
  for (int y = 0; y < area.h; ++y) {
    for (int x = 0; x < area.w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * area.w + x;
      if (cover[i] == 0) {
        continue;
      }
      const float k = cover[i] / 255.0f;
      for (int c = 0; c < 4; ++c) {
        const float v = finest.img[i * kChannels + c];
        out[i * 4 + c] =
            static_cast<std::uint8_t>(std::clamp(std::lround(rgba[i * 4 + c] + (v - rgba[i * 4 + c]) * k), 0L, 255L));
      }
      changed = unite(changed, IRect{area.x + x, area.y + y, 1, 1});
    }
  }
  if (!changed.empty()) {
    const std::size_t off = (static_cast<std::size_t>(changed.y - area.y) * area.w + (changed.x - area.x)) * 4;
    write_pixels(raster, changed.x, changed.y, out.data() + off, changed.w, changed.h,
                 static_cast<std::size_t>(area.w) * 4, pool);
  }
  if (stats) {
    stats->levels = static_cast<int>(levels.size());
    stats->hole_pixels = hole_pixels;
    stats->area = area;
    stats->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    stats->search_ms = timing.search;
    stats->vote_ms = timing.vote;
    stats->adapt_ms = adapt_ms;
  }
  return changed;
}


int remove_dilation(float size) { return std::clamp(static_cast<int>(std::lround(size * 0.1f)), 2, 16); }

std::vector<std::uint8_t> remove_hole(const std::vector<RemoveStroke> &strokes, const IRect &canvas, IRect &box) {
  struct Segment {
    float x0;
    float y0;
    float x1;
    float y1;
    float r;
  };
  std::vector<Segment> segments;
  IRect bounds;
  for (const RemoveStroke &s : strokes) {
    const std::size_t count = s.dabs.size() / 2;
    if (count == 0) {
      continue;
    }
    const float r = std::max(0.5f, s.size * 0.5f) + static_cast<float>(remove_dilation(s.size));
    float lx = s.dabs[0];
    float hx = s.dabs[0];
    float ly = s.dabs[1];
    float hy = s.dabs[1];
    for (std::size_t i = 0; i < count; ++i) {
      const float x = s.dabs[2 * i];
      const float y = s.dabs[2 * i + 1];
      const std::size_t j = std::min(i + 1, count - 1);
      segments.push_back({x, y, s.dabs[2 * j], s.dabs[2 * j + 1], r});
      lx = std::min(lx, x);
      hx = std::max(hx, x);
      ly = std::min(ly, y);
      hy = std::max(hy, y);
    }
    const float fx = s.dabs[0];
    const float fy = s.dabs[1];
    const float ex = s.dabs[2 * count - 2];
    const float ey = s.dabs[2 * count - 1];
    const float gap = std::hypot(ex - fx, ey - fy);
    if (count >= 3 && gap <= std::max(2.0f * s.size, 0.2f * std::hypot(hx - lx, hy - ly))) {
      segments.push_back({ex, ey, fx, fy, r});
    }
    const IRect reach{static_cast<int>(std::floor(lx - r)) - 1, static_cast<int>(std::floor(ly - r)) - 1,
                      static_cast<int>(std::ceil(hx - lx + 2 * r)) + 3,
                      static_cast<int>(std::ceil(hy - ly + 2 * r)) + 3};
    bounds = unite(bounds, reach);
  }
  box = intersect(bounds, canvas);
  if (box.empty()) {
    box = {};
    return {};
  }
  std::vector<std::uint8_t> out(static_cast<std::size_t>(box.w) * box.h, 0);
  for (const Segment &g : segments) {
    const IRect sb = intersect(IRect{static_cast<int>(std::floor(std::min(g.x0, g.x1) - g.r)) - 1,
                                     static_cast<int>(std::floor(std::min(g.y0, g.y1) - g.r)) - 1,
                                     static_cast<int>(std::ceil(std::fabs(g.x1 - g.x0) + 2 * g.r)) + 3,
                                     static_cast<int>(std::ceil(std::fabs(g.y1 - g.y0) + 2 * g.r)) + 3},
                               box);
    const float dx = g.x1 - g.x0;
    const float dy = g.y1 - g.y0;
    const float len2 = dx * dx + dy * dy;
    const float r2 = g.r * g.r;
    for (int y = sb.y; y < sb.bottom(); ++y) {
      std::uint8_t *row = out.data() + static_cast<std::size_t>(y - box.y) * box.w;
      const float py = static_cast<float>(y) + 0.5f - g.y0;
      for (int x = sb.x; x < sb.right(); ++x) {
        const float px = static_cast<float>(x) + 0.5f - g.x0;
        const float t = len2 > 0.0f ? std::clamp((px * dx + py * dy) / len2, 0.0f, 1.0f) : 0.0f;
        const float ox = px - t * dx;
        const float oy = py - t * dy;
        if (ox * ox + oy * oy <= r2) {
          row[x - box.x] = 255;
        }
      }
    }
  }
  std::vector<std::uint8_t> outside(out.size(), 0);
  std::vector<int> stack;
  const auto seed = [&](int x, int y) {
    const std::size_t i = static_cast<std::size_t>(y) * box.w + x;
    if (!out[i] && !outside[i]) {
      outside[i] = 1;
      stack.push_back(static_cast<int>(i));
    }
  };
  for (int x = 0; x < box.w; ++x) {
    seed(x, 0);
    seed(x, box.h - 1);
  }
  for (int y = 0; y < box.h; ++y) {
    seed(0, y);
    seed(box.w - 1, y);
  }
  while (!stack.empty()) {
    const int i = stack.back();
    stack.pop_back();
    const int x = i % box.w;
    const int y = i / box.w;
    if (x > 0) {
      seed(x - 1, y);
    }
    if (x + 1 < box.w) {
      seed(x + 1, y);
    }
    if (y > 0) {
      seed(x, y - 1);
    }
    if (y + 1 < box.h) {
      seed(x, y + 1);
    }
  }
  for (std::size_t i = 0; i < out.size(); ++i) {
    if (!outside[i]) {
      out[i] = 255;
    }
  }
  return out;
}

}
