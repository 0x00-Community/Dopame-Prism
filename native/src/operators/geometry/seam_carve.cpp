#include "editor/operators/geometry/seam_carve.hpp"

#include "editor/base/color_math.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/resize.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace editor {

namespace {

RgbaImage transpose(const RgbaImage &a) {
  RgbaImage t;
  t.w = a.h;
  t.h = a.w;
  t.px.resize(a.px.size());
  for (int y = 0; y < a.h; ++y) {
    for (int x = 0; x < a.w; ++x) {
      const std::uint8_t *s = a.px.data() + (static_cast<std::size_t>(y) * a.w + x) * 4;
      std::uint8_t *d = t.px.data() + (static_cast<std::size_t>(x) * t.w + y) * 4;
      std::copy(s, s + 4, d);
    }
  }
  return t;
}

float luminance(const std::uint8_t *p) { return (luma601(p[0], p[1], p[2])) * (p[3] / 255.0f) + p[3] * 0.25f; }

std::uint32_t bits(float v) {
  std::uint32_t b;
  std::memcpy(&b, &v, sizeof b);
  return b;
}

float gradient(const float *l, const float *up, const float *down, int x, int cw) {
  return std::fabs(l[std::min(x + 1, cw - 1)] - l[std::max(x - 1, 0)]) + std::fabs(down[x] - up[x]);
}

float path_cost(const float *prev, const float *l, const float *above, const float *energy, int x, int cw, int &pick) {
  const float up = std::fabs(l[std::min(x + 1, cw - 1)] - l[std::max(x - 1, 0)]);
  float best = prev[x] + up;
  pick = 0;
  if (x > 0) {
    const float left = prev[x - 1] + up + std::fabs(above[x] - l[x - 1]);
    if (left < best) {
      best = left;
      pick = -1;
    }
  }
  if (x + 1 < cw) {
    const float right = prev[x + 1] + up + std::fabs(above[x] - l[x + 1]);
    if (right < best) {
      best = right;
      pick = 1;
    }
  }
  return best + energy[x];
}

float inner_cost(const float *prev, const float *l, const float *above, const float *energy, int x) {
  const float up = std::fabs(l[x + 1] - l[x - 1]);
  float best = prev[x] + up;
  const float left = prev[x - 1] + up + std::fabs(above[x] - l[x - 1]);
  best = left < best ? left : best;
  const float right = prev[x + 1] + up + std::fabs(above[x] - l[x + 1]);
  best = right < best ? right : best;
  return best + energy[x];
}

template <typename F> void each_rows(ThreadPool *pool, int h, const F &fn) {
  constexpr int kRows = 64;
  if (pool && h > kRows) {
    pool->parallel_for(static_cast<std::size_t>((h + kRows - 1) / kRows), [&](std::size_t b) {
      const int y0 = static_cast<int>(b) * kRows;
      fn(y0, std::min(h, y0 + kRows));
    });
  } else if (h > 0) {
    fn(0, h);
  }
}

template <typename T> void shift_row(T *base, int s, int cw, bool left) {
  if (left) {
    std::memmove(base + 1, base, static_cast<std::size_t>(s) * sizeof(T));
  } else {
    std::memmove(base + s, base + s + 1, static_cast<std::size_t>(cw - s - 1) * sizeof(T));
  }
}

}

SeamCarver::SeamCarver(const RgbaImage &image, ThreadPool *pool, const std::vector<float> *bias)
    : pool_(pool), w_(image.w), h_(image.h), cw_(image.w), off_(static_cast<std::size_t>(std::max(image.h, 0)), 0) {
  const std::size_t n = static_cast<std::size_t>(std::max(w_, 0)) * static_cast<std::size_t>(std::max(h_, 0));
  if (bias && bias->size() == n) {
    bias_ = *bias;
  }
  idx_.resize(n);
  lum_.resize(n);
  energy_.resize(n);
  cost_.resize(n);
  each_rows(pool_, h_, [&](int y0, int y1) {
    for (std::size_t i = row(y0); i < row(y1 - 1) + static_cast<std::size_t>(w_); ++i) {
      lum_[i] = luminance(image.px.data() + i * 4);
    }
  });
  each_rows(pool_, h_, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
      for (int x = 0; x < w_; ++x) {
        idx_[row(y) + static_cast<std::size_t>(x)] = x;
        energy_[row(y) + static_cast<std::size_t>(x)] = energy_at(x, y);
      }
    }
  });
  for (int y = 0; y < h_; ++y) {
    float *costs = cost_.data() + row(y);
    for (int x = 0; x < w_; ++x) {
      int pick = 0;
      costs[x] = y == 0 ? energy_[static_cast<std::size_t>(x)] : cell(x, y, pick);
    }
  }
}

