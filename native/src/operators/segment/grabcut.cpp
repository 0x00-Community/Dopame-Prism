#include "editor/operators/segment/grabcut.hpp"

#include "segment_internal.hpp"

#include "editor/operators/kernels/otsu.hpp"
#include "editor/operators/segment/max_flow.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/interrupt.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <unordered_map>

namespace editor {

namespace {

constexpr int kMaxComponents = 8;
constexpr double kRidge = 1e-5;
constexpr int kTile = 256;
constexpr std::uint8_t kFree = 0;
constexpr std::uint8_t kBg = 2;
constexpr std::uint32_t kNoNode = 0xffffffffu;
constexpr int kRows = 16;
constexpr int kBlock = 32;
constexpr int kStripRows = 256;

double ms_since(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

std::function<bool()> interrupt_probe() {
  Interrupt *interrupt = Interrupt::current();
  if (!interrupt) {
    return {};
  }
  return [interrupt] { return interrupt->requested(); };
}

void rows_parallel(ThreadPool &pool, int h, const std::function<void(int, int)> &fn) {
  const std::size_t chunks = static_cast<std::size_t>((h + kRows - 1) / kRows);
  pool.parallel_for(chunks, [&](std::size_t c) {
    const int y0 = static_cast<int>(c) * kRows;
    fn(y0, std::min(h, y0 + kRows));
  });
}

class Gmm {
public:
  explicit Gmm(int k) : k_(std::clamp(k, 1, kMaxComponents)) { clear(); }

  int k() const { return k_; }
  bool empty() const { return total_ <= 0.0; }

  void clear() {
    std::memset(n_, 0, sizeof(n_));
    std::memset(s_, 0, sizeof(s_));
    std::memset(p_, 0, sizeof(p_));
    total_ = 0.0;
  }

  void add(int comp, const float *c) {
    n_[comp] += 1.0;
    for (int a = 0; a < 3; ++a) {
      s_[comp][a] += c[a];
    }
    p_[comp][0] += static_cast<double>(c[0]) * c[0];
    p_[comp][1] += static_cast<double>(c[0]) * c[1];
    p_[comp][2] += static_cast<double>(c[0]) * c[2];
    p_[comp][3] += static_cast<double>(c[1]) * c[1];
    p_[comp][4] += static_cast<double>(c[1]) * c[2];
    p_[comp][5] += static_cast<double>(c[2]) * c[2];
  }

  void finish() {
    total_ = 0.0;
    for (int k = 0; k < k_; ++k) {
      total_ += n_[k];
    }
    for (int k = 0; k < k_; ++k) {
      Component &g = g_[k];
      g.live = n_[k] > 0.0 && total_ > 0.0;
      if (!g.live) {
        continue;
      }
      const double n = n_[k];
      double m[3];
      for (int a = 0; a < 3; ++a) {
        m[a] = s_[k][a] / n;
        g.mean[a] = m[a];
      }
      const double c00 = p_[k][0] / n - m[0] * m[0] + kRidge;
      const double c01 = p_[k][1] / n - m[0] * m[1];
      const double c02 = p_[k][2] / n - m[0] * m[2];
      const double c11 = p_[k][3] / n - m[1] * m[1] + kRidge;
      const double c12 = p_[k][4] / n - m[1] * m[2];
      const double c22 = p_[k][5] / n - m[2] * m[2] + kRidge;
      const double i00 = c11 * c22 - c12 * c12;
      const double i01 = c02 * c12 - c01 * c22;
      const double i02 = c01 * c12 - c02 * c11;
      double det = c00 * i00 + c01 * i01 + c02 * i02;
      if (!(det > 1e-30)) {
        det = 1e-30;
      }
      g.inv[0] = i00 / det;
      g.inv[1] = i01 / det;
      g.inv[2] = i02 / det;
      g.inv[3] = (c00 * c22 - c02 * c02) / det;
      g.inv[4] = (c02 * c01 - c00 * c12) / det;
      g.inv[5] = (c00 * c11 - c01 * c01) / det;
      g.log_norm = std::log(n / total_) - 0.5 * (3.0 * std::log(2.0 * 3.14159265358979323846) + std::log(det));
    }
  }

  double term(int k, const float *c) const {
    const Component &g = g_[k];
    const double d0 = c[0] - g.mean[0];
    const double d1 = c[1] - g.mean[1];
    const double d2 = c[2] - g.mean[2];
    const double q = d0 * (g.inv[0] * d0 + 2.0 * (g.inv[1] * d1 + g.inv[2] * d2)) +
                     d1 * (g.inv[3] * d1 + 2.0 * g.inv[4] * d2) + d2 * g.inv[5] * d2;
    return g.log_norm - 0.5 * q;
  }

  double neg_log(const float *c) const {
    double t[kMaxComponents];
    double best = -std::numeric_limits<double>::infinity();
    for (int k = 0; k < k_; ++k) {
      t[k] = g_[k].live ? term(k, c) : -std::numeric_limits<double>::infinity();
      best = std::max(best, t[k]);
    }
    if (!std::isfinite(best)) {
      return 700.0;
    }
    double sum = 0.0;
    for (int k = 0; k < k_; ++k) {
      if (g_[k].live) {
        sum += std::exp(t[k] - best);
      }
    }
    return std::clamp(-(best + std::log(sum)), -700.0, 700.0);
  }

  int which(const float *c) const {
    int best_k = 0;
    double best = -std::numeric_limits<double>::infinity();
    for (int k = 0; k < k_; ++k) {
      if (!g_[k].live) {
        continue;
      }
      const double v = term(k, c);
      if (v > best) {
        best = v;
        best_k = k;
      }
    }
    return best_k;
  }

private:
  struct Component {
    bool live = false;
    double mean[3] = {0.0, 0.0, 0.0};
    double inv[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    double log_norm = 0.0;
  };

  int k_;
  Component g_[kMaxComponents];
  double n_[kMaxComponents];
  double s_[kMaxComponents][3];
  double p_[kMaxComponents][6];
  double total_ = 0.0;
};

float dist2(const float *a, const float *b) {
  const float d0 = a[0] - b[0];
  const float d1 = a[1] - b[1];
  const float d2 = a[2] - b[2];
  return d0 * d0 + d1 * d1 + d2 * d2;
}

void kmeans_components(const WorkImage &img, const std::vector<std::uint8_t> &label, std::uint8_t cls, int k,
                       std::vector<std::uint8_t> &comp) {
  const std::size_t n = static_cast<std::size_t>(img.w) * img.h;
  std::vector<std::uint32_t> members;
  for (std::size_t i = 0; i < n; ++i) {
    if (label[i] == cls) {
      members.push_back(static_cast<std::uint32_t>(i));
    }
  }
  if (members.empty()) {
    return;
  }
  const std::size_t stride = std::max<std::size_t>(1, members.size() / 20000);
  std::vector<const float *> sample;
  for (std::size_t s = 0; s < members.size(); s += stride) {
    sample.push_back(img.px.data() + static_cast<std::size_t>(members[s]) * 3);
  }
  float mean[3] = {0.0f, 0.0f, 0.0f};
  for (const float *p : sample) {
    for (int a = 0; a < 3; ++a) {
      mean[a] += p[a];
    }
  }
  for (float &v : mean) {
    v /= static_cast<float>(sample.size());
  }
  std::vector<std::array<float, 3>> centres;
  std::vector<float> nearest(sample.size(), std::numeric_limits<float>::max());
  std::size_t first = 0;
  float first_d = std::numeric_limits<float>::max();
  for (std::size_t s = 0; s < sample.size(); ++s) {
    const float d = dist2(sample[s], mean);
    if (d < first_d) {
      first_d = d;
      first = s;
    }
  }
  std::size_t pick = first;
  while (static_cast<int>(centres.size()) < k) {
    centres.push_back({sample[pick][0], sample[pick][1], sample[pick][2]});
    float far = -1.0f;
    for (std::size_t s = 0; s < sample.size(); ++s) {
      nearest[s] = std::min(nearest[s], dist2(sample[s], centres.back().data()));
      if (nearest[s] > far) {
        far = nearest[s];
        pick = s;
      }
    }
    if (far <= 1e-9f) {
      break;
    }
  }
  const int kc = static_cast<int>(centres.size());
  std::vector<int> owner(sample.size(), 0);
  for (int iter = 0; iter < 8; ++iter) {
    double acc[kMaxComponents][4] = {};
    for (std::size_t s = 0; s < sample.size(); ++s) {
      int best = 0;
      float bd = std::numeric_limits<float>::max();
      for (int c = 0; c < kc; ++c) {
        const float d = dist2(sample[s], centres[static_cast<std::size_t>(c)].data());
        if (d < bd) {
          bd = d;
          best = c;
        }
      }
      owner[s] = best;
      for (int a = 0; a < 3; ++a) {
        acc[best][a] += sample[s][a];
      }
      acc[best][3] += 1.0;
    }
    for (int c = 0; c < kc; ++c) {
      if (acc[c][3] > 0.0) {
        for (int a = 0; a < 3; ++a) {
          centres[static_cast<std::size_t>(c)][static_cast<std::size_t>(a)] = static_cast<float>(acc[c][a] / acc[c][3]);
        }
      }
    }
  }
  for (std::uint32_t i : members) {
    const float *p = img.px.data() + static_cast<std::size_t>(i) * 3;
    int best = 0;
    float bd = std::numeric_limits<float>::max();
    for (int c = 0; c < kc; ++c) {
      const float d = dist2(p, centres[static_cast<std::size_t>(c)].data());
      if (d < bd) {
        bd = d;
        best = c;
      }
    }
    comp[i] = static_cast<std::uint8_t>(best);
  }
}

struct Model {
  Gmm fg;
  Gmm bg;
  explicit Model(int k) : fg(k), bg(k) {}
};

void learn(const WorkImage &img, const std::vector<std::uint8_t> &label, const std::vector<std::uint8_t> &comp,
           const std::vector<std::uint8_t> &ignore, Gmm &fg, Gmm &bg) {
  fg.clear();
  bg.clear();
  const std::size_t n = static_cast<std::size_t>(img.w) * img.h;
  for (std::size_t i = 0; i < n; ++i) {
    if (ignore.empty() || !ignore[i]) {
      (label[i] ? fg : bg).add(comp[i], img.px.data() + i * 3);
    }
  }
  fg.finish();
  bg.finish();
}

std::vector<std::uint8_t> object_overhang(const WorkImage &img, const std::vector<std::uint8_t> &fixed,
                                          const Model &model) {
  const int w = img.w;
  const int h = img.h;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::vector<std::uint8_t> ignore(n, 0);
  auto fg_like = [&](std::size_t i) {
    const float *p = img.px.data() + i * 3;
    return model.fg.neg_log(p) < model.bg.neg_log(p);
  };
  std::vector<std::uint32_t> stack;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      if (fixed[i] != kBg) {
        continue;
      }
      const bool touches = (x > 0 && fixed[i - 1] == kFree) || (x + 1 < w && fixed[i + 1] == kFree) ||
                           (y > 0 && fixed[i - static_cast<std::size_t>(w)] == kFree) ||
                           (y + 1 < h && fixed[i + static_cast<std::size_t>(w)] == kFree);
      if (touches && fg_like(i)) {
        ignore[i] = 1;
        stack.push_back(static_cast<std::uint32_t>(i));
      }
    }
  }
  while (!stack.empty()) {
    const std::uint32_t i = stack.back();
    stack.pop_back();
    const int x = static_cast<int>(i % static_cast<std::uint32_t>(w));
    const int y = static_cast<int>(i / static_cast<std::uint32_t>(w));
    const int nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
    for (const auto &q : nb) {
      if (q[0] < 0 || q[0] >= w || q[1] < 0 || q[1] >= h) {
        continue;
      }
      const std::size_t j = static_cast<std::size_t>(q[1]) * w + q[0];
      if (fixed[j] == kBg && !ignore[j] && fg_like(j)) {
        ignore[j] = 1;
        stack.push_back(static_cast<std::uint32_t>(j));
      }
    }
  }
  return ignore;
}

constexpr int kNb[4][2] = {{1, 0}, {0, 1}, {1, 1}, {-1, 1}};
constexpr float kInvLen[4] = {1.0f, 1.0f, 0.70710678f, 0.70710678f};

struct Smoothness {
  std::vector<float> w[4];
};

Smoothness smoothness(const WorkImage &img, float gamma, ThreadPool &pool) {
  const int w = img.w;
  const int h = img.h;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  Smoothness s;
  for (auto &v : s.w) {
    v.assign(n, 0.0f);
  }
  std::vector<double> sums(static_cast<std::size_t>((h + kRows - 1) / kRows), 0.0);
  std::vector<double> counts(sums.size(), 0.0);
  rows_parallel(pool, h, [&](int y0, int y1) {
    double sum = 0.0;
    double count = 0.0;
    for (int y = y0; y < y1; ++y) {
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        for (int k = 0; k < 4; ++k) {
          const int nx = x + kNb[k][0];
          const int ny = y + kNb[k][1];
          if (nx < 0 || nx >= w || ny >= h) {
            continue;
          }
          const float d = dist2(img.px.data() + i * 3, img.px.data() + (static_cast<std::size_t>(ny) * w + nx) * 3);
          s.w[k][i] = d;
          sum += d;
          count += 1.0;
        }
      }
    }
    sums[static_cast<std::size_t>(y0 / kRows)] = sum;
    counts[static_cast<std::size_t>(y0 / kRows)] = count;
  });
  double sum = 0.0;
  double count = 0.0;
  for (std::size_t c = 0; c < sums.size(); ++c) {
    sum += sums[c];
    count += counts[c];
  }
  const double beta = sum > 0.0 ? count / (2.0 * sum) : 0.0;
  rows_parallel(pool, h, [&](int y0, int y1) {
    for (std::size_t i = static_cast<std::size_t>(y0) * w; i < static_cast<std::size_t>(y1) * w; ++i) {
      for (int k = 0; k < 4; ++k) {
        s.w[k][i] = gamma * kInvLen[k] * static_cast<float>(std::exp(-beta * s.w[k][i]));
      }
    }
  });
  return s;
}

int cut_free(const WorkImage &img, const std::vector<std::uint8_t> &fixed, const std::vector<std::uint8_t> &ignore,
             std::vector<std::uint8_t> &label, const Smoothness &sm, const Gmm &fg, const Gmm &bg, ThreadPool &pool,
             std::size_t &nodes) {
  const int w = img.w;
  const int h = img.h;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::vector<std::uint32_t> idx(n, kNoNode);
  std::vector<std::uint32_t> free;
  for (std::size_t i = 0; i < n; ++i) {
    if (fixed[i] == kFree) {
      idx[i] = static_cast<std::uint32_t>(free.size());
      free.push_back(static_cast<std::uint32_t>(i));
    }
  }
  if (free.empty()) {
    return 0;
  }
  nodes += free.size();
  std::vector<float> dfg(free.size());
  std::vector<float> dbg(free.size());
  pool.parallel_for((free.size() + 4095) / 4096, [&](std::size_t c) {
    const std::size_t end = std::min(free.size(), (c + 1) * 4096);
    for (std::size_t f = c * 4096; f < end; ++f) {
      const float *p = img.px.data() + static_cast<std::size_t>(free[f]) * 3;
      dfg[f] = static_cast<float>(fg.neg_log(p));
      dbg[f] = static_cast<float>(bg.neg_log(p));
    }
  });
  FlowGraph g(free.size(), free.size() * 4);
  std::vector<float> src(free.size());
  std::vector<float> snk(free.size());
  for (std::size_t f = 0; f < free.size(); ++f) {
    const float m = std::min(dfg[f], dbg[f]);
    src[f] = dbg[f] - m;
    snk[f] = dfg[f] - m;
  }
  for (std::size_t f = 0; f < free.size(); ++f) {
    const std::size_t i = free[f];
    const int x = static_cast<int>(i % static_cast<std::size_t>(w));
    const int y = static_cast<int>(i / static_cast<std::size_t>(w));
    for (int k = 0; k < 4; ++k) {
      for (int dir = 0; dir < 2; ++dir) {
        const int nx = dir == 0 ? x + kNb[k][0] : x - kNb[k][0];
        const int ny = dir == 0 ? y + kNb[k][1] : y - kNb[k][1];
        if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
          continue;
        }
        const std::size_t j = static_cast<std::size_t>(ny) * w + nx;
        const float wt = dir == 0 ? sm.w[k][i] : sm.w[k][j];
        if (idx[j] != kNoNode) {
          if (dir == 0) {
            g.add_edge(static_cast<std::uint32_t>(f), idx[j], wt, wt);
          }
        } else if (!ignore.empty() && ignore[j]) {
          continue;
        } else if (label[j]) {
          src[f] += wt;
        } else {
          snk[f] += wt;
        }
      }
    }
    g.add_terminal(static_cast<std::uint32_t>(f), src[f], snk[f]);
  }
  Interrupt::check();
  if (auto probe = interrupt_probe()) {
    g.set_cancel(probe);
  }
  g.solve(FlowGraph::Solver::BoykovKolmogorov);
  Interrupt::check();
  int changed = 0;
  for (std::size_t f = 0; f < free.size(); ++f) {
    const std::uint8_t v = g.source_side(static_cast<std::uint32_t>(f)) ? 1 : 0;
    if (label[free[f]] != v) {
      ++changed;
      label[free[f]] = v;
    }
  }
  return changed;
}

