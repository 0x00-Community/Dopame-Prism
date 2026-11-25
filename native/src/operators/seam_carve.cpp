#include "editor/operators/seam_carve.hpp"

#include "editor/base/color_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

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

std::vector<float> luminance(const RgbaImage &a) {
  std::vector<float> l(static_cast<std::size_t>(a.w) * a.h);
  for (std::size_t i = 0; i < l.size(); ++i) {
    const std::uint8_t *p = a.px.data() + i * 4;
    l[i] = (luma601(p[0], p[1], p[2])) * (p[3] / 255.0f) + p[3] * 0.25f;
  }
  return l;
}

std::vector<int> min_seam(const RgbaImage &a) {
  const int w = a.w;
  const int h = a.h;
  const std::vector<float> l = luminance(a);
  auto at = [&](int x, int y) {
    return l[static_cast<std::size_t>(std::clamp(y, 0, h - 1)) * w + std::clamp(x, 0, w - 1)];
  };
  std::vector<float> m(static_cast<std::size_t>(w) * h);
  std::vector<std::int8_t> from(static_cast<std::size_t>(w) * h, 0);
  auto energy = [&](int x, int y) {
    return std::fabs(at(x + 1, y) - at(x - 1, y)) + std::fabs(at(x, y + 1) - at(x, y - 1));
  };
  for (int x = 0; x < w; ++x) {
    m[static_cast<std::size_t>(x)] = energy(x, 0);
  }
  for (int y = 1; y < h; ++y) {
    const float *prev = m.data() + static_cast<std::size_t>(y - 1) * w;
    float *row = m.data() + static_cast<std::size_t>(y) * w;
    std::int8_t *choice = from.data() + static_cast<std::size_t>(y) * w;
    for (int x = 0; x < w; ++x) {
      const float up = std::fabs(at(x + 1, y) - at(x - 1, y));
      float best = prev[x] + up;
      std::int8_t pick = 0;
      if (x > 0) {
        const float left = prev[x - 1] + up + std::fabs(at(x, y - 1) - at(x - 1, y));
        if (left < best) {
          best = left;
          pick = -1;
        }
      }
      if (x + 1 < w) {
        const float right = prev[x + 1] + up + std::fabs(at(x, y - 1) - at(x + 1, y));
        if (right < best) {
          best = right;
          pick = 1;
        }
      }
      row[x] = best + energy(x, y);
      choice[x] = pick;
    }
  }
  std::vector<int> seam(static_cast<std::size_t>(h));
  const float *last = m.data() + static_cast<std::size_t>(h - 1) * w;
  seam[static_cast<std::size_t>(h - 1)] = static_cast<int>(std::min_element(last, last + w) - last);
  for (int y = h - 1; y > 0; --y) {
    const int x = seam[static_cast<std::size_t>(y)];
    seam[static_cast<std::size_t>(y - 1)] = x + from[static_cast<std::size_t>(y) * w + x];
  }
  return seam;
}

void remove_seam(RgbaImage &a, const std::vector<int> &seam, std::vector<int> *index) {
  const int w = a.w;
  for (int y = 0; y < a.h; ++y) {
    const int s = seam[static_cast<std::size_t>(y)];
    std::uint8_t *row = a.px.data() + static_cast<std::size_t>(y) * w * 4;
    std::copy(row + (s + 1) * 4, row + w * 4, row + s * 4);
    if (index) {
      int *irow = index->data() + static_cast<std::size_t>(y) * w;
      std::copy(irow + s + 1, irow + w, irow + s);
    }
  }
  RgbaImage out;
  out.w = w - 1;
  out.h = a.h;
  out.px.resize(static_cast<std::size_t>(out.w) * out.h * 4);
  std::vector<int> packed;
  if (index) {
    packed.resize(static_cast<std::size_t>(out.w) * out.h);
  }
  for (int y = 0; y < a.h; ++y) {
    std::copy(a.px.data() + static_cast<std::size_t>(y) * w * 4,
              a.px.data() + static_cast<std::size_t>(y) * w * 4 + static_cast<std::size_t>(out.w) * 4,
              out.px.data() + static_cast<std::size_t>(y) * out.w * 4);
    if (index) {
      std::copy(index->data() + static_cast<std::size_t>(y) * w,
                index->data() + static_cast<std::size_t>(y) * w + out.w,
                packed.data() + static_cast<std::size_t>(y) * out.w);
    }
  }
  a = std::move(out);
  if (index) {
    *index = std::move(packed);
  }
}

RgbaImage widen(const RgbaImage &a, int extra) {
  RgbaImage work = a;
  std::vector<int> index(static_cast<std::size_t>(a.w) * a.h);
  for (int y = 0; y < a.h; ++y) {
    for (int x = 0; x < a.w; ++x) {
      index[static_cast<std::size_t>(y) * a.w + x] = x;
    }
  }
  std::vector<std::vector<int>> picked(static_cast<std::size_t>(a.h));
  for (int k = 0; k < extra; ++k) {
    const std::vector<int> seam = min_seam(work);
    for (int y = 0; y < a.h; ++y) {
      picked[static_cast<std::size_t>(y)].push_back(
          index[static_cast<std::size_t>(y) * work.w + seam[static_cast<std::size_t>(y)]]);
    }
    remove_seam(work, seam, &index);
  }
  RgbaImage out;
  out.w = a.w + extra;
  out.h = a.h;
  out.px.resize(static_cast<std::size_t>(out.w) * out.h * 4);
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
      for (int n = 0; n < dup[static_cast<std::size_t>(x)]; ++n) {
        for (int c = 0; c < 4; ++c) {
          dst[o * 4 + c] = static_cast<std::uint8_t>((p[c] + q[c] + 1) / 2);
        }
        ++o;
      }
      std::copy(p, p + 4, dst + o * 4);
      ++o;
    }
  }
  return out;
}

RgbaImage carve_width(RgbaImage a, int width) {
  while (a.w > width) {
    remove_seam(a, min_seam(a), nullptr);
  }
  while (a.w < width) {
    a = widen(a, std::min(width - a.w, std::max(1, a.w / 2)));
  }
  return a;
}

}

RgbaImage seam_carve(const RgbaImage &src, int width, int height) {
  if (src.w <= 0 || src.h <= 0) {
    return src;
  }
  RgbaImage out = carve_width(src, width);
  if (height != out.h) {
    out = transpose(carve_width(transpose(out), height));
  }
  return out;
}

}