std::size_t SeamCarver::row(int y) const {
  return static_cast<std::size_t>(y) * static_cast<std::size_t>(w_) +
         static_cast<std::size_t>(off_[static_cast<std::size_t>(y)]);
}

float SeamCarver::energy_at(int x, int y) const {
  const float e = gradient(lum_.data() + row(y), lum_.data() + row(std::max(y - 1, 0)),
                           lum_.data() + row(std::min(y + 1, h_ - 1)), x, cw_);
  return bias_.empty() ? e : e + bias_[row(y) + static_cast<std::size_t>(x)];
}

float SeamCarver::cell(int x, int y, int &pick) const {
  return path_cost(cost_.data() + row(y - 1), lum_.data() + row(y), lum_.data() + row(y - 1),
                   energy_.data() + row(y), x, cw_, pick);
}

std::vector<int> SeamCarver::seam() const {
  std::vector<int> seam(static_cast<std::size_t>(std::max(h_, 0)));
  if (h_ <= 0 || cw_ <= 0) {
    return seam;
  }
  const float *last = cost_.data() + row(h_ - 1);
  seam[static_cast<std::size_t>(h_ - 1)] = static_cast<int>(std::min_element(last, last + cw_) - last);
  for (int y = h_ - 1; y > 0; --y) {
    const int x = seam[static_cast<std::size_t>(y)];
    int pick = 0;
    cell(x, y, pick);
    seam[static_cast<std::size_t>(y - 1)] = x + pick;
  }
  return seam;
}

void SeamCarver::near_seam(const std::vector<int> &seam, int y, int &lo, int &hi) const {
  lo = seam[static_cast<std::size_t>(y)];
  hi = lo;
  for (int k = std::max(y - 1, 0); k <= std::min(y + 1, h_ - 1); ++k) {
    lo = std::min(lo, seam[static_cast<std::size_t>(k)]);
    hi = std::max(hi, seam[static_cast<std::size_t>(k)]);
  }
  lo = std::max(lo - 1, 0);
  hi = std::min(hi, cw_ - 1);
}

void SeamCarver::remove(const std::vector<int> &seam) {
  if (cw_ <= 0) {
    return;
  }
  auto shift = [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
      const int s = seam[static_cast<std::size_t>(y)];
      const std::size_t base = row(y);
      const bool left = s < cw_ - 1 - s;
      shift_row(idx_.data() + base, s, cw_, left);
      shift_row(lum_.data() + base, s, cw_, left);
      shift_row(energy_.data() + base, s, cw_, left);
      shift_row(cost_.data() + base, s, cw_, left);
      if (!bias_.empty()) {
        shift_row(bias_.data() + base, s, cw_, left);
      }
      if (left) {
        ++off_[static_cast<std::size_t>(y)];
      }
    }
  };
  each_rows(pool_, h_, shift);
  --cw_;
  if (cw_ == 0) {
    return;
  }
  for (int y = 0; y < h_; ++y) {
    int lo = 0;
    int hi = 0;
    near_seam(seam, y, lo, hi);
    const float *l = lum_.data() + row(y);
    const float *up = lum_.data() + row(std::max(y - 1, 0));
    const float *down = lum_.data() + row(std::min(y + 1, h_ - 1));
    float *energy = energy_.data() + row(y);
    const float *bias = bias_.empty() ? nullptr : bias_.data() + row(y);
    for (int x = lo; x <= hi; ++x) {
      energy[x] = bias ? gradient(l, up, down, x, cw_) + bias[x] : gradient(l, up, down, x, cw_);
    }
  }
  int changed_lo = 1;
  int changed_hi = 0;
  for (int y = 0; y < h_; ++y) {
    int lo = 0;
    int hi = 0;
    near_seam(seam, y, lo, hi);
    if (changed_lo <= changed_hi) {
      lo = std::min(lo, std::max(changed_lo - 1, 0));
      hi = std::max(hi, std::min(changed_hi + 1, cw_ - 1));
    }
    float *costs = cost_.data() + row(y);
    const float *energy = energy_.data() + row(y);
    int now_lo = cw_;
    int now_hi = -1;
    auto keep = [&](int x, float v) {
      if (bits(v) != bits(costs[x])) {
        costs[x] = v;
        now_lo = std::min(now_lo, x);
        now_hi = x;
      }
    };
    if (y == 0) {
      for (int x = lo; x <= hi; ++x) {
        keep(x, energy[x]);
      }
    } else {
      const float *prev = cost_.data() + row(y - 1);
      const float *l = lum_.data() + row(y);
      const float *above = lum_.data() + row(y - 1);
      int pick = 0;
      int x = lo;
      if (x == 0) {
        keep(0, path_cost(prev, l, above, energy, 0, cw_, pick));
        ++x;
      }
      for (const int end = std::min(hi, cw_ - 2); x <= end; ++x) {
        keep(x, inner_cost(prev, l, above, energy, x));
      }
      for (; x <= hi; ++x) {
        keep(x, path_cost(prev, l, above, energy, x, cw_, pick));
      }
    }
    changed_lo = now_lo;
    changed_hi = now_hi;
  }
}

