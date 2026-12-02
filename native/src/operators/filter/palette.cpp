#include "editor/operators/filter/palette.hpp"

#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace editor {

namespace {

constexpr int kBits = 6;
constexpr int kSide = 1 << kBits;

struct Box {
  std::vector<PaletteColor> colors;
};

int widest(const std::vector<PaletteColor> &c, int &span) {
  int lo[3] = {255, 255, 255};
  int hi[3] = {0, 0, 0};
  for (const PaletteColor &p : c) {
    for (int k = 0; k < 3; ++k) {
      lo[k] = std::min<int>(lo[k], p[static_cast<std::size_t>(k)]);
      hi[k] = std::max<int>(hi[k], p[static_cast<std::size_t>(k)]);
    }
  }
  int axis = 0;
  span = -1;
  for (int k = 0; k < 3; ++k) {
    if (hi[k] - lo[k] > span) {
      span = hi[k] - lo[k];
      axis = k;
    }
  }
  return axis;
}

std::vector<PaletteColor> median_cut(std::vector<PaletteColor> samples, int colors) {
  std::vector<Box> boxes(1);
  boxes[0].colors = std::move(samples);
  while (static_cast<int>(boxes.size()) < colors) {
    int pick = -1;
    int best = 0;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
      if (boxes[i].colors.size() < 2) {
        continue;
      }
      int span = 0;
      widest(boxes[i].colors, span);
      const long score = static_cast<long>(span) * static_cast<long>(std::sqrt(static_cast<double>(boxes[i].colors.size())));
      if (span > 0 && score > best) {
        best = static_cast<int>(std::min<long>(score, 1L << 30));
        pick = static_cast<int>(i);
      }
    }
    if (pick < 0) {
      break;
    }
    Box &b = boxes[static_cast<std::size_t>(pick)];
    int span = 0;
    const int axis = widest(b.colors, span);
    const std::size_t mid = b.colors.size() / 2;
    std::nth_element(b.colors.begin(), b.colors.begin() + static_cast<std::ptrdiff_t>(mid), b.colors.end(),
                     [axis](const PaletteColor &x, const PaletteColor &y) { return x[static_cast<std::size_t>(axis)] < y[static_cast<std::size_t>(axis)]; });
    Box other;
    other.colors.assign(b.colors.begin() + static_cast<std::ptrdiff_t>(mid), b.colors.end());
    b.colors.resize(mid);
    boxes.push_back(std::move(other));
  }
  std::vector<PaletteColor> out;
  for (const Box &b : boxes) {
    if (b.colors.empty()) {
      continue;
    }
    long sum[3] = {0, 0, 0};
    for (const PaletteColor &p : b.colors) {
      for (int k = 0; k < 3; ++k) {
        sum[k] += p[static_cast<std::size_t>(k)];
      }
    }
    const long n = static_cast<long>(b.colors.size());
    out.push_back({static_cast<std::uint8_t>((sum[0] + n / 2) / n), static_cast<std::uint8_t>((sum[1] + n / 2) / n),
                   static_cast<std::uint8_t>((sum[2] + n / 2) / n)});
  }
  return out;
}

}