void grabcut(const WorkImage &img, const std::vector<std::uint8_t> &fixed, std::vector<std::uint8_t> &label,
             Model &model, const GrabCutTuning &t, ThreadPool &pool, SegmentStats *stats, bool overhang) {
  const std::size_t n = static_cast<std::size_t>(img.w) * img.h;
  auto t0 = std::chrono::steady_clock::now();
  std::vector<std::uint8_t> comp(n, 0);
  kmeans_components(img, label, 1, model.fg.k(), comp);
  kmeans_components(img, label, 0, model.bg.k(), comp);
  std::vector<std::uint8_t> ignore;
  learn(img, label, comp, ignore, model.fg, model.bg);
  if (overhang && !model.fg.empty() && !model.bg.empty()) {
    ignore = object_overhang(img, fixed, model);
    learn(img, label, comp, ignore, model.fg, model.bg);
  }
  const Smoothness sm = smoothness(img, t.gamma, pool);
  if (stats) {
    stats->model_ms += ms_since(t0);
  }
  std::size_t nodes = 0;
  for (int iter = 0; iter < t.iterations; ++iter) {
    if (iter > 0) {
      t0 = std::chrono::steady_clock::now();
      rows_parallel(pool, img.h, [&](int y0, int y1) {
        for (std::size_t i = static_cast<std::size_t>(y0) * img.w; i < static_cast<std::size_t>(y1) * img.w; ++i) {
          comp[i] = static_cast<std::uint8_t>((label[i] ? model.fg : model.bg).which(img.px.data() + i * 3));
        }
      });
      learn(img, label, comp, ignore, model.fg, model.bg);
      if (stats) {
        stats->model_ms += ms_since(t0);
      }
    }
    if (model.fg.empty() || model.bg.empty()) {
      break;
    }
    t0 = std::chrono::steady_clock::now();
    const int changed = cut_free(img, fixed, ignore, label, sm, model.fg, model.bg, pool, nodes);
    if (stats) {
      stats->cut_ms += ms_since(t0);
      stats->iterations = iter + 1;
    }
    if (iter > 0 && static_cast<std::size_t>(changed) * 1000 <= n) {
      break;
    }
  }
  if (stats) {
    stats->nodes = nodes;
  }
}