int SeamCarver::source(int x, int y) const { return idx_[row(y) + static_cast<std::size_t>(x)]; }

RgbaImage SeamCarver::gather(const RgbaImage &image) const {
  RgbaImage out;
  out.w = cw_;
  out.h = h_;
  out.px.resize(static_cast<std::size_t>(std::max(cw_, 0)) * static_cast<std::size_t>(std::max(h_, 0)) * 4);
  for (int y = 0; y < h_; ++y) {
    const std::uint8_t *src = image.px.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(image.w) * 4;
    std::uint8_t *dst = out.px.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(cw_) * 4;
    const int *idx = idx_.data() + row(y);
    for (int x = 0; x < cw_; ++x) {
      std::memcpy(dst + static_cast<std::size_t>(x) * 4, src + static_cast<std::size_t>(idx[x]) * 4, 4);
    }
  }
  return out;
}

std::vector<float> SeamCarver::costs() const {
  std::vector<float> out(static_cast<std::size_t>(std::max(cw_, 0)) * static_cast<std::size_t>(std::max(h_, 0)));
  for (int y = 0; y < h_; ++y) {
    std::copy(cost_.data() + row(y), cost_.data() + row(y) + cw_,
              out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(cw_));
  }
  return out;
}

namespace {

using Keep = std::vector<std::uint8_t>;

Keep transpose_keep(const Keep &k, int w, int h) {
  Keep t(k.size());
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      t[static_cast<std::size_t>(x) * h + y] = k[static_cast<std::size_t>(y) * w + x];
    }
  }
  return t;
}

std::vector<float> keep_bias(const Keep &keep, int h) {
  std::vector<float> bias(keep.size());
  const float scale = 2048.0f * static_cast<float>(std::max(h, 1)) / 255.0f;
  for (std::size_t i = 0; i < keep.size(); ++i) {
    bias[i] = static_cast<float>(keep[i]) * scale;
  }
  return bias;
}

RgbaImage widen(const RgbaImage &a, int extra, ThreadPool *pool, Keep *keep) {
  std::vector<float> bias;
  if (keep) {
    bias = keep_bias(*keep, a.h);
  }
  SeamCarver carver(a, pool, keep ? &bias : nullptr);
  std::vector<std::vector<int>> picked(static_cast<std::size_t>(a.h));
  for (int k = 0; k < extra; ++k) {
    const std::vector<int> seam = carver.seam();
    for (int y = 0; y < a.h; ++y) {
      picked[static_cast<std::size_t>(y)].push_back(carver.source(seam[static_cast<std::size_t>(y)], y));
    }
    carver.remove(seam);
  }
  RgbaImage out;
  out.w = a.w + extra;
  out.h = a.h;
  out.px.resize(static_cast<std::size_t>(out.w) * out.h * 4);
  Keep grown;
  if (keep) {
    grown.resize(static_cast<std::size_t>(out.w) * out.h);
  }
  for (int y = 0; y < a.h; ++y) {
    std::vector<int> dup(static_cast<std::size_t>(a.w), 0);
    for (int x : picked[static_cast<std::size_t>(y)]) {
      ++dup[static_cast<std::size_t>(x)];
    }
    const std::uint8_t *src = a.px.data() + static_cast<std::size_t>(y) * a.w * 4;
    std::uint8_t *dst = out.px.data() + static_cast<std::size_t>(y) * out.w * 4;
    int o = 0;
    for (int x = 0; x < a.w; ++x) {
      const std::uint8_t *p = src + x * 4;
      const std::uint8_t *q = src + std::min(x + 1, a.w - 1) * 4;
      const std::uint8_t kept = keep ? (*keep)[static_cast<std::size_t>(y) * a.w + x] : 0;
      for (int n = 0; n < dup[static_cast<std::size_t>(x)]; ++n) {
        for (int c = 0; c < 4; ++c) {
          dst[o * 4 + c] = static_cast<std::uint8_t>((p[c] + q[c] + 1) / 2);
        }
        if (keep) {
          grown[static_cast<std::size_t>(y) * out.w + o] = kept;
        }
        ++o;
      }
      std::copy(p, p + 4, dst + o * 4);
      if (keep) {
        grown[static_cast<std::size_t>(y) * out.w + o] = kept;
      }
      ++o;
    }
  }
  if (keep) {
    *keep = std::move(grown);
  }
  return out;
}