bool build_palette(const std::uint8_t *rgba, std::size_t pixels, const std::string &kind, int colors,
                   std::vector<PaletteColor> &out, std::string &error) {
  out.clear();
  if (kind == "web") {
    for (int r = 0; r < 6; ++r) {
      for (int g = 0; g < 6; ++g) {
        for (int b = 0; b < 6; ++b) {
          out.push_back({static_cast<std::uint8_t>(r * 51), static_cast<std::uint8_t>(g * 51), static_cast<std::uint8_t>(b * 51)});
        }
      }
    }
    return true;
  }
  if (kind == "uniform") {
    int n = 2;
    while ((n + 1) * (n + 1) * (n + 1) <= colors) {
      ++n;
    }
    for (int r = 0; r < n; ++r) {
      for (int g = 0; g < n; ++g) {
        for (int b = 0; b < n; ++b) {
          out.push_back({static_cast<std::uint8_t>(r * 255 / (n - 1)), static_cast<std::uint8_t>(g * 255 / (n - 1)),
                         static_cast<std::uint8_t>(b * 255 / (n - 1))});
        }
      }
    }
    return true;
  }
  std::set<std::uint32_t> unique;
  const std::size_t step = std::max<std::size_t>(1, pixels / 1000000);
  std::vector<PaletteColor> samples;
  samples.reserve(pixels / step + 1);
  for (std::size_t i = 0; i < pixels; i += step) {
    const std::uint8_t *p = rgba + i * 4;
    samples.push_back({p[0], p[1], p[2]});
    if (unique.size() <= static_cast<std::size_t>(colors)) {
      unique.insert(static_cast<std::uint32_t>(p[0]) << 16 | static_cast<std::uint32_t>(p[1]) << 8 | p[2]);
    }
  }
  if (kind == "exact") {
    if (unique.size() > static_cast<std::size_t>(colors)) {
      error = "the image has more than " + std::to_string(colors) + " colors; choose another palette";
      return false;
    }
    for (std::uint32_t v : unique) {
      out.push_back({static_cast<std::uint8_t>(v >> 16), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)});
    }
    return true;
  }
  if (kind != "adaptive" && kind != "perceptual" && kind != "selective") {
    error = "palette must be exact, uniform, web, adaptive, perceptual or selective";
    return false;
  }
  if (unique.size() <= static_cast<std::size_t>(colors)) {
    for (std::uint32_t v : unique) {
      out.push_back({static_cast<std::uint8_t>(v >> 16), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)});
    }
    return true;
  }
  out = median_cut(std::move(samples), colors);
  std::sort(out.begin(), out.end(), [](const PaletteColor &a, const PaletteColor &b) {
    return 30 * a[0] + 59 * a[1] + 11 * a[2] < 30 * b[0] + 59 * b[1] + 11 * b[2];
  });
  return true;
}

PaletteLut palette_lut(const std::vector<PaletteColor> &palette, ThreadPool &pool) {
  auto lut = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(kSide) * kSide * kSide);
  pool.parallel_for(static_cast<std::size_t>(kSide), [&](std::size_t r) {
    for (int g = 0; g < kSide; ++g) {
      for (int b = 0; b < kSide; ++b) {
        const int cr = static_cast<int>(r) * 255 / (kSide - 1);
        const int cg = g * 255 / (kSide - 1);
        const int cb = b * 255 / (kSide - 1);
        int best = 0;
        int dist = 1 << 30;
        for (std::size_t i = 0; i < palette.size(); ++i) {
          const int dr = cr - palette[i][0];
          const int dg = cg - palette[i][1];
          const int db = cb - palette[i][2];
          const int d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
          if (d < dist) {
            dist = d;
            best = static_cast<int>(i);
          }
        }
        (*lut)[(r * kSide + static_cast<std::size_t>(g)) * kSide + static_cast<std::size_t>(b)] = static_cast<std::uint8_t>(best);
      }
    }
  });
  return lut;
}

IRect quantize_raster(Raster &raster, const IRect &rect, const std::vector<PaletteColor> &palette, const PaletteLut &lut,
                      bool dither, ThreadPool &pool) {
  const IRect area = intersect(rect, raster.canvas());
  if (area.empty() || palette.empty()) {
    return {};
  }
  const std::size_t stride = static_cast<std::size_t>(area.w) * 4;
  std::vector<std::uint8_t> px(stride * static_cast<std::size_t>(area.h));
  read_pixels(raster, area, px.data(), stride, pool);
  const std::vector<std::uint8_t> &table = *lut;
  auto index = [&](int r, int g, int b) {
    const int q = 8 - kBits;
    const int ri = std::clamp((r + (1 << (q - 1))) >> q, 0, kSide - 1);
    const int gi = std::clamp((g + (1 << (q - 1))) >> q, 0, kSide - 1);
    const int bi = std::clamp((b + (1 << (q - 1))) >> q, 0, kSide - 1);
    return table[(static_cast<std::size_t>(ri) * kSide + static_cast<std::size_t>(gi)) * kSide + static_cast<std::size_t>(bi)];
  };
  if (!dither) {
    pool.parallel_for(static_cast<std::size_t>(area.h), [&](std::size_t y) {
      std::uint8_t *row = px.data() + y * stride;
      for (int x = 0; x < area.w; ++x) {
        std::uint8_t *p = row + static_cast<std::size_t>(x) * 4;
        if (p[3] == 0) {
          continue;
        }
        const PaletteColor &c = palette[index(p[0], p[1], p[2])];
        p[0] = c[0];
        p[1] = c[1];
        p[2] = c[2];
      }
    });
  } else {
    std::vector<float> err_cur(static_cast<std::size_t>(area.w + 2) * 3, 0.0f);
    std::vector<float> err_next(err_cur.size(), 0.0f);
    for (int y = 0; y < area.h; ++y) {
      std::fill(err_next.begin(), err_next.end(), 0.0f);
      std::uint8_t *row = px.data() + static_cast<std::size_t>(y) * stride;
      for (int x = 0; x < area.w; ++x) {
        std::uint8_t *p = row + static_cast<std::size_t>(x) * 4;
        if (p[3] == 0) {
          continue;
        }
        float v[3];
        for (int k = 0; k < 3; ++k) {
          v[k] = std::clamp(p[k] + err_cur[static_cast<std::size_t>(x + 1) * 3 + static_cast<std::size_t>(k)], 0.0f, 255.0f);
        }
        const PaletteColor &c = palette[index(static_cast<int>(std::lround(v[0])), static_cast<int>(std::lround(v[1])), static_cast<int>(std::lround(v[2])))];
        for (int k = 0; k < 3; ++k) {
          const float e = v[k] - c[static_cast<std::size_t>(k)];
          p[k] = c[static_cast<std::size_t>(k)];
          err_cur[static_cast<std::size_t>(x + 2) * 3 + static_cast<std::size_t>(k)] += e * 7.0f / 16.0f;
          err_next[static_cast<std::size_t>(x) * 3 + static_cast<std::size_t>(k)] += e * 3.0f / 16.0f;
          err_next[static_cast<std::size_t>(x + 1) * 3 + static_cast<std::size_t>(k)] += e * 5.0f / 16.0f;
          err_next[static_cast<std::size_t>(x + 2) * 3 + static_cast<std::size_t>(k)] += e * 1.0f / 16.0f;
        }
      }
      std::swap(err_cur, err_next);
    }
  }
  write_pixels(raster, area.x, area.y, px.data(), area.w, area.h, stride, pool);
  return area;
}