void label_components(const std::vector<std::uint8_t> &label, std::uint8_t cls, int w, int h,
                      std::vector<std::int32_t> &id, std::vector<std::size_t> &sizes) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  id.assign(n, -1);
  sizes.clear();
  std::vector<std::uint32_t> stack;
  for (std::size_t s = 0; s < n; ++s) {
    if (label[s] != cls || id[s] >= 0) {
      continue;
    }
    const std::int32_t cur = static_cast<std::int32_t>(sizes.size());
    std::size_t size = 0;
    id[s] = cur;
    stack.push_back(static_cast<std::uint32_t>(s));
    while (!stack.empty()) {
      const std::uint32_t i = stack.back();
      stack.pop_back();
      ++size;
      const int x = static_cast<int>(i % static_cast<std::uint32_t>(w));
      const int y = static_cast<int>(i / static_cast<std::uint32_t>(w));
      const int nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
      for (const auto &q : nb) {
        if (q[0] < 0 || q[0] >= w || q[1] < 0 || q[1] >= h) {
          continue;
        }
        const std::size_t j = static_cast<std::size_t>(q[1]) * w + q[0];
        if (label[j] == cls && id[j] < 0) {
          id[j] = cur;
          stack.push_back(static_cast<std::uint32_t>(j));
        }
      }
    }
    sizes.push_back(size);
  }
}

bool clean(std::vector<std::uint8_t> &label, const std::vector<std::uint8_t> &fixed, int w, int h,
           const GrabCutTuning &t) {
  std::vector<std::int32_t> id;
  std::vector<std::size_t> sizes;
  label_components(label, 1, w, h, id, sizes);
  if (sizes.empty()) {
    return false;
  }
  const std::size_t largest = *std::max_element(sizes.begin(), sizes.end());
  const double keep = t.keep_island * static_cast<double>(largest);
  std::size_t area = 0;
  for (std::size_t i = 0; i < label.size(); ++i) {
    if (label[i] && static_cast<double>(sizes[static_cast<std::size_t>(id[i])]) < keep) {
      label[i] = 0;
    } else if (label[i]) {
      ++area;
    }
  }
  label_components(label, 0, w, h, id, sizes);
  std::vector<std::uint8_t> open(sizes.size(), 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      if (!label[i] && (x == 0 || y == 0 || x == w - 1 || y == h - 1 || fixed[i] == kBg)) {
        open[static_cast<std::size_t>(id[i])] = 1;
      }
    }
  }
  const double hole = t.fill_hole * static_cast<double>(area);
  for (std::size_t i = 0; i < label.size(); ++i) {
    if (!label[i] && !open[static_cast<std::size_t>(id[i])] &&
        static_cast<double>(sizes[static_cast<std::size_t>(id[i])]) < hole) {
      label[i] = 1;
    }
  }
  return true;
}

void dilate(std::vector<std::uint8_t> &on, int w, int h, int r, ThreadPool &pool) {
  if (r <= 0) {
    return;
  }
  std::vector<std::uint8_t> tmp(on.size(), 0);
  rows_parallel(pool, h, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
      const std::uint8_t *row = on.data() + static_cast<std::size_t>(y) * w;
      std::uint8_t *dst = tmp.data() + static_cast<std::size_t>(y) * w;
      int last = -1000000;
      for (int x = 0; x < w + r; ++x) {
        if (x < w && row[x]) {
          last = x;
        }
        const int c = x - r;
        if (c >= 0 && c < w && x - last <= 2 * r) {
          dst[c] = 1;
        }
      }
    }
  });
  pool.parallel_for(static_cast<std::size_t>((w + 63) / 64), [&](std::size_t c) {
    const int x0 = static_cast<int>(c) * 64;
    const int x1 = std::min(w, x0 + 64);
    for (int x = x0; x < x1; ++x) {
      int last = -1000000;
      for (int y = 0; y < h + r; ++y) {
        if (y < h && tmp[static_cast<std::size_t>(y) * w + x]) {
          last = y;
        }
        const int c2 = y - r;
        if (c2 >= 0 && c2 < h) {
          on[static_cast<std::size_t>(c2) * w + x] = y - last <= 2 * r ? 1 : 0;
        }
      }
    }
  });
}

void dilate_sparse(std::vector<std::uint8_t> &on, int w, int h, int r, ThreadPool &pool) {
  if (r <= 0) {
    return;
  }
  if (r > kBlock / 4) {
    dilate(on, w, h, r, pool);
    return;
  }
  const int bw = (w + kBlock - 1) / kBlock;
  const int bh = (h + kBlock - 1) / kBlock;
  std::vector<std::uint8_t> active(static_cast<std::size_t>(bw) * bh, 0);
  pool.parallel_for(static_cast<std::size_t>(bh), [&](std::size_t by) {
    const int y0 = static_cast<int>(by) * kBlock;
    const int y1 = std::min(h, y0 + kBlock);
    for (int y = y0; y < y1; ++y) {
      const std::uint8_t *row = on.data() + static_cast<std::size_t>(y) * w;
      for (int bx = 0; bx < bw; ++bx) {
        std::uint8_t &a = active[by * static_cast<std::size_t>(bw) + static_cast<std::size_t>(bx)];
        if (a) {
          continue;
        }
        const int x1 = std::min(w, (bx + 1) * kBlock);
        for (int x = bx * kBlock; x < x1; ++x) {
          if (row[x]) {
            a = 1;
            break;
          }
        }
      }
    }
  });
  std::vector<std::uint32_t> targets;
  for (int by = 0; by < bh; ++by) {
    for (int bx = 0; bx < bw; ++bx) {
      bool near = false;
      for (int dy = -1; dy <= 1 && !near; ++dy) {
        for (int dx = -1; dx <= 1 && !near; ++dx) {
          const int nx = bx + dx;
          const int ny = by + dy;
          near = nx >= 0 && ny >= 0 && nx < bw && ny < bh && active[static_cast<std::size_t>(ny) * bw + nx];
        }
      }
      if (near) {
        targets.push_back(static_cast<std::uint32_t>(by * bw + bx));
      }
    }
  }
  std::vector<std::uint8_t> out(targets.size() * kBlock * kBlock, 0);
  pool.parallel_for(targets.size(), [&](std::size_t t) {
    const int x0 = static_cast<int>(targets[t] % static_cast<std::uint32_t>(bw)) * kBlock;
    const int y0 = static_cast<int>(targets[t] / static_cast<std::uint32_t>(bw)) * kBlock;
    const int x1 = std::min(w, x0 + kBlock);
    const int y1 = std::min(h, y0 + kBlock);
    const int ry0 = std::max(0, y0 - r);
    const int ry1 = std::min(h, y1 + r);
    std::uint8_t hz[kBlock + kBlock / 2][kBlock] = {};
    const int rr = r;
    for (int y = ry0; y < ry1; ++y) {
      const std::uint8_t *row = on.data() + static_cast<std::size_t>(y) * w;
      for (int x = x0; x < x1; ++x) {
        std::uint8_t v = 0;
        for (int q = std::max(0, x - rr); q <= std::min(w - 1, x + rr) && !v; ++q) {
          v = row[q];
        }
        hz[y - y0 + rr][x - x0] = v ? 1 : 0;
      }
    }
    std::uint8_t *dst = out.data() + t * kBlock * kBlock;
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        std::uint8_t v = 0;
        for (int q = std::max(ry0, y - rr); q <= std::min(ry1 - 1, y + rr) && !v; ++q) {
          v = hz[q - y0 + rr][x - x0];
        }
        dst[(y - y0) * kBlock + (x - x0)] = v;
      }
    }
  });
  pool.parallel_for(targets.size(), [&](std::size_t t) {
    const int x0 = static_cast<int>(targets[t] % static_cast<std::uint32_t>(bw)) * kBlock;
    const int y0 = static_cast<int>(targets[t] / static_cast<std::uint32_t>(bw)) * kBlock;
    const int x1 = std::min(w, x0 + kBlock);
    const int y1 = std::min(h, y0 + kBlock);
    const std::uint8_t *src = out.data() + t * kBlock * kBlock;
    for (int y = y0; y < y1; ++y) {
      std::memcpy(on.data() + static_cast<std::size_t>(y) * w + x0, src + (y - y0) * kBlock,
                  static_cast<std::size_t>(x1 - x0));
    }
  });
}

