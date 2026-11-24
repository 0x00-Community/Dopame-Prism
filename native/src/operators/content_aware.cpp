#include "editor/content_aware.hpp"

#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace editor {

namespace {

constexpr int kMinLevelSide = 24;
constexpr int kBand = 8;

struct Level {
  int w = 0;
  int h = 0;
  std::vector<float> img;
  std::vector<float> feat;
  std::vector<std::uint8_t> hole;
  std::vector<std::uint8_t> allow;
  std::vector<std::uint8_t> center_ok;
  std::vector<int> centers;
  std::vector<std::uint8_t> target;
  std::vector<int> targets;
  std::vector<std::size_t> band_start;
  std::vector<int> holes;

  std::size_t at(int x, int y) const { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x; }
};

std::uint32_t hash(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
  std::uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
  h ^= h >> 15;
  h *= 0x2C1B3C6Du;
  h ^= h >> 12;
  h *= 0x297A2D39u;
  h ^= h >> 15;
  return h;
}

constexpr int kFeatures = 6;
constexpr float kGradientWeight = 1.5f;

float luma(const Level &l, int x, int y) {
  x = std::clamp(x, 0, l.w - 1);
  y = std::clamp(y, 0, l.h - 1);
  const float *p = &l.img[l.at(x, y) * 4];
  return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
}

void feature_at(Level &l, int x, int y) {
  const std::size_t i = l.at(x, y);
  float *f = &l.feat[i * kFeatures];
  for (int k = 0; k < 4; ++k) {
    f[k] = l.img[i * 4 + k];
  }
  f[4] = kGradientWeight * 0.5f * (luma(l, x + 1, y) - luma(l, x - 1, y));
  f[5] = kGradientWeight * 0.5f * (luma(l, x, y + 1) - luma(l, x, y - 1));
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

Level downsample(const Level &f) {
  Level c;
  c.w = (f.w + 1) / 2;
  c.h = (f.h + 1) / 2;
  c.img.assign(static_cast<std::size_t>(c.w) * c.h * 4, 0.0f);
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
      float sum[4] = {0, 0, 0, 0};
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
          for (int k = 0; k < 4; ++k) {
            sum[k] += f.img[i * 4 + k];
          }
          ++n;
        }
      }
      const std::size_t o = c.at(x, y);
      if (n == 0 && seen > 0) {
        c.hole[o] = 1;
        continue;
      }
      for (int k = 0; k < 4; ++k) {
        c.img[o * 4 + k] = sum[k] / static_cast<float>(std::max(n, 1));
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
        float sum[4] = {0, 0, 0, 0};
        int n = 0;
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            const int xx = x + dx;
            const int yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= l.w || yy >= l.h || !known[l.at(xx, yy)]) {
              continue;
            }
            for (int k = 0; k < 4; ++k) {
              sum[k] += l.img[l.at(xx, yy) * 4 + k];
            }
            ++n;
          }
        }
        if (n > 0) {
          for (int k = 0; k < 4; ++k) {
            l.img[i * 4 + k] = sum[k] / static_cast<float>(n);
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

  void randomize(std::uint32_t round) {
    pool_.parallel_for(l_.targets.size(), [&](std::size_t k) {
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
    pool_.parallel_for(l_.targets.size(), [&](std::size_t k) {
      const std::size_t p = static_cast<std::size_t>(l_.targets[k]);
      weight_[p] = static_cast<float>(std::exp(-static_cast<double>(dist_[p]) / (2.0 * s2)));
    });
    const std::size_t holes = l_.holes.size();
    std::vector<float> fresh(holes * 4);
    std::vector<std::uint8_t> got(holes, 0);
    constexpr std::size_t kChunk = 1024;
    pool_.parallel_for((holes + kChunk - 1) / kChunk, [&](std::size_t chunk) {
      const std::size_t end = std::min(holes, (chunk + 1) * kChunk);
      for (std::size_t h = chunk * kChunk; h < end; ++h) {
        const int q = l_.holes[h];
        const int x = q % l_.w;
        const int y = q / l_.w;
        double acc[4] = {0, 0, 0, 0};
        double plain[4] = {0, 0, 0, 0};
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
            if (s < 0) {
              continue;
            }
            const double w = weight_[p];
            const std::size_t si = l_.at(s % l_.w + dx, s / l_.w + dy);
            if (winner) {
              if (w > best) {
                best = w;
                for (int k = 0; k < 4; ++k) {
                  acc[k] = l_.img[si * 4 + k];
                }
                wsum = 1;
              }
              continue;
            }
            for (int k = 0; k < 4; ++k) {
              acc[k] += w * l_.img[si * 4 + k];
              plain[k] += l_.img[si * 4 + k];
            }
            wsum += w;
            ++count;
          }
        }
        if (wsum > 0) {
          for (int k = 0; k < 4; ++k) {
            fresh[h * 4 + k] = static_cast<float>(acc[k] / wsum);
          }
          got[h] = 1;
        } else if (count > 0) {
          for (int k = 0; k < 4; ++k) {
            fresh[h * 4 + k] = static_cast<float>(plain[k] / count);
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
      for (int k = 0; k < 4; ++k) {
        l_.img[q * 4 + k] = fresh[h * 4 + k];
      }
      if (known_) {
        (*known_)[q] = 1;
      }
    }
    features(l_, false);
    pool_.parallel_for(l_.targets.size(), [&](std::size_t k) {
      const int p = l_.targets[k];
      dist_[static_cast<std::size_t>(p)] =
          distance(p, nnf_[static_cast<std::size_t>(p)], std::numeric_limits<float>::max());
    });
  }

private:
  int random_center(std::uint32_t p, std::uint32_t round) const {
    return l_.centers[hash(p, round, seed_) % l_.centers.size()];
  }

  float distance(int p, int s, float bound) const {
    const int px = p % l_.w;
    const int py = p / l_.w;
    const int sx = s % l_.w;
    const int sy = s / l_.w;
    float sum = 0;
    int n = 0;
    const float limit = bound * static_cast<float>((2 * r_ + 1) * (2 * r_ + 1));
    for (int dy = -r_; dy <= r_; ++dy) {
      const int y = py + dy;
      if (y < 0 || y >= l_.h) {
        continue;
      }
      const float *a = &l_.feat[l_.at(0, y) * kFeatures];
      const float *b = &l_.feat[l_.at(0, sy + dy) * kFeatures];
      for (int dx = -r_; dx <= r_; ++dx) {
        const int x = px + dx;
        if (x < 0 || x >= l_.w) {
          continue;
        }
        if (known_ && !(*known_)[l_.at(x, y)]) {
          continue;
        }
        const float *pa = a + x * kFeatures;
        const float *pb = b + (sx + dx) * kFeatures;
        for (int k = 0; k < kFeatures; ++k) {
          const float e = pa[k] - pb[k];
          sum += e * e;
        }
        ++n;
      }
      if (sum > limit) {
        return std::numeric_limits<float>::max();
      }
    }
    if (n == 0 || (known_ && n * 3 < (2 * r_ + 1) * (2 * r_ + 1))) {
      return std::numeric_limits<float>::max();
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
      const std::uint32_t h = hash(static_cast<std::uint32_t>(p), pass * 64 + k, seed_ ^ 0xA5A5A5A5u);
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
  std::vector<float> weight_;
  std::vector<int> nnf_;
  std::vector<float> dist_;
};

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
  const IRect area = intersect(IRect{sel.x - margin, sel.y - margin, sel.w + 2 * margin, sel.h + 2 * margin}, canvas);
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
  base.img.resize(n * 4);
  base.hole.resize(n);
  int hole_pixels = 0;
  for (std::size_t i = 0; i < n; ++i) {
    base.hole[i] = cover[i] > 0 ? 1 : 0;
    hole_pixels += base.hole[i];
    for (int k = 0; k < 4; ++k) {
      base.img[i * 4 + k] = static_cast<float>(rgba[i * 4 + k]);
    }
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
  double search_ms = 0;
  double vote_ms = 0;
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
        for (int k = 0; k < 4; ++k) {
          l.img[static_cast<std::size_t>(q) * 4 + static_cast<std::size_t>(k)] =
              c.img[ci * 4 + static_cast<std::size_t>(k)];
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
      m.vote(finest && it + 1 == rounds);
      search_ms += std::chrono::duration<double, std::milli>(tv - ts).count();
      vote_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tv).count();
    }
    carried = m.nnf();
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
        const float v = finest.img[i * 4 + c];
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
    stats->search_ms = search_ms;
    stats->vote_ms = vote_ms;
  }
  return changed;
}

}