std::vector<std::uint8_t> index_pixels(const std::uint8_t *rgba, int width, int height, const std::vector<PaletteColor> &palette,
                                       const PaletteLut &lut, bool dither, int transparent) {
  const std::vector<std::uint8_t> &table = *lut;
  auto index = [&](int r, int g, int b) {
    const int q = 8 - kBits;
    const int ri = std::clamp((r + (1 << (q - 1))) >> q, 0, kSide - 1);
    const int gi = std::clamp((g + (1 << (q - 1))) >> q, 0, kSide - 1);
    const int bi = std::clamp((b + (1 << (q - 1))) >> q, 0, kSide - 1);
    return table[(static_cast<std::size_t>(ri) * kSide + static_cast<std::size_t>(gi)) * kSide + static_cast<std::size_t>(bi)];
  };
  std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  std::vector<float> cur(static_cast<std::size_t>(width + 2) * 3, 0.0f);
  std::vector<float> next(cur.size(), 0.0f);
  for (int y = 0; y < height; ++y) {
    std::fill(next.begin(), next.end(), 0.0f);
    for (int x = 0; x < width; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
      const std::uint8_t *p = rgba + i * 4;
      if (transparent >= 0 && p[3] < 128) {
        out[i] = static_cast<std::uint8_t>(transparent);
        continue;
      }
      if (!dither) {
        out[i] = index(p[0], p[1], p[2]);
        continue;
      }
      float v[3];
      for (int k = 0; k < 3; ++k) {
        v[k] = std::clamp(p[k] + cur[static_cast<std::size_t>(x + 1) * 3 + static_cast<std::size_t>(k)], 0.0f, 255.0f);
      }
      const std::uint8_t idx =
          index(static_cast<int>(std::lround(v[0])), static_cast<int>(std::lround(v[1])), static_cast<int>(std::lround(v[2])));
      out[i] = idx;
      const PaletteColor &c = palette[idx];
      for (int k = 0; k < 3; ++k) {
        const float e = v[k] - c[static_cast<std::size_t>(k)];
        cur[static_cast<std::size_t>(x + 2) * 3 + static_cast<std::size_t>(k)] += e * 7.0f / 16.0f;
        next[static_cast<std::size_t>(x) * 3 + static_cast<std::size_t>(k)] += e * 3.0f / 16.0f;
        next[static_cast<std::size_t>(x + 1) * 3 + static_cast<std::size_t>(k)] += e * 5.0f / 16.0f;
        next[static_cast<std::size_t>(x + 2) * 3 + static_cast<std::size_t>(k)] += e * 1.0f / 16.0f;
      }
    }
    std::swap(cur, next);
  }
  return out;
}

}