WorkImage read_rgb(const RgbaReader &read, const IRect &win, int step, ThreadPool &pool) {
  WorkImage img;
  img.w = (win.w + step - 1) / step;
  img.h = (win.h + step - 1) / step;
  img.px.assign(static_cast<std::size_t>(img.w) * img.h * 3, 0.0f);
  const int band = std::max(1, kStripRows / step);
  const std::size_t bands = static_cast<std::size_t>((img.h + band - 1) / band);
  pool.parallel_for(bands, [&](std::size_t b) {
    const int oy0 = static_cast<int>(b) * band;
    const int oy1 = std::min(img.h, oy0 + band);
    const int y0 = oy0 * step;
    const int rows = std::min(win.h, oy1 * step) - y0;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(win.w) * rows * 4);
    read(IRect{win.x, win.y + y0, win.w, rows}, rgba.data(), static_cast<std::size_t>(win.w) * 4);
    std::vector<std::uint64_t> acc(static_cast<std::size_t>(img.w) * 3);
    for (int oy = oy0; oy < oy1; ++oy) {
      std::fill(acc.begin(), acc.end(), 0);
      const int ry0 = oy * step - y0;
      const int ry1 = std::min(rows, ry0 + step);
      for (int ry = ry0; ry < ry1; ++ry) {
        const std::uint8_t *row = rgba.data() + static_cast<std::size_t>(ry) * win.w * 4;
        for (int x = 0; x < win.w; ++x) {
          const std::uint8_t *p = row + static_cast<std::size_t>(x) * 4;
          const std::uint32_t a = p[3];
          const std::uint32_t back = 255u * (255u - a);
          std::uint64_t *o = acc.data() + static_cast<std::size_t>(x / step) * 3;
          o[0] += 2u * p[0] * a + back;
          o[1] += 2u * p[1] * a + back;
          o[2] += 2u * p[2] * a + back;
        }
      }
      for (int ox = 0; ox < img.w; ++ox) {
        const int count = (std::min(win.w, (ox + 1) * step) - ox * step) * (ry1 - ry0);
        const double scale = 1.0 / (2.0 * 255.0 * 255.0 * count);
        float *out = img.px.data() + (static_cast<std::size_t>(oy) * img.w + ox) * 3;
        for (int c = 0; c < 3; ++c) {
          out[c] = static_cast<float>(static_cast<double>(acc[static_cast<std::size_t>(ox) * 3 + c]) * scale);
        }
      }
    }
  });
  Interrupt::check();
  return img;
}

int working_step(const IRect &win, std::size_t work_px) {
  const double area = static_cast<double>(win.w) * win.h;
  const int need = std::max(1, static_cast<int>(std::ceil(std::sqrt(area / static_cast<double>(std::max<std::size_t>(work_px, 64))))));
  static const int kSteps[] = {1, 2, 3, 4, 6, 8, 10, 12, 16, 20, 24, 32, 40, 48, 64};
  for (int k : kSteps) {
    if (k >= need) {
      return k;
    }
  }
  return need;
}

std::vector<std::uint8_t> coarse_inside(const std::vector<std::uint8_t> &region, const IRect &win, int step, int lw,
                                        int lh, ThreadPool &pool) {
  std::vector<std::uint8_t> inside(static_cast<std::size_t>(lw) * lh, 0);
  pool.parallel_for(static_cast<std::size_t>(lh), [&](std::size_t cy) {
    for (int cx = 0; cx < lw; ++cx) {
      int on = 0;
      int all = 0;
      for (int y = static_cast<int>(cy) * step; y < std::min(win.h, (static_cast<int>(cy) + 1) * step); ++y) {
        for (int x = cx * step; x < std::min(win.w, (cx + 1) * step); ++x) {
          on += region[static_cast<std::size_t>(y) * win.w + x] >= 128 ? 1 : 0;
          ++all;
        }
      }
      inside[cy * static_cast<std::size_t>(lw) + static_cast<std::size_t>(cx)] = on * 2 >= all ? 1 : 0;
    }
  });
  return inside;
}

struct TileStore {
  IRect win;
  int tx = 0;
  int ty = 0;
  std::vector<std::int32_t> slot;
  std::vector<std::vector<std::uint8_t>> rgb;

  explicit TileStore(const IRect &window) : win(window) {
    tx = (win.w + kTile - 1) / kTile;
    ty = (win.h + kTile - 1) / kTile;
    slot.assign(static_cast<std::size_t>(tx) * ty, -1);
  }

  void mark(const std::vector<std::uint8_t> &need) {
    for (std::size_t k = 0; k < slot.size(); ++k) {
      if (need[k] && slot[k] < 0) {
        slot[k] = static_cast<std::int32_t>(rgb.size());
        rgb.emplace_back();
      }
    }
  }

  void load(const RgbaReader &read, ThreadPool &pool) {
    std::vector<std::size_t> todo;
    for (std::size_t k = 0; k < slot.size(); ++k) {
      const std::int32_t s = slot[k];
      if (s >= 0 && rgb[static_cast<std::size_t>(s)].empty()) {
        todo.push_back(k);
      }
    }
    pool.parallel_for(todo.size(), [&](std::size_t t) {
      const int i = static_cast<int>(todo[t] % static_cast<std::size_t>(tx));
      const int j = static_cast<int>(todo[t] / static_cast<std::size_t>(tx));
      std::vector<std::uint8_t> rgba(static_cast<std::size_t>(kTile) * kTile * 4);
      const IRect r{win.x + i * kTile, win.y + j * kTile, std::min(kTile, win.w - i * kTile),
                    std::min(kTile, win.h - j * kTile)};
      read(r, rgba.data(), static_cast<std::size_t>(kTile) * 4);
      std::vector<std::uint8_t> &dst = rgb[static_cast<std::size_t>(slot[todo[t]])];
      dst.assign(static_cast<std::size_t>(kTile) * kTile * 3, 0);
      for (int y = 0; y < r.h; ++y) {
        for (int x = 0; x < r.w; ++x) {
          const std::uint8_t *p = rgba.data() + (static_cast<std::size_t>(y) * kTile + x) * 4;
          std::uint8_t *o = dst.data() + (static_cast<std::size_t>(y) * kTile + x) * 3;
          const int a = p[3];
          for (int c = 0; c < 3; ++c) {
            o[c] = static_cast<std::uint8_t>((p[c] * a + 128 * (255 - a) + 127) / 255);
          }
        }
      }
    });
    Interrupt::check();
  }

  const std::uint8_t *pixel(int x, int y) const {
    return rgb[static_cast<std::size_t>(slot[static_cast<std::size_t>(y / kTile) * tx + x / kTile])].data() +
           (static_cast<std::size_t>(y % kTile) * kTile + x % kTile) * 3;
  }

  void colour(int x, int y, int k, float *out) const {
    const int x0 = x * k;
    const int y0 = y * k;
    const int x1 = std::min(win.w, x0 + k);
    const int y1 = std::min(win.h, y0 + k);
    int acc[3] = {0, 0, 0};
    for (int yy = y0; yy < y1; ++yy) {
      for (int xx = x0; xx < x1; ++xx) {
        const std::uint8_t *p = pixel(xx, yy);
        acc[0] += p[0];
        acc[1] += p[1];
        acc[2] += p[2];
      }
    }
    const float n = static_cast<float>((x1 - x0) * (y1 - y0)) * 255.0f;
    for (int c = 0; c < 3; ++c) {
      out[c] = static_cast<float>(acc[c]) / n;
    }
  }
};

struct SparseIndex {
  int tx = 0;
  std::vector<std::int32_t> slot;
  std::vector<std::vector<std::uint32_t>> blocks;

  SparseIndex(int w, int h) {
    tx = (w + kTile - 1) / kTile;
    slot.assign(static_cast<std::size_t>(tx) * ((h + kTile - 1) / kTile), -1);
  }

  void set(int x, int y, std::uint32_t v) {
    std::int32_t &s = slot[static_cast<std::size_t>(y / kTile) * tx + x / kTile];
    if (s < 0) {
      s = static_cast<std::int32_t>(blocks.size());
      blocks.emplace_back(static_cast<std::size_t>(kTile) * kTile, kNoNode);
    }
    blocks[static_cast<std::size_t>(s)][static_cast<std::size_t>(y % kTile) * kTile + x % kTile] = v;
  }

  std::uint32_t get(int x, int y) const {
    const std::int32_t s = slot[static_cast<std::size_t>(y / kTile) * tx + x / kTile];
    return s < 0 ? kNoNode : blocks[static_cast<std::size_t>(s)][static_cast<std::size_t>(y % kTile) * kTile + x % kTile];
  }
};

int next_level(int k) {
  for (int d = k / 3; d > 1; --d) {
    if (k % d == 0) {
      return d;
    }
  }
  return 1;
}

std::vector<std::uint8_t> mixed_cells(const std::vector<std::uint8_t> &low, int lw, int lh) {
  std::vector<std::uint8_t> mixed(static_cast<std::size_t>(lw) * lh, 0);
  for (int cy = 0; cy < lh; ++cy) {
    for (int cx = 0; cx < lw; ++cx) {
      const std::uint8_t v = low[static_cast<std::size_t>(cy) * lw + cx] ? 1 : 0;
      for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
          const int nx = std::clamp(cx + dx, 0, lw - 1);
          const int ny = std::clamp(cy + dy, 0, lh - 1);
          if ((low[static_cast<std::size_t>(ny) * lw + nx] ? 1 : 0) != v) {
            mixed[static_cast<std::size_t>(cy) * lw + cx] = 1;
          }
        }
      }
    }
  }
  return mixed;
}

