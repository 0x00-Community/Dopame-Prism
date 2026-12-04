#include "content_aware_internal.hpp"

#include "editor/operators/kernels/hash.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace editor {
namespace content_aware_internal {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kFar = std::numeric_limits<float>::max();

float unit(std::uint32_t h) { return static_cast<float>(h >> 8) / 16777216.0f; }

bool same(const Placement &a, const Placement &b) {
  return a.x == b.x && a.y == b.y && a.angle == b.angle && a.scale == b.scale && a.flip == b.flip;
}

using F4 = float __attribute__((vector_size(16)));

F4 load4(const float *p) {
  F4 v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

template <int First> float lane_sum(F4 lo, F4 hi) {
  float sum = 0;
  for (int k = First; k < 4; ++k) {
    sum += lo[k];
  }
  for (int k = 0; k < 4; ++k) {
    sum += hi[k];
  }
  return sum;
}

template <int N> inline void bilinear(const std::vector<float> &plane, int w, float x, float y, float *out) {
  const float fx0 = std::floor(x);
  const float fy0 = std::floor(y);
  const float fx = x - fx0;
  const float fy = y - fy0;
  const std::size_t i =
      (static_cast<std::size_t>(fy0) * static_cast<std::size_t>(w) + static_cast<std::size_t>(fx0)) * N;
  const std::size_t down = static_cast<std::size_t>(w) * N;
  const float *a = &plane[i];
  const float *b = a + N;
  const float *c = a + down;
  const float *d = c + N;
  const float w00 = (1.0f - fx) * (1.0f - fy);
  const float w10 = fx * (1.0f - fy);
  const float w01 = (1.0f - fx) * fy;
  const float w11 = fx * fy;
  constexpr int kWide = N / 4 * 4;
  for (int k = 0; k < kWide; k += 4) {
    const F4 v = load4(a + k) * w00 + load4(b + k) * w10 + load4(c + k) * w01 + load4(d + k) * w11;
    std::memcpy(out + k, &v, sizeof(v));
  }
  for (int k = kWide; k < N; ++k) {
    out[k] = a[k] * w00 + b[k] * w10 + c[k] * w01 + d[k] * w11;
  }
}

void to_target_frame(const Placement &c, float *f, int gradient, int texture) {
  if (c.exact) {
    if (c.flip && gradient >= 0) {
      f[gradient] = -f[gradient];
    }
    return;
  }
  const float *m = c.m;
  if (gradient >= 0) {
    const float gx = f[gradient];
    const float gy = f[gradient + 1];
    f[gradient] = m[0] * gx + m[2] * gy;
    f[gradient + 1] = m[1] * gx + m[3] * gy;
  }
  const float tx = f[texture];
  const float ty = f[texture + 1];
  f[texture] = std::fabs(m[0]) * tx + std::fabs(m[2]) * ty;
  f[texture + 1] = std::fabs(m[1]) * tx + std::fabs(m[3]) * ty;
}

}

void place(Placement &p) {
  const float f = p.flip ? -1.0f : 1.0f;
  if (p.angle == 0.0f && p.scale == 1.0f) {
    p.m[0] = f;
    p.m[1] = 0.0f;
    p.m[2] = 0.0f;
    p.m[3] = 1.0f;
    p.exact = p.x == std::floor(p.x) && p.y == std::floor(p.y);
    return;
  }
  const float c = std::cos(p.angle) * p.scale;
  const float s = std::sin(p.angle) * p.scale;
  p.m[0] = c * f;
  p.m[1] = -s;
  p.m[2] = s * f;
  p.m[3] = c;
  p.exact = false;
}

bool source_step(const Level &l, const Winner &w, int ox, int oy, float out[4]) {
  if (!w.ok) {
    return false;
  }
  const Placement &c = w.at;
  const float x1 = c.x + c.m[0] * static_cast<float>(ox) + c.m[1] * static_cast<float>(oy);
  const float y1 = c.y + c.m[2] * static_cast<float>(ox) + c.m[3] * static_cast<float>(oy);
  float a[kChannels];
  float b[kChannels];
  if (c.exact) {
    const int ax = static_cast<int>(c.x);
    const int ay = static_cast<int>(c.y);
    const int bx = static_cast<int>(x1);
    const int by = static_cast<int>(y1);
    if (bx < 0 || by < 0 || bx >= l.w || by >= l.h || l.hole[l.at(bx, by)]) {
      return false;
    }
    std::copy_n(&l.img[l.at(ax, ay) * kChannels], kChannels, a);
    std::copy_n(&l.img[l.at(bx, by) * kChannels], kChannels, b);
  } else {
    const auto clean = [&](float px, float py) {
      const int ix = static_cast<int>(std::floor(px));
      const int iy = static_cast<int>(std::floor(py));
      return ix >= 0 && iy >= 0 && ix + 1 < l.w && iy + 1 < l.h && !l.hole[l.at(ix, iy)] &&
             !l.hole[l.at(ix + 1, iy)] && !l.hole[l.at(ix, iy + 1)] && !l.hole[l.at(ix + 1, iy + 1)];
    };
    if (!clean(c.x, c.y) || !clean(x1, y1)) {
      return false;
    }
    bilinear<kChannels>(l.img, l.w, c.x, c.y, a);
    bilinear<kChannels>(l.img, l.w, x1, y1, b);
  }
  for (int k = 0; k < 4; ++k) {
    out[k] = (b[k] - a[k]) * (k < 3 ? w.gain[k] : 1.0f);
  }
  return true;
}

TransformMatcher::TransformMatcher(Level &l, int r, std::uint32_t seed, const Adaptation &a, ThreadPool &pool)
    : l_(l), r_(r), seed_(seed), a_(a), pool_(pool) {
  toned_ = a.gain > 1.0f || a.bias > 0.0f;
  moves_ = a.rotation > 0.0f || a.scale > 1.0f || a.mirror;
  const std::size_t n = static_cast<std::size_t>(l.w) * static_cast<std::size_t>(l.h);
  tid_.assign(n, -1);
  for (std::size_t k = 0; k < l.targets.size(); ++k) {
    tid_[static_cast<std::size_t>(l.targets[k])] = static_cast<int>(k);
  }
  clear_.assign(n, 0);
  for (int y = 0; y < l.h; ++y) {
    for (int x = 0; x < l.w; ++x) {
      const std::size_t i = l.at(x, y);
      clear_[i] = l.hole[i] ? 0 : static_cast<std::uint8_t>(std::min({x + 1, y + 1, l.w - x, l.h - y, 255}));
    }
  }
  const auto relax = [&](int x, int y, int nx, int ny) {
    if (nx < 0 || ny < 0 || nx >= l.w || ny >= l.h) {
      return;
    }
    std::uint8_t &d = clear_[l.at(x, y)];
    d = std::min<std::uint8_t>(d, static_cast<std::uint8_t>(std::min(255, clear_[l.at(nx, ny)] + 1)));
  };
  for (int y = 0; y < l.h; ++y) {
    for (int x = 0; x < l.w; ++x) {
      relax(x, y, x - 1, y);
      relax(x, y, x - 1, y - 1);
      relax(x, y, x, y - 1);
      relax(x, y, x + 1, y - 1);
    }
  }
  for (int y = l.h - 1; y >= 0; --y) {
    for (int x = l.w - 1; x >= 0; --x) {
      relax(x, y, x + 1, y);
      relax(x, y, x + 1, y + 1);
      relax(x, y, x, y + 1);
      relax(x, y, x - 1, y + 1);
    }
  }
  const std::size_t count = l.targets.size();
  match_.assign(count, Placement{});
  dist_.assign(count, kFar);
  set_.assign(count, 0);
  if (toned_) {
    tone_.assign(count, Tone{});
  }
}

template <typename F> void TransformMatcher::each_target(const F &fn) {
  constexpr std::size_t kChunk = 256;
  const std::size_t count = l_.targets.size();
  pool_.parallel_for((count + kChunk - 1) / kChunk, [&](std::size_t chunk) {
    const std::size_t end = std::min(count, (chunk + 1) * kChunk);
    for (std::size_t k = chunk * kChunk; k < end; ++k) {
      fn(k);
    }
  });
}

void TransformMatcher::set_winners(std::vector<Winner> *winners) {
  winners_ = winners;
  if (winners_) {
    winners_->assign(l_.holes.size(), Winner{});
  }
}

int TransformMatcher::need(const Placement &c) const {
  if (c.exact) {
    return r_ + 1;
  }
  const float reach = static_cast<float>(r_) * c.scale * (c.angle != 0.0f ? 1.41421356f : 1.0f);
  return static_cast<int>(std::floor(reach + 1.5f)) + 1;
}

bool TransformMatcher::valid(int p, const Placement &c) const {
  const long rx = std::lround(c.x);
  const long ry = std::lround(c.y);
  if (rx < 0 || ry < 0 || rx >= l_.w || ry >= l_.h) {
    return false;
  }
  const std::size_t i = l_.at(static_cast<int>(rx), static_cast<int>(ry));
  if ((!l_.allow.empty() && !l_.allow[i]) || clear_[i] < need(c)) {
    return false;
  }
  if (a_.anchored) {
    const float tol = a_.reach + 0.5f;
    if (std::fabs(c.x - static_cast<float>(p % l_.w) - a_.anchor_x) > tol ||
        std::fabs(c.y - static_cast<float>(p / l_.w) - a_.anchor_y) > tol) {
      return false;
    }
  }
  return true;
}

void TransformMatcher::sample(const Placement &c, int dx, int dy, float *out) const {
  if (c.exact) {
    const int sx = static_cast<int>(c.x) + (c.flip ? -dx : dx);
    const int sy = static_cast<int>(c.y) + dy;
    std::copy_n(&l_.img[l_.at(sx, sy) * kChannels], kChannels, out);
  } else {
    const float fx = static_cast<float>(dx);
    const float fy = static_cast<float>(dy);
    bilinear<kChannels>(l_.img, l_.w, c.x + c.m[0] * fx + c.m[1] * fy, c.y + c.m[2] * fx + c.m[3] * fy, out);
  }
  to_target_frame(c, out, -1, 4);
}

template <bool Exact, bool Toned>
float TransformMatcher::distance_as(int p, const Placement &c, float bound, Tone &tone) const {
  const int px = p % l_.w;
  const int py = p / l_.w;
  const int stride = Exact ? 1 : 2;
  const int dx0 = std::max(-r_, -px);
  const int dx1 = std::min(r_, l_.w - 1 - px);
  const int side = 2 * r_ / stride + 1;
  const int area = side * side;
  F4 lo = {};
  F4 hi = {};
  F4 sa = {};
  F4 sb = {};
  F4 sab = {};
  F4 sbb = {};
  F4 saa = {};
  F4 ka = {};
  F4 kb = {};
  F4 kbb = {};
  F4 kaa = {};
  int nk = 0;
  int n = 0;
  const float limit = bound == kFar ? kFar : bound * static_cast<float>(area);
  constexpr int first = Toned ? 3 : 0;
  const int sx = static_cast<int>(c.x);
  const int sy = static_cast<int>(c.y);
  const int step = (c.flip ? -1 : 1) * kFeatures;
  const F4 flip = {c.flip ? -1.0f : 1.0f, 1.0f, 1.0f, 1.0f};
  for (int dy = -r_; dy <= r_; dy += stride) {
    const int y = py + dy;
    if (y < 0 || y >= l_.h) {
      continue;
    }
    const float *row = &l_.feat[l_.at(px, y) * kFeatures];
    const std::uint8_t *known = known_ ? &(*known_)[l_.at(px, y)] : nullptr;
    const std::uint8_t *holes = &l_.hole[l_.at(px, y)];
    const float *src = Exact ? &l_.feat[l_.at(sx, sy + dy) * kFeatures] : nullptr;
    const int start = Exact ? dx0 : dx0 + ((dx0 + r_) & 1);
    for (int dx = start; dx <= dx1; dx += stride) {
      if (known && !known[dx]) {
        continue;
      }
      const float *a = row + dx * kFeatures;
      F4 b0;
      F4 b1;
      if (Exact) {
        const float *f = src + dx * step;
        b0 = load4(f);
        b1 = load4(f + 4) * flip;
      } else {
        const float fx = static_cast<float>(dx);
        const float fy = static_cast<float>(dy);
        float b[kFeatures];
        bilinear<kFeatures>(l_.feat, l_.w, c.x + c.m[0] * fx + c.m[1] * fy, c.y + c.m[2] * fx + c.m[3] * fy, b);
        to_target_frame(c, b, 4, 6);
        b0 = load4(b);
        b1 = load4(b + 4);
      }
      const F4 a0 = load4(a);
      if (Toned) {
        sa += a0;
        sb += b0;
        sab += a0 * b0;
        sbb += b0 * b0;
        saa += a0 * a0;
        if (!holes[dx]) {
          ka += a0;
          kb += b0;
          kbb += b0 * b0;
          kaa += a0 * a0;
          ++nk;
        }
      }
      const F4 e0 = a0 - b0;
      const F4 e1 = load4(a + 4) - b1;
      lo += e0 * e0;
      hi += e1 * e1;
      ++n;
      if (!Exact && lane_sum<first>(lo, hi) > limit) {
        return kFar;
      }
    }
    if (lane_sum<first>(lo, hi) > limit) {
      return kFar;
    }
  }
  float lanes[kFeatures];
  std::memcpy(lanes, &lo, sizeof(lo));
  std::memcpy(lanes + 4, &hi, sizeof(hi));
  if (n == 0 || (known_ && n * 3 < area)) {
    return kFar;
  }
  if (Toned) {
    const double dn = n;
    for (int k = 0; k < 3; ++k) {
      const double s[5] = {sa[k], sb[k], sab[k], sbb[k], saa[k]};
      const double ma = s[0] / dn;
      const double mb = s[1] / dn;
      double g = tone.gain[k];
      if (nk * 3 >= n) {
        const double dk = nk;
        const double kma = ka[k] / dk;
        const double kmb = kb[k] / dk;
        const double kvb = kbb[k] / dk - kmb * kmb;
        const double kva = kaa[k] / dk - kma * kma;
        g = kvb > 1e-3 ? std::sqrt(std::max(0.0, kva) / kvb) : 1.0;
      }
      g = std::clamp(g, 1.0 / static_cast<double>(a_.gain), static_cast<double>(a_.gain));
      const double beta = std::clamp(ma - g * mb, -static_cast<double>(a_.bias), static_cast<double>(a_.bias));
      const double res =
          s[4] - 2.0 * g * s[2] - 2.0 * beta * s[0] + g * g * s[3] + 2.0 * g * beta * s[1] + dn * beta * beta;
      lanes[k] = static_cast<float>(std::max(0.0, res));
      tone.gain[k] = static_cast<float>(g);
      tone.bias[k] = static_cast<float>(beta);
    }
  }
  float sum = 0;
  for (int k = 0; k < kFeatures; ++k) {
    sum += lanes[k];
  }
  return sum / static_cast<float>(n);
}

float TransformMatcher::distance(int p, const Placement &c, float bound, Tone &tone) const {
  if (toned_) {
    return c.exact ? distance_as<true, true>(p, c, bound, tone) : distance_as<false, true>(p, c, bound, tone);
  }
  return c.exact ? distance_as<true, false>(p, c, bound, tone) : distance_as<false, false>(p, c, bound, tone);
}

void TransformMatcher::try_candidate(int p, std::size_t t, const Placement &c, const Tone &prior) {
  if ((set_[t] && same(c, match_[t])) || !valid(p, c)) {
    return;
  }
  Tone tone = prior;
  const float d = distance(p, c, dist_[t], tone);
  if (d < dist_[t] || !set_[t]) {
    dist_[t] = d;
    match_[t] = c;
    set_[t] = 1;
    if (toned_) {
      tone_[t] = tone;
    }
  }
}

float TransformMatcher::wrap(float angle) const {
  if (a_.rotation >= kPi) {
    while (angle > kPi) {
      angle -= 2.0f * kPi;
    }
    while (angle <= -kPi) {
      angle += 2.0f * kPi;
    }
    return angle;
  }
  return std::clamp(angle, -a_.rotation, a_.rotation);
}

Placement TransformMatcher::random_placement(int p, std::uint32_t h) const {
  Placement c;
  if (a_.anchored) {
    const int span = static_cast<int>(a_.reach);
    c.x = std::round(static_cast<float>(p % l_.w) + a_.anchor_x) +
          static_cast<float>(static_cast<int>(h % static_cast<std::uint32_t>(2 * span + 1)) - span);
    c.y = std::round(static_cast<float>(p / l_.w) + a_.anchor_y) +
          static_cast<float>(static_cast<int>((h >> 16) % static_cast<std::uint32_t>(2 * span + 1)) - span);
  } else {
    const int s = l_.centers[h % l_.centers.size()];
    c.x = static_cast<float>(s % l_.w);
    c.y = static_cast<float>(s / l_.w);
  }
  const std::uint32_t g = hash3(h, 0x51u, seed_);
  if (a_.rotation > 0.0f) {
    c.angle = wrap((2.0f * unit(g) - 1.0f) * a_.rotation);
  }
  if (a_.scale > 1.0f) {
    c.scale = std::exp((2.0f * unit(hash3(g, 0x52u, seed_)) - 1.0f) * std::log(a_.scale));
  }
  if (a_.mirror) {
    c.flip = (g & 1u) != 0;
  }
  place(c);
  return c;
}

void TransformMatcher::carry(const TransformMatcher &coarse) {
  const Level &c = coarse.l_;
  each_target([&](std::size_t t) {
    const int p = l_.targets[t];
    const int x = p % l_.w;
    const int y = p / l_.w;
    const int cx = std::min(x / 2, c.w - 1);
    const int cy = std::min(y / 2, c.h - 1);
    const int ct = coarse.tid_[c.at(cx, cy)];
    if (ct < 0 || !coarse.set_[static_cast<std::size_t>(ct)]) {
      return;
    }
    const Placement &from = coarse.match_[static_cast<std::size_t>(ct)];
    const float ox = (static_cast<float>(x) - 0.5f) * 0.5f - static_cast<float>(cx);
    const float oy = (static_cast<float>(y) - 0.5f) * 0.5f - static_cast<float>(cy);
    Placement f = from;
    f.x = 2.0f * (from.x + from.m[0] * ox + from.m[1] * oy) + 0.5f;
    f.y = 2.0f * (from.y + from.m[2] * ox + from.m[3] * oy) + 0.5f;
    place(f);
    if (valid(p, f)) {
      match_[t] = f;
      set_[t] = 1;
      if (toned_ && coarse.toned_) {
        tone_[t] = coarse.tone_[static_cast<std::size_t>(ct)];
      }
    }
  });
}

void TransformMatcher::randomize(std::uint32_t round) {
  each_target([&](std::size_t t) {
    const int p = l_.targets[t];
    if (!set_[t] || !valid(p, match_[t])) {
      set_[t] = 0;
      Placement c;
      if (a_.anchored) {
        c.x = std::round(static_cast<float>(p % l_.w) + a_.anchor_x);
        c.y = std::round(static_cast<float>(p / l_.w) + a_.anchor_y);
        place(c);
        if (valid(p, c)) {
          match_[t] = c;
          set_[t] = 1;
        }
      }
      for (std::uint32_t k = 0; k < 16 && !set_[t]; ++k) {
        c = random_placement(p, hash3(static_cast<std::uint32_t>(p), round * 16 + k, seed_));
        if (valid(p, c)) {
          match_[t] = c;
          set_[t] = 1;
        }
      }
      if (!set_[t] && !a_.anchored) {
        const int s = l_.centers[hash3(static_cast<std::uint32_t>(p), round, seed_) % l_.centers.size()];
        c = Placement{};
        c.x = static_cast<float>(s % l_.w);
        c.y = static_cast<float>(s / l_.w);
        place(c);
        match_[t] = c;
        set_[t] = 1;
      }
    }
    Tone tone = tone_of(t);
    dist_[t] = set_[t] ? distance(p, match_[t], kFar, tone) : kFar;
    if (toned_ && set_[t]) {
      tone_[t] = tone;
    }
  });
}

void TransformMatcher::improve(int p, std::size_t t, int nx, int ny, int y0, int y1, int ox, int oy) {
  if (nx < 0 || ny < y0 || nx >= l_.w || ny >= y1) {
    return;
  }
  const int nt = tid_[l_.at(nx, ny)];
  if (nt < 0 || !set_[static_cast<std::size_t>(nt)]) {
    return;
  }
  Placement c = match_[static_cast<std::size_t>(nt)];
  c.x += c.m[0] * static_cast<float>(ox) + c.m[1] * static_cast<float>(oy);
  c.y += c.m[2] * static_cast<float>(ox) + c.m[3] * static_cast<float>(oy);
  try_candidate(p, t, c, tone_of(static_cast<std::size_t>(nt)));
}

void TransformMatcher::random_search(int p, std::size_t t, std::uint32_t pass) {
  if (!set_[t]) {
    return;
  }
  const Placement start = match_[t];
  const float range = a_.scale > 1.0f ? std::log(a_.scale) : 0.0f;
  const float origin = a_.scale > 1.0f ? std::log(start.scale) : 0.0f;
  const int top = a_.anchored ? std::max(1, static_cast<int>(a_.reach)) : std::max(l_.w, l_.h);
  std::uint32_t k = 0;
  for (int radius = top; radius >= 1; radius /= 2, ++k) {
    const std::uint32_t h = hash3(static_cast<std::uint32_t>(p), pass * 64 + k, seed_ ^ 0xA5A5A5A5u);
    Placement c = start;
    c.x += static_cast<float>(static_cast<int>(h % static_cast<std::uint32_t>(2 * radius + 1)) - radius);
    c.y += static_cast<float>(static_cast<int>((h >> 16) % static_cast<std::uint32_t>(2 * radius + 1)) - radius);
    if (moves_) {
      const std::uint32_t g = hash3(static_cast<std::uint32_t>(p), pass * 64 + k, seed_ ^ 0x3C3C3C3Cu);
      const float frac = static_cast<float>(radius) / static_cast<float>(top);
      if (a_.rotation > 0.0f) {
        c.angle = wrap(start.angle + (2.0f * unit(g) - 1.0f) * a_.rotation * frac);
      }
      if (a_.scale > 1.0f) {
        const float ls = origin + (2.0f * unit(hash3(g, 0x53u, seed_)) - 1.0f) * range * frac;
        c.scale = std::exp(std::clamp(ls, -range, range));
      }
      if (a_.mirror && k == 0) {
        c.flip = (g & 1u) != 0;
      }
    }
    if (moves_) {
      place(c);
    }
    try_candidate(p, t, c, tone_of(t));
  }
  if (a_.rotation > 0.0f || a_.scale > 1.0f) {
    Placement c = match_[t];
    c.x = std::round(c.x);
    c.y = std::round(c.y);
    c.angle = 0.0f;
    c.scale = 1.0f;
    place(c);
    try_candidate(p, t, c, tone_of(t));
  }
  try_candidate(p, t, random_placement(p, hash3(static_cast<std::uint32_t>(p), pass + 1000, seed_)),
                tone_of(t));
}

void TransformMatcher::search(int pass) {
  const int bands = (l_.h + kBand - 1) / kBand;
  pool_.parallel_for(static_cast<std::size_t>(bands), [&](std::size_t b) {
    const int y0 = static_cast<int>(b) * kBand;
    const int y1 = std::min(l_.h, y0 + kBand);
    const bool forward = pass % 2 == 0;
    const int step = forward ? 1 : -1;
    const std::size_t from = l_.band_start[b];
    const std::size_t to = l_.band_start[b + 1];
    for (std::size_t j = 0; j < to - from; ++j) {
      const std::size_t t = forward ? from + j : to - 1 - j;
      const int p = l_.targets[t];
      const int x = p % l_.w;
      const int y = p / l_.w;
      improve(p, t, x - step, y, y0, y1, step, 0);
      improve(p, t, x, y - step, y0, y1, 0, step);
      random_search(p, t, static_cast<std::uint32_t>(pass));
    }
  });
}

float TransformMatcher::sigma2() const {
  std::vector<float> d;
  d.reserve(dist_.size());
  for (float v : dist_) {
    if (v < kFar) {
      d.push_back(v);
    }
  }
  if (d.empty()) {
    return 1.0f;
  }
  std::nth_element(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(d.size() / 4), d.end());
  return std::max(d[d.size() / 4], 1e-6f);
}

void TransformMatcher::vote(bool winner) {
  const float s2 = sigma2();
  weight_.resize(dist_.size());
  each_target([&](std::size_t t) {
    weight_[t] = static_cast<float>(std::exp(-static_cast<double>(dist_[t]) / (2.0 * s2)));
  });
  const std::size_t holes = l_.holes.size();
  std::vector<float> fresh(holes * kChannels);
  std::vector<std::uint8_t> got(holes, 0);
  const auto value = [&](std::size_t t, int dx, int dy, float *v) {
    const Placement &c = match_[t];
    if (c.exact) {
      const float *f =
          &l_.img[l_.at(static_cast<int>(c.x) + (c.flip ? -dx : dx), static_cast<int>(c.y) + dy) * kChannels];
      for (int k = 0; k < kChannels; ++k) {
        v[k] = f[k];
      }
    } else {
      sample(c, dx, dy, v);
    }
    if (toned_) {
      for (int k = 0; k < 3; ++k) {
        v[k] = tone_[t].gain[k] * v[k] + tone_[t].bias[k];
      }
    }
  };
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
      std::size_t best_t = 0;
      int best_dx = 0;
      int best_dy = 0;
      for (int dy = -r_; dy <= r_; ++dy) {
        for (int dx = -r_; dx <= r_; ++dx) {
          const int px = x - dx;
          const int py = y - dy;
          if (px < 0 || py < 0 || px >= l_.w || py >= l_.h) {
            continue;
          }
          const int ti = tid_[l_.at(px, py)];
          if (ti < 0) {
            continue;
          }
          const std::size_t t = static_cast<std::size_t>(ti);
          if (!set_[t] || (known_ && dist_[t] == kFar)) {
            continue;
          }
          const double w = weight_[t];
          if (winner) {
            if (w > best) {
              best = w;
              best_t = t;
              best_dx = dx;
              best_dy = dy;
            }
            continue;
          }
          float v[kChannels];
          value(t, dx, dy, v);
          for (int k = 0; k < kChannels; ++k) {
            acc[k] += w * v[k];
            plain[k] += v[k];
          }
          wsum += w;
          ++count;
        }
      }
      if (winner && best >= 0) {
        float v[kChannels];
        value(best_t, best_dx, best_dy, v);
        for (int k = 0; k < kChannels; ++k) {
          acc[k] = v[k];
        }
        wsum = 1;
        if (winners_) {
          const Placement &c = match_[best_t];
          Winner &win = (*winners_)[h];
          win.ok = true;
          win.at = c;
          const float fx = static_cast<float>(best_dx);
          const float fy = static_cast<float>(best_dy);
          win.at.x = c.x + c.m[0] * fx + c.m[1] * fy;
          win.at.y = c.y + c.m[2] * fx + c.m[3] * fy;
          for (int k = 0; k < 3; ++k) {
            win.gain[k] = toned_ ? tone_[best_t].gain[k] : 1.0f;
          }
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
  if (winner) {
    return;
  }
  features(l_, false);
  each_target([&](std::size_t t) {
    if (!set_[t]) {
      return;
    }
    Tone tone = tone_of(t);
    dist_[t] = distance(l_.targets[t], match_[t], kFar, tone);
    if (toned_) {
      tone_[t] = tone;
    }
  });
}

}
}