RgbaImage carve_width(RgbaImage a, int width, ThreadPool *pool, Keep *keep) {
  if (a.w > width) {
    std::vector<float> bias;
    if (keep) {
      bias = keep_bias(*keep, a.h);
    }
    SeamCarver carver(a, pool, keep ? &bias : nullptr);
    while (carver.width() > std::max(width, 0)) {
      carver.remove(carver.seam());
    }
    if (keep) {
      Keep kept(static_cast<std::size_t>(carver.width()) * a.h);
      for (int y = 0; y < a.h; ++y) {
        for (int x = 0; x < carver.width(); ++x) {
          kept[static_cast<std::size_t>(y) * carver.width() + x] =
              (*keep)[static_cast<std::size_t>(y) * a.w + carver.source(x, y)];
        }
      }
      *keep = std::move(kept);
    }
    a = carver.gather(a);
  }
  while (a.w < width) {
    a = widen(a, std::min(width - a.w, std::max(1, a.w / 2)), pool, keep);
  }
  return a;
}

RgbaImage carve(const RgbaImage &src, int width, int height, ThreadPool *pool, Keep *keep) {
  if (src.w <= 0 || src.h <= 0) {
    return src;
  }
  RgbaImage out = carve_width(src, width, pool, keep);
  if (height != out.h) {
    if (keep) {
      Keep turned = transpose_keep(*keep, out.w, out.h);
      const RgbaImage tall = carve_width(transpose(out), height, pool, &turned);
      *keep = transpose_keep(turned, tall.w, tall.h);
      out = transpose(tall);
    } else {
      out = transpose(carve_width(transpose(out), height, pool, nullptr));
    }
  }
  return out;
}

RgbaImage plain_resize(const RgbaImage &src, int width, int height, ThreadPool &pool) {
  Raster raster(src.w, src.h);
  write_pixels(raster, 0, 0, src.px.data(), src.w, src.h, static_cast<std::size_t>(src.w) * 4, pool);
  const std::vector<Raster> scaled = resample_layers({&raster}, width, height, Resample::Bicubic, pool);
  RgbaImage out;
  out.w = width;
  out.h = height;
  out.px.resize(static_cast<std::size_t>(width) * height * 4);
  read_pixels(scaled[0], {0, 0, width, height}, out.px.data(), static_cast<std::size_t>(width) * 4, pool);
  return out;
}

}

RgbaImage seam_carve(const RgbaImage &src, int width, int height, ThreadPool *pool) {
  return carve(src, width, height, pool, nullptr);
}

RgbaImage seam_carve_protected(const RgbaImage &src, int width, int height, const std::vector<std::uint8_t> &keep,
                               ThreadPool *pool) {
  Keep carried = keep;
  carried.resize(static_cast<std::size_t>(std::max(src.w, 0)) * static_cast<std::size_t>(std::max(src.h, 0)), 0);
  return carve(src, width, height, pool, &carried);
}

std::vector<std::uint8_t> skin_tones(const RgbaImage &image) {
  std::vector<std::uint8_t> out(static_cast<std::size_t>(std::max(image.w, 0)) *
                                static_cast<std::size_t>(std::max(image.h, 0)));
  for (std::size_t i = 0; i < out.size(); ++i) {
    const std::uint8_t *p = image.px.data() + i * 4;
    if (p[3] < 128) {
      continue;
    }
    const double r = p[0];
    const double g = p[1];
    const double b = p[2];
    const double cb = 128.0 - 0.168736 * r - 0.331264 * g + 0.5 * b;
    const double cr = 128.0 + 0.5 * r - 0.418688 * g - 0.081312 * b;
    out[i] = cb >= 77.0 && cb <= 127.0 && cr >= 133.0 && cr <= 173.0 ? 255 : 0;
  }
  return out;
}

RgbaImage content_aware_scale(const RgbaImage &src, int width, int height, const CarveOptions &options,
                              ThreadPool &pool) {
  const double amount = std::clamp(options.amount, 0.0, 1.0);
  if (amount >= 1.0 && options.protect.empty() && !options.skin) {
    return seam_carve(src, width, height, &pool);
  }
  const int iw = std::max(1, static_cast<int>(std::lround(src.w + amount * (width - src.w))));
  const int ih = std::max(1, static_cast<int>(std::lround(src.h + amount * (height - src.h))));
  RgbaImage carved = src;
  if (iw != src.w || ih != src.h) {
    Keep keep = options.protect;
    keep.resize(static_cast<std::size_t>(src.w) * static_cast<std::size_t>(src.h), 0);
    if (options.skin) {
      const Keep skin = skin_tones(src);
      for (std::size_t i = 0; i < keep.size(); ++i) {
        keep[i] = std::max(keep[i], skin[i]);
      }
    }
    carved = carve(src, iw, ih, &pool, &keep);
  }
  if (carved.w == width && carved.h == height) {
    return carved;
  }
  return plain_resize(carved, width, height, pool);
}

}