void upsample_level(const std::vector<std::uint8_t> &low, int lw, int lh, int step, int w, int h, ThreadPool &pool,
                    std::vector<std::uint8_t> &fine, std::vector<std::uint8_t> &band) {
  const std::vector<std::uint8_t> mixed = mixed_cells(low, lw, lh);
  const float sf = static_cast<float>(step);
  auto at = [&](int x, int y) -> float {
    x = std::clamp(x, 0, lw - 1);
    y = std::clamp(y, 0, lh - 1);
    return low[static_cast<std::size_t>(y) * lw + x] ? 1.0f : 0.0f;
  };
  rows_parallel(pool, h, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
      const int cy = std::min(y / step, lh - 1);
      const float fy = (static_cast<float>(y) + 0.5f) / sf - 0.5f;
      const int iy = static_cast<int>(std::floor(fy));
      const float ty = fy - static_cast<float>(iy);
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        const int cx = std::min(x / step, lw - 1);
        const std::size_t c = static_cast<std::size_t>(cy) * lw + cx;
        if (!mixed[c]) {
          const int end = cx == lw - 1 ? w : std::min(w, (cx + 1) * step);
          std::memset(fine.data() + i, low[c] ? 1 : 0, static_cast<std::size_t>(end - x));
          x = end - 1;
          continue;
        }
        const float fx = (static_cast<float>(x) + 0.5f) / sf - 0.5f;
        const int ix = static_cast<int>(std::floor(fx));
        const float tx = fx - static_cast<float>(ix);
        const float v = (at(ix, iy) * (1.0f - tx) + at(ix + 1, iy) * tx) * (1.0f - ty) +
                        (at(ix, iy + 1) * (1.0f - tx) + at(ix + 1, iy + 1) * tx) * ty;
        const long q = std::lround(v * 255.0f);
        fine[i] = q >= 128 ? 1 : 0;
        band[i] = q > 0 && q < 255 ? 1 : 0;
      }
    }
  });
}

void clip_to_region(const std::vector<std::uint8_t> *region, const IRect &win, int to, int w, int h, ThreadPool &pool,
                    std::vector<std::uint8_t> &fine, std::vector<std::uint8_t> &band) {
  const std::vector<std::uint8_t> inside = to == 1 ? std::vector<std::uint8_t>() : coarse_inside(*region, win, to, w, h, pool);
  const std::vector<std::uint8_t> &in = to == 1 ? *region : inside;
  const std::uint8_t on = to == 1 ? 128 : 1;
  rows_parallel(pool, h, [&](int y0, int y1) {
    for (std::size_t i = static_cast<std::size_t>(y0) * w; i < static_cast<std::size_t>(y1) * w; ++i) {
      if (in[i] < on) {
        fine[i] = 0;
        band[i] = 0;
      }
    }
  });
}

std::vector<std::vector<std::uint32_t>> band_strips(const std::vector<std::uint8_t> &band, int w, int h,
                                                    ThreadPool &pool) {
  std::vector<std::vector<std::uint32_t>> strips(static_cast<std::size_t>((h + kRows - 1) / kRows));
  rows_parallel(pool, h, [&](int y0, int y1) {
    std::vector<std::uint32_t> &out = strips[static_cast<std::size_t>(y0 / kRows)];
    for (int y = y0; y < y1; ++y) {
      const std::uint8_t *row = band.data() + static_cast<std::size_t>(y) * w;
      int x = 0;
      while (x < w) {
        if (x + 8 <= w) {
          std::uint64_t word;
          std::memcpy(&word, row + x, sizeof(word));
          if (word == 0) {
            x += 8;
            continue;
          }
        }
        if (row[x]) {
          out.push_back(static_cast<std::uint32_t>(static_cast<std::size_t>(y) * w + x));
        }
        ++x;
      }
    }
  });
  return strips;
}

struct BandNodes {
  BandNodes(int width, int height, int scale) : w(width), h(height), to(scale), index(width, height) {}

  int w;
  int h;
  int to;
  std::vector<std::uint32_t> members;
  SparseIndex index;
  std::vector<float> rgb;
  std::vector<float> src;
  std::vector<float> snk;
  double beta = 0.0;
};

void collect_members(const std::vector<std::vector<std::uint32_t>> &strips, const IRect &win, TileStore &tiles,
                     BandNodes &bn) {
  const int w = bn.w;
  const int to = bn.to;
  std::vector<std::uint32_t> &members = bn.members;
  SparseIndex &index = bn.index;
  std::vector<std::uint8_t> need(static_cast<std::size_t>(tiles.tx) * tiles.ty, 0);
  for (const std::vector<std::uint32_t> &strip : strips) {
    for (std::uint32_t m : strip) {
      const int x = static_cast<int>(m % static_cast<std::uint32_t>(w));
      const int y = static_cast<int>(m / static_cast<std::uint32_t>(w));
      index.set(x, y, static_cast<std::uint32_t>(members.size()));
      members.push_back(m);
      const int tx0 = std::clamp((x - 1) * to, 0, win.w - 1) / kTile;
      const int tx1 = std::clamp((x + 2) * to - 1, 0, win.w - 1) / kTile;
      const int ty0 = std::clamp((y - 1) * to, 0, win.h - 1) / kTile;
      const int ty1 = std::clamp((y + 2) * to - 1, 0, win.h - 1) / kTile;
      for (int j = ty0; j <= ty1; ++j) {
        for (int i = tx0; i <= tx1; ++i) {
          need[static_cast<std::size_t>(j) * tiles.tx + i] = 1;
        }
      }
    }
  }
  tiles.mark(need);
}

void band_colours(BandNodes &bn, const TileStore &tiles, ThreadPool &pool) {
  const int w = bn.w;
  const int to = bn.to;
  const std::vector<std::uint32_t> &members = bn.members;
  std::vector<float> &rgb = bn.rgb;
  rgb.resize(members.size() * 3);
  pool.parallel_for((members.size() + 4095) / 4096, [&](std::size_t c) {
    const std::size_t end = std::min(members.size(), (c + 1) * 4096);
    for (std::size_t f = c * 4096; f < end; ++f) {
      tiles.colour(static_cast<int>(members[f] % static_cast<std::uint32_t>(w)),
                   static_cast<int>(members[f] / static_cast<std::uint32_t>(w)), to, rgb.data() + f * 3);
    }
  });
}

double band_beta(const BandNodes &bn, ThreadPool &pool) {
  const int w = bn.w;
  const int h = bn.h;
  const std::vector<std::uint32_t> &members = bn.members;
  const SparseIndex &index = bn.index;
  const std::vector<float> &rgb = bn.rgb;
  const std::size_t chunks = (members.size() + 4095) / 4096;
  std::vector<double> sums(chunks, 0.0);
  std::vector<double> counts(chunks, 0.0);
  pool.parallel_for(chunks, [&](std::size_t c) {
    const std::size_t end = std::min(members.size(), (c + 1) * 4096);
    for (std::size_t f = c * 4096; f < end; ++f) {
      const int x = static_cast<int>(members[f] % static_cast<std::uint32_t>(w));
      const int y = static_cast<int>(members[f] / static_cast<std::uint32_t>(w));
      for (int k = 0; k < 4; ++k) {
        const int nx = x + kNb[k][0];
        const int ny = y + kNb[k][1];
        if (nx < 0 || nx >= w || ny >= h) {
          continue;
        }
        const std::uint32_t j = index.get(nx, ny);
        if (j == kNoNode) {
          continue;
        }
        sums[c] += dist2(rgb.data() + f * 3, rgb.data() + static_cast<std::size_t>(j) * 3);
        counts[c] += 1.0;
      }
    }
  });
  double sum = 0.0;
  double count = 0.0;
  for (std::size_t c = 0; c < chunks; ++c) {
    sum += sums[c];
    count += counts[c];
  }
  const double beta = sum > 0.0 ? count / (2.0 * sum) : 0.0;
  return beta;
}

void terminal_costs(BandNodes &bn, const Model &model, ThreadPool &pool) {
  const std::vector<std::uint32_t> &members = bn.members;
  const std::vector<float> &rgb = bn.rgb;
  std::vector<float> &src = bn.src;
  std::vector<float> &snk = bn.snk;
  const std::size_t chunks = (members.size() + 4095) / 4096;
  src.resize(members.size());
  snk.resize(members.size());
  pool.parallel_for(chunks, [&](std::size_t c) {
    const std::size_t end = std::min(members.size(), (c + 1) * 4096);
    for (std::size_t f = c * 4096; f < end; ++f) {
      const float dfg = static_cast<float>(model.fg.neg_log(rgb.data() + f * 3));
      const float dbg = static_cast<float>(model.bg.neg_log(rgb.data() + f * 3));
      const float m = std::min(dfg, dbg);
      src[f] = dbg - m;
      snk[f] = dfg - m;
    }
  });
}

struct Piece {
  int bx = 0;
  int by = 0;
};

struct PiecePlan {
  int bw = 0;
  int bh = 0;
  int span = 0;
  int reach = 0;
  std::vector<std::vector<std::uint32_t>> bucket;
  std::vector<Piece> pieces;
};

PiecePlan plan_pieces(const BandNodes &bn, const GrabCutTuning &t) {
  const int w = bn.w;
  const int h = bn.h;
  const std::vector<std::uint32_t> &members = bn.members;
  PiecePlan plan;
  std::vector<std::vector<std::uint32_t>> &bucket = plan.bucket;
  std::vector<Piece> &pieces = plan.pieces;
  plan.bw = (w + kBlock - 1) / kBlock;
  plan.bh = (h + kBlock - 1) / kBlock;
  const int bw = plan.bw;
  const int bh = plan.bh;
  bucket.resize(static_cast<std::size_t>(bw) * bh);
  for (std::size_t f = 0; f < members.size(); ++f) {
    const int x = static_cast<int>(members[f] % static_cast<std::uint32_t>(w));
    const int y = static_cast<int>(members[f] / static_cast<std::uint32_t>(w));
    bucket[static_cast<std::size_t>(y / kBlock) * bw + x / kBlock].push_back(static_cast<std::uint32_t>(f));
  }
  const bool whole = t.cut_block <= 0 || (w <= t.cut_block && h <= t.cut_block);
  plan.span = whole ? std::max(bw, bh) : std::max(1, (t.cut_block + kBlock - 1) / kBlock);
  const int span = plan.span;
  for (int by = 0; by < bh; by += span) {
    for (int bx = 0; bx < bw; bx += span) {
      bool any = false;
      for (int y = by; y < std::min(bh, by + span) && !any; ++y) {
        for (int x = bx; x < std::min(bw, bx + span) && !any; ++x) {
          any = !bucket[static_cast<std::size_t>(y) * bw + x].empty();
        }
      }
      if (any) {
        pieces.push_back({bx, by});
      }
    }
  }
  plan.reach = pieces.size() > 1 ? (t.cut_overlap + kBlock - 1) / kBlock : 0;
  return plan;
}

struct PieceWindow {
  int ox = 0;
  int oy = 0;
  int lw2 = 0;
  int lh2 = 0;
  std::vector<std::uint32_t> local;
  std::vector<std::uint32_t> at;
};

PieceWindow piece_window(const BandNodes &bn, const PiecePlan &plan, std::size_t p) {
  const int w = bn.w;
  const int h = bn.h;
  const std::vector<std::uint32_t> &members = bn.members;
  const int bw = plan.bw;
  const int bh = plan.bh;
  const int span = plan.span;
  const int reach = plan.reach;
  const std::vector<std::vector<std::uint32_t>> &bucket = plan.bucket;
  const std::vector<Piece> &pieces = plan.pieces;
  PieceWindow win;
  std::vector<std::uint32_t> &local = win.local;
  std::vector<std::uint32_t> &at = win.at;
  const int bx0 = std::max(0, pieces[p].bx - reach);
  const int by0 = std::max(0, pieces[p].by - reach);
  const int bx1 = std::min(bw, pieces[p].bx + span + reach);
  const int by1 = std::min(bh, pieces[p].by + span + reach);
  win.ox = bx0 * kBlock;
  win.oy = by0 * kBlock;
  const int ox = win.ox;
  const int oy = win.oy;
  win.lw2 = std::min(w, bx1 * kBlock) - ox;
  win.lh2 = std::min(h, by1 * kBlock) - oy;
  const int lw2 = win.lw2;
  const int lh2 = win.lh2;
  for (int y = by0; y < by1; ++y) {
    for (int x = bx0; x < bx1; ++x) {
      const std::vector<std::uint32_t> &b = bucket[static_cast<std::size_t>(y) * bw + x];
      local.insert(local.end(), b.begin(), b.end());
    }
  }
  at.assign(static_cast<std::size_t>(lw2) * lh2, kNoNode);
  for (std::size_t l = 0; l < local.size(); ++l) {
    const std::uint32_t m = members[local[l]];
    const int x = static_cast<int>(m % static_cast<std::uint32_t>(w)) - ox;
    const int y = static_cast<int>(m / static_cast<std::uint32_t>(w)) - oy;
    at[static_cast<std::size_t>(y) * lw2 + x] = static_cast<std::uint32_t>(l);
  }
  return win;
}

void add_piece_edges(const BandNodes &bn, const PieceWindow &win, const GrabCutTuning &t, const TileStore &tiles,
                     const std::vector<std::uint8_t> &fine, FlowGraph &g) {
  const int w = bn.w;
  const int h = bn.h;
  const int to = bn.to;
  const std::vector<std::uint32_t> &members = bn.members;
  const SparseIndex &index = bn.index;
  const std::vector<float> &rgb = bn.rgb;
  const std::vector<float> &src = bn.src;
  const std::vector<float> &snk = bn.snk;
  const double beta = bn.beta;
  const int ox = win.ox;
  const int oy = win.oy;
  const int lw2 = win.lw2;
  const int lh2 = win.lh2;
  const std::vector<std::uint32_t> &local = win.local;
  const std::vector<std::uint32_t> &at = win.at;
  for (std::size_t l = 0; l < local.size(); ++l) {
    const std::uint32_t f = local[l];
    const int x = static_cast<int>(members[f] % static_cast<std::uint32_t>(w));
    const int y = static_cast<int>(members[f] / static_cast<std::uint32_t>(w));
    float s = src[f];
    float k_snk = snk[f];
    for (int k = 0; k < 4; ++k) {
      for (int dir = 0; dir < 2; ++dir) {
        const int nx = dir == 0 ? x + kNb[k][0] : x - kNb[k][0];
        const int ny = dir == 0 ? y + kNb[k][1] : y - kNb[k][1];
        if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
          continue;
        }
        const std::size_t jn = static_cast<std::size_t>(ny) * w + nx;
        const bool inside = nx >= ox && nx < ox + lw2 && ny >= oy && ny < oy + lh2;
        const std::uint32_t lj = inside ? at[static_cast<std::size_t>(ny - oy) * lw2 + (nx - ox)] : kNoNode;
        if (lj != kNoNode && dir != 0) {
          continue;
        }
        float other[3];
        const std::uint32_t j = lj != kNoNode ? local[lj] : index.get(nx, ny);
        if (j != kNoNode) {
          std::memcpy(other, rgb.data() + static_cast<std::size_t>(j) * 3, sizeof(other));
        } else {
          tiles.colour(nx, ny, to, other);
        }
        const float wt = t.gamma * kInvLen[k] * static_cast<float>(std::exp(-beta * dist2(rgb.data() + f * 3, other)));
        if (lj != kNoNode) {
          g.add_edge(static_cast<std::uint32_t>(l), lj, wt, wt);
        } else if (fine[jn]) {
          s += wt;
        } else {
          k_snk += wt;
        }
      }
    }
    g.add_terminal(static_cast<std::uint32_t>(l), s, k_snk);
  }
}

void cut_piece(const BandNodes &bn, const PiecePlan &plan, std::size_t p, const GrabCutTuning &t,
               const TileStore &tiles, const std::vector<std::uint8_t> &fine, Interrupt *interrupt,
               std::vector<std::uint8_t> &result) {
  const int w = bn.w;
  const std::vector<std::uint32_t> &members = bn.members;
  const int span = plan.span;
  const std::vector<Piece> &pieces = plan.pieces;
  const PieceWindow win = piece_window(bn, plan, p);
  const std::vector<std::uint32_t> &local = win.local;
  FlowGraph g(local.size(), local.size() * 4);
  add_piece_edges(bn, win, t, tiles, fine, g);
  if (interrupt) {
    g.set_cancel([interrupt] { return interrupt->requested(); });
  }
  g.solve(FlowGraph::Solver::BoykovKolmogorov);
  if (g.cancelled()) {
    return;
  }
  const int cx0 = pieces[p].bx * kBlock;
  const int cy0 = pieces[p].by * kBlock;
  const int cx1 = (pieces[p].bx + span) * kBlock;
  const int cy1 = (pieces[p].by + span) * kBlock;
  for (std::size_t l = 0; l < local.size(); ++l) {
    const std::uint32_t m = members[local[l]];
    const int x = static_cast<int>(m % static_cast<std::uint32_t>(w));
    const int y = static_cast<int>(m / static_cast<std::uint32_t>(w));
    if (x >= cx0 && x < cx1 && y >= cy0 && y < cy1) {
      result[local[l]] = g.source_side(static_cast<std::uint32_t>(l)) ? 1 : 0;
    }
  }
}

void refine_level(const RgbaReader &read, const IRect &win, int from, int to, const std::vector<std::uint8_t> &low,
                  int lw, int lh, const std::vector<std::uint8_t> *region, const Model &model, const GrabCutTuning &t,
                  ThreadPool &pool, TileStore &tiles, std::vector<std::uint8_t> &fine, SegmentStats *stats) {
  const int step = from / to;
  const int w = (win.w + to - 1) / to;
  const int h = (win.h + to - 1) / to;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  fine.assign(n, 0);
  std::vector<std::uint8_t> band(n, 0);
  upsample_level(low, lw, lh, step, w, h, pool, fine, band);
  dilate_sparse(band, w, h, t.band, pool);
  if (region) {
    clip_to_region(region, win, to, w, h, pool, fine, band);
  }
  if (!t.refine) {
    return;
  }
  BandNodes bn(w, h, to);
  collect_members(band_strips(band, w, h, pool), win, tiles, bn);
  if (bn.members.empty()) {
    return;
  }
  auto tl = std::chrono::steady_clock::now();
  tiles.load(read, pool);
  if (stats) {
    stats->band_tiles = tiles.rgb.size();
    stats->band_nodes += bn.members.size();
    stats->tile_ms += ms_since(tl);
  }
  band_colours(bn, tiles, pool);
  bn.beta = band_beta(bn, pool);
  terminal_costs(bn, model, pool);
  const PiecePlan plan = plan_pieces(bn, t);
  std::vector<std::uint8_t> result(bn.members.size(), 0);
  Interrupt *interrupt = Interrupt::current();
  tl = std::chrono::steady_clock::now();
  pool.parallel_for(plan.pieces.size(),
                    [&](std::size_t p) { cut_piece(bn, plan, p, t, tiles, fine, interrupt, result); });
  if (stats) {
    stats->band_cut_ms += ms_since(tl);
    stats->band_pieces += plan.pieces.size();
  }
  Interrupt::check();
  for (std::size_t f = 0; f < bn.members.size(); ++f) {
    fine[bn.members[f]] = result[f];
  }
}

void finish_cover(const std::vector<std::uint8_t> &fine, int w, int h, bool hard_edge, ThreadPool &pool,
                  std::vector<std::uint8_t> &cover) {
  cover.assign(fine.size(), 0);
  rows_parallel(pool, h, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
      const std::uint8_t *row = fine.data() + static_cast<std::size_t>(y) * w;
      const std::uint8_t *up = y > 0 ? row - w : row;
      const std::uint8_t *down = y + 1 < h ? row + w : row;
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        const std::uint8_t v = fine[i];
        if (x + 9 <= w) {
          std::uint64_t a;
          std::uint64_t b;
          std::uint64_t c;
          std::memcpy(&a, row + x, 8);
          std::memcpy(&b, up + x, 8);
          std::memcpy(&c, down + x, 8);
          const std::uint64_t same = v ? 0x0101010101010101ull : 0ull;
          if (a == same && b == same && c == same && row[x + 8] == v && (x == 0 || row[x - 1] == v)) {
            std::memset(cover.data() + i, v ? 255 : 0, 8);
            x += 7;
            continue;
          }
        }
        bool edge = false;
        if (!hard_edge) {
          edge = (x > 0 && fine[i - 1] != v) || (x + 1 < w && fine[i + 1] != v) ||
                 (y > 0 && fine[i - static_cast<std::size_t>(w)] != v) ||
                 (y + 1 < h && fine[i + static_cast<std::size_t>(w)] != v);
        }
        if (!edge) {
          cover[i] = v ? 255 : 0;
          continue;
        }
        int on = 0;
        int all = 0;
        for (int dy = -1; dy <= 1; ++dy) {
          for (int dx = -1; dx <= 1; ++dx) {
            const int nx = x + dx;
            const int ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= w || ny >= h) {
              continue;
            }
            on += fine[static_cast<std::size_t>(ny) * w + nx];
            ++all;
          }
        }
        cover[i] = static_cast<std::uint8_t>((on * 255 + all / 2) / all);
      }
    }
  });
}

bool finish(const RgbaReader &read, const IRect &win, int step, std::vector<std::uint8_t> &label, int lw, int lh,
            const std::vector<std::uint8_t> *region, const Model &model, bool hard_edge, const GrabCutTuning &t,
            ThreadPool &pool, SegmentResult &out, SegmentStats *stats) {
  auto t0 = std::chrono::steady_clock::now();
  std::vector<std::uint8_t> fine = std::move(label);
  TileStore tiles(win);
  int level = step;
  int lw_cur = lw;
  int lh_cur = lh;
  while (level > 1) {
    const int next = t.refine ? next_level(level) : 1;
    std::vector<std::uint8_t> finer;
    refine_level(read, win, level, next, fine, lw_cur, lh_cur, region, model, t, pool, tiles, finer, stats);
    fine = std::move(finer);
    level = next;
    lw_cur = (win.w + level - 1) / level;
    lh_cur = (win.h + level - 1) / level;
  }
  out.rect = win;
  finish_cover(fine, win.w, win.h, hard_edge, pool, out.cover);
  if (stats) {
    stats->refine_ms += ms_since(t0);
  }
  return std::any_of(fine.begin(), fine.end(), [](std::uint8_t v) { return v != 0; });
}

void box_blur(std::vector<float> &v, int w, int h, int r) {
  std::vector<float> tmp(v.size());
  for (int pass = 0; pass < 2; ++pass) {
    const bool horiz = pass == 0;
    const int len = horiz ? w : h;
    const int lines = horiz ? h : w;
    for (int l = 0; l < lines; ++l) {
      for (int p = 0; p < len; ++p) {
        float acc = 0.0f;
        int n = 0;
        for (int q = std::max(0, p - r); q <= std::min(len - 1, p + r); ++q) {
          acc += horiz ? v[static_cast<std::size_t>(l) * w + q] : v[static_cast<std::size_t>(q) * w + l];
          ++n;
        }
        (horiz ? tmp[static_cast<std::size_t>(l) * w + p] : tmp[static_cast<std::size_t>(p) * w + l]) =
            acc / static_cast<float>(n);
      }
    }
    v.swap(tmp);
  }
}

float otsu(const std::vector<float> &score) {
  float hi = 0.0f;
  for (float s : score) {
    hi = std::max(hi, s);
  }
  if (hi <= 0.0f) {
    return 1.0f;
  }
  return otsu_threshold(score, hi);
}

std::vector<float> border_barrier(const WorkImage &img, const std::vector<std::uint8_t> &border_side) {
  const int w = img.w;
  const int h = img.h;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::vector<float> d(n, std::numeric_limits<float>::max());
  std::vector<float> hi(n * 3);
  std::vector<float> lo(n * 3);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int s = y == 0 ? 0 : y == h - 1 ? 1 : x == 0 ? 2 : x == w - 1 ? 3 : -1;
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      for (int c = 0; c < 3; ++c) {
        hi[i * 3 + c] = img.px[i * 3 + c];
        lo[i * 3 + c] = img.px[i * 3 + c];
      }
      if (s >= 0 && border_side[static_cast<std::size_t>(s)]) {
        d[i] = 0.0f;
      }
    }
  }
  auto relax = [&](std::size_t i, std::size_t j) {
    if (d[j] == std::numeric_limits<float>::max()) {
      return;
    }
    float nh[3];
    float nl[3];
    float bar = 0.0f;
    for (int c = 0; c < 3; ++c) {
      const float v = img.px[i * 3 + c];
      nh[c] = std::max(hi[j * 3 + c], v);
      nl[c] = std::min(lo[j * 3 + c], v);
      bar = std::max(bar, nh[c] - nl[c]);
    }
    if (bar < d[i]) {
      d[i] = bar;
      for (int c = 0; c < 3; ++c) {
        hi[i * 3 + c] = nh[c];
        lo[i * 3 + c] = nl[c];
      }
    }
  };
  for (int pass = 0; pass < 3; ++pass) {
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (x > 0) {
          relax(i, i - 1);
        }
        if (y > 0) {
          relax(i, i - static_cast<std::size_t>(w));
        }
      }
    }
    for (int y = h - 1; y >= 0; --y) {
      for (int x = w - 1; x >= 0; --x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (x + 1 < w) {
          relax(i, i + 1);
        }
        if (y + 1 < h) {
          relax(i, i + static_cast<std::size_t>(w));
        }
      }
    }
  }
  for (float &v : d) {
    if (v == std::numeric_limits<float>::max()) {
      v = 0.0f;
    }
  }
  return d;
}

std::vector<float> saliency(const WorkImage &img, const GrabCutTuning &t, std::vector<std::uint8_t> &border_side,
                           std::vector<std::uint8_t> &enclosed) {
  const int w = img.w;
  const int h = img.h;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  const int b = std::max(2, static_cast<int>(std::lround(0.04 * std::min(w, h))));
  auto side_of = [&](int x, int y) -> int {
    if (y < b) {
      return 0;
    }
    if (y >= h - b) {
      return 1;
    }
    if (x < b) {
      return 2;
    }
    if (x >= w - b) {
      return 3;
    }
    return -1;
  };
  double mean[4][3] = {};
  double cnt[4] = {};
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int s = side_of(x, y);
      if (s < 0) {
        continue;
      }
      const float *p = img.px.data() + (static_cast<std::size_t>(y) * w + x) * 3;
      for (int c = 0; c < 3; ++c) {
        mean[s][c] += p[c];
      }
      cnt[s] += 1.0;
    }
  }
  for (int s = 0; s < 4; ++s) {
    for (int c = 0; c < 3; ++c) {
      mean[s][c] /= std::max(1.0, cnt[s]);
    }
  }
  double far[4] = {};
  for (int s = 0; s < 4; ++s) {
    for (int o = 0; o < 4; ++o) {
      if (o != s) {
        far[s] += std::sqrt((mean[s][0] - mean[o][0]) * (mean[s][0] - mean[o][0]) +
                            (mean[s][1] - mean[o][1]) * (mean[s][1] - mean[o][1]) +
                            (mean[s][2] - mean[o][2]) * (mean[s][2] - mean[o][2]));
      }
    }
  }
  const int odd = static_cast<int>(std::max_element(far, far + 4) - far);
  double others = 0.0;
  for (int s = 0; s < 4; ++s) {
    others += s == odd ? 0.0 : far[s];
  }
  border_side.assign(4, 1);
  if (far[odd] > 1.5 * others / 3.0 && far[odd] > 0.3) {
    border_side[static_cast<std::size_t>(odd)] = 0;
  }
  std::vector<std::uint8_t> label(n, 2);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int s = side_of(x, y);
      if (s >= 0 && border_side[static_cast<std::size_t>(s)]) {
        label[static_cast<std::size_t>(y) * w + x] = 0;
      }
    }
  }
  std::vector<std::uint8_t> comp(n, 0);
  Gmm border(t.components);
  kmeans_components(img, label, 0, border.k(), comp);
  for (std::size_t i = 0; i < n; ++i) {
    if (label[i] == 0) {
      border.add(comp[i], img.px.data() + i * 3);
    }
  }
  border.finish();
  std::vector<float> u(n);
  std::vector<float> edge_u;
  for (std::size_t i = 0; i < n; ++i) {
    u[i] = static_cast<float>(border.neg_log(img.px.data() + i * 3));
    if (label[i] == 0) {
      edge_u.push_back(u[i]);
    }
  }
  float q = 0.0f;
  if (!edge_u.empty()) {
    const std::size_t at = edge_u.size() * 95 / 100;
    std::nth_element(edge_u.begin(), edge_u.begin() + static_cast<std::ptrdiff_t>(at), edge_u.end());
    q = edge_u[at];
  }
  float hi = 0.0f;
  for (std::size_t i = 0; i < n; ++i) {
    hi = std::max(hi, u[i] - q);
  }
  const std::vector<float> barrier = t.barrier > 0.0f ? border_barrier(img, border_side) : std::vector<float>();
  const float sx = t.centre_sigma * static_cast<float>(w);
  const float sy = t.centre_sigma * static_cast<float>(h);
  std::vector<float> score(n);
  enclosed.assign(barrier.empty() ? 0 : n, 0);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      const float dx = (static_cast<float>(x) + 0.5f - 0.5f * static_cast<float>(w)) / sx;
      const float dy = (static_cast<float>(y) + 0.5f - 0.5f * static_cast<float>(h)) / sy;
      float v = hi > 0.0f ? std::max(0.0f, u[i] - q) / hi : 0.0f;
      if (!barrier.empty() && barrier[i] > t.barrier) {
        v = std::max(v, (barrier[i] - t.barrier) / (1.0f - t.barrier));
        enclosed[i] = 1;
      }
      score[i] = v * std::exp(-0.5f * (dx * dx + dy * dy));
    }
  }
  box_blur(score, w, h, 1);
  return score;
}

bool segment_subject(const WorkImage &img, const std::vector<float> &score, const std::vector<std::uint8_t> &sides,
                     const std::vector<std::uint8_t> &enclosed, float hysteresis, std::vector<std::uint8_t> &fixed,
                     std::vector<std::uint8_t> &label) {
  const int w = img.w;
  const int h = img.h;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  const float cut = otsu(score);
  label.assign(n, 0);
  std::size_t on = 0;
  std::vector<std::uint32_t> stack;
  for (std::size_t i = 0; i < n; ++i) {
    label[i] = score[i] > cut ? 1 : 0;
    if (label[i]) {
      stack.push_back(static_cast<std::uint32_t>(i));
    }
  }
  const float weak = cut * hysteresis;
  if (enclosed.empty()) {
    stack.clear();
  }
  while (!stack.empty()) {
    const std::uint32_t i = stack.back();
    stack.pop_back();
    const int x = static_cast<int>(i % static_cast<std::uint32_t>(w));
    const int y = static_cast<int>(i / static_cast<std::uint32_t>(w));
    const int nb[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
    for (const auto &q : nb) {
      if (q[0] < 0 || q[0] >= w || q[1] < 0 || q[1] >= h) {
        continue;
      }
      const std::size_t j = static_cast<std::size_t>(q[1]) * w + q[0];
      if (!label[j] && enclosed[j] && score[j] > weak) {
        label[j] = 1;
        stack.push_back(static_cast<std::uint32_t>(j));
      }
    }
  }
  for (std::size_t i = 0; i < n; ++i) {
    on += label[i];
  }
  if (on * 200 < n || on * 10 > n * 7) {
    on = 0;
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const float dx = (static_cast<float>(x) + 0.5f) / static_cast<float>(w) - 0.5f;
        const float dy = (static_cast<float>(y) + 0.5f) / static_cast<float>(h) - 0.5f;
        const std::uint8_t v = dx * dx + dy * dy <= 0.09f ? 1 : 0;
        label[static_cast<std::size_t>(y) * w + x] = v;
        on += v;
      }
    }
  }
  fixed.assign(n, kFree);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const int s = y == 0 ? 0 : y == h - 1 ? 1 : x == 0 ? 2 : x == w - 1 ? 3 : -1;
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      if (s >= 0 && sides[static_cast<std::size_t>(s)] && !label[i]) {
        fixed[i] = kBg;
      }
    }
  }
  return on > 0;
}

}

bool object_select(const RgbaReader &read, int width, int height, const ObjectSeed &seed, bool hard_edge,
                   ThreadPool &pool, SegmentResult &out, SegmentStats *stats, const GrabCutTuning &t) {
  const IRect canvas{0, 0, width, height};
  const IRect box = intersect(seed.box, canvas);
  if (box.w < 2 || box.h < 2) {
    return false;
  }
  const int margin = std::max(t.margin_min, static_cast<int>(t.margin_frac * static_cast<float>(std::max(box.w, box.h))));
  const IRect win = intersect(IRect{box.x - margin, box.y - margin, box.w + 2 * margin, box.h + 2 * margin}, canvas);
  auto t0 = std::chrono::steady_clock::now();
  std::vector<std::uint8_t> region(static_cast<std::size_t>(win.w) * win.h, 0);
  if (seed.polygon.size() >= 6) {
    SelectionShape shape;
    shape.kind = ShapeKind::Polygon;
    shape.points = seed.polygon;
    const Coverage cov = rasterize_shape(shape, false, width, height, pool);
    read_selection(cov.grid, win, region.data(), static_cast<std::size_t>(win.w), pool);
  } else {
    for (int y = box.y; y < box.bottom(); ++y) {
      std::memset(region.data() + static_cast<std::size_t>(y - win.y) * win.w + (box.x - win.x), 255,
                  static_cast<std::size_t>(box.w));
    }
  }
  const int step = working_step(win, t.work_px);
  const WorkImage img = read_rgb(read, win, step, pool);
  if (stats) {
    stats->read_ms += ms_since(t0);
    stats->step = step;
  }
  const int lw = img.w;
  const int lh = img.h;
  const std::size_t n = static_cast<std::size_t>(lw) * lh;
  const std::vector<std::uint8_t> inside = coarse_inside(region, win, step, lw, lh, pool);
  std::vector<std::uint8_t> fixed(n, kFree);
  std::vector<std::uint8_t> label(n, 0);
  std::size_t outside = 0;
  for (std::size_t i = 0; i < n; ++i) {
    label[i] = inside[i];
    if (!inside[i]) {
      fixed[i] = kBg;
      ++outside;
    }
  }
  if (outside == n) {
    return false;
  }
  if (outside * 50 < n) {
    for (int y = 0; y < lh; ++y) {
      for (int x = 0; x < lw; ++x) {
        if (x == 0 || y == 0 || x == lw - 1 || y == lh - 1) {
          label[static_cast<std::size_t>(y) * lw + x] = 0;
        }
      }
    }
  }
  Model model(t.components);
  grabcut(img, fixed, label, model, t, pool, stats, true);
  if (!clean(label, fixed, lw, lh, t)) {
    return false;
  }
  return finish(read, win, step, label, lw, lh, &region, model, hard_edge, t, pool, out, stats);
}

std::vector<float> subject_seed_score(const RgbaReader &read, int width, int height, ThreadPool &pool, int &work_w,
                                      int &work_h, const GrabCutTuning &t) {
  const IRect win{0, 0, width, height};
  const WorkImage img = read_rgb(read, win, working_step(win, t.work_px), pool);
  work_w = img.w;
  work_h = img.h;
  std::vector<std::uint8_t> sides;
  std::vector<std::uint8_t> enclosed;
  return saliency(img, t, sides, enclosed);
}

bool subject_select(const RgbaReader &read, int width, int height, SubjectBackend backend, const SubjectPrior *prior,
                    bool hard_edge, ThreadPool &pool, SegmentResult &out, SegmentStats *stats,
                    const GrabCutTuning &t) {
  if (width <= 0 || height <= 0 || (backend == SubjectBackend::Model && (!prior || prior->fg.empty()))) {
    return false;
  }
  const IRect win{0, 0, width, height};
  auto t0 = std::chrono::steady_clock::now();
  const int step = working_step(win, t.work_px);
  const WorkImage img = read_rgb(read, win, step, pool);
  if (stats) {
    stats->read_ms += ms_since(t0);
    stats->step = step;
  }
  const int lw = img.w;
  const int lh = img.h;
  if (lw < 8 || lh < 8) {
    return false;
  }
  t0 = std::chrono::steady_clock::now();
  std::vector<std::uint8_t> sides;
  std::vector<std::uint8_t> enclosed;
  std::vector<float> score;
  if (prior && !prior->fg.empty() && prior->w > 0 && prior->h > 0) {
    sides.assign(4, 1);
    score.resize(static_cast<std::size_t>(lw) * lh);
    for (int y = 0; y < lh; ++y) {
      for (int x = 0; x < lw; ++x) {
        const int px = std::min(prior->w - 1, x * prior->w / lw);
        const int py = std::min(prior->h - 1, y * prior->h / lh);
        score[static_cast<std::size_t>(y) * lw + x] = prior->fg[static_cast<std::size_t>(py) * prior->w + px];
      }
    }
  } else {
    score = saliency(img, t, sides, enclosed);
  }
  std::vector<std::uint8_t> fixed;
  std::vector<std::uint8_t> label;
  const bool seeded = segment_subject(img, score, sides, enclosed, t.hysteresis, fixed, label);
  if (stats) {
    stats->model_ms += ms_since(t0);
  }
  if (!seeded) {
    return false;
  }
  Model model(t.components);
  grabcut(img, fixed, label, model, t, pool, stats, false);
  GrabCutTuning subject = t;
  subject.keep_island = std::max(t.keep_island, 0.15f);
  if (!clean(label, fixed, lw, lh, subject)) {
    return false;
  }
  return finish(read, win, step, label, lw, lh, nullptr, model, hard_edge, t, pool, out, stats);
}

}
