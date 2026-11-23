#include "editor/adjust.hpp"

#include "editor/blend.hpp"
#include "editor/raster_ops.hpp"
#include "editor/selection.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <vector>

#if defined(__clang__)
#define EDITOR_VECTORIZE_LOOP _Pragma("clang loop vectorize(enable) interleave(enable)")
#else
#define EDITOR_VECTORIZE_LOOP
#endif

namespace editor {

namespace {

// The values below / above which `clip` of the count lies (Photoshop's 0.1 % default).
std::pair<int, int> clip_points(const std::array<std::uint64_t, 256> &h, double clip) {
  std::uint64_t total = 0;
  for (std::uint64_t v : h) {
    total += v;
  }
  if (total == 0) {
    return {0, 255};
  }
  const double cut = static_cast<double>(total) * clip;
  int lo = 0;
  double acc = 0.0;
  for (; lo < 255; ++lo) {
    acc += static_cast<double>(h[static_cast<std::size_t>(lo)]);
    if (acc > cut) {
      break;
    }
  }
  int hi = 255;
  acc = 0.0;
  for (; hi > 0; --hi) {
    acc += static_cast<double>(h[static_cast<std::size_t>(hi)]);
    if (acc > cut) {
      break;
    }
  }
  return {lo, std::max(hi, lo)};
}

std::array<std::uint8_t, 256> stretch(int lo, int hi, double gamma = 1.0) {
  std::array<std::uint8_t, 256> t{};
  for (int v = 0; v < 256; ++v) {
    double x = hi > lo ? std::clamp((v - lo) / static_cast<double>(hi - lo), 0.0, 1.0) : (v >= hi ? 1.0 : 0.0);
    if (gamma != 1.0) {
      x = std::pow(x, gamma);
    }
    t[static_cast<std::size_t>(v)] = static_cast<std::uint8_t>(std::lround(x * 255.0));
  }
  return t;
}

}

bool parse_auto_mode(const std::string &name, AutoMode &mode) {
  static const std::pair<const char *, AutoMode> kModes[] = {{"tone", AutoMode::Tone},
                                                             {"contrast", AutoMode::Contrast},
                                                             {"color", AutoMode::Color},
                                                             {"equalize", AutoMode::Equalize}};
  for (const auto &[n, m] : kModes) {
    if (name == n) {
      mode = m;
      return true;
    }
  }
  return false;
}

std::array<std::array<std::uint8_t, 256>, 3> auto_tables(AutoMode mode,
                                                         const std::array<std::array<std::uint64_t, 256>, 3> &hist) {
  constexpr double kClip = 0.001;
  std::array<std::array<std::uint8_t, 256>, 3> out{};
  std::array<std::uint64_t, 256> all{};
  for (int v = 0; v < 256; ++v) {
    for (int c = 0; c < 3; ++c) {
      all[static_cast<std::size_t>(v)] += hist[static_cast<std::size_t>(c)][static_cast<std::size_t>(v)];
    }
  }
  if (mode == AutoMode::Contrast) {
    // One black and white point for all channels (keeps the colours' balance).
    const auto [lo, hi] = clip_points(all, kClip);
    out[0] = out[1] = out[2] = stretch(lo, hi);
    return out;
  }
  if (mode == AutoMode::Equalize) {
    // Brightness spread evenly: the cumulative histogram of all channels as the table.
    std::uint64_t total = 0;
    std::uint64_t first = 0;
    for (std::uint64_t v : all) {
      if (first == 0) {
        first = v;
      }
      total += v;
    }
    std::uint64_t acc = 0;
    for (int v = 0; v < 256; ++v) {
      acc += all[static_cast<std::size_t>(v)];
      const double x = total > first ? static_cast<double>(acc - first) / static_cast<double>(total - first) : 0.0;
      out[0][static_cast<std::size_t>(v)] = static_cast<std::uint8_t>(std::lround(std::clamp(x, 0.0, 1.0) * 255.0));
    }
    out[1] = out[2] = out[0];
    return out;
  }
  // Auto Tone: each channel stretched on its own. Auto Color also neutralises the
  // midtones: a gamma per channel takes its stretched mean to the three channels'
  // average mean.
  double means[3] = {};
  for (int c = 0; c < 3; ++c) {
    const auto [lo, hi] = clip_points(hist[static_cast<std::size_t>(c)], kClip);
    out[static_cast<std::size_t>(c)] = stretch(lo, hi);
    double sum = 0.0;
    double n = 0.0;
    for (int v = 0; v < 256; ++v) {
      const double k = static_cast<double>(hist[static_cast<std::size_t>(c)][static_cast<std::size_t>(v)]);
      sum += k * out[static_cast<std::size_t>(c)][static_cast<std::size_t>(v)];
      n += k;
    }
    means[c] = n > 0.0 ? sum / n / 255.0 : 0.5;
  }
  if (mode == AutoMode::Color) {
    const double target = (means[0] + means[1] + means[2]) / 3.0;
    for (int c = 0; c < 3; ++c) {
      if (means[c] > 0.01 && means[c] < 0.99 && target > 0.01 && target < 0.99) {
        const double gamma = std::clamp(std::log(target) / std::log(means[c]), 0.25, 4.0);
        const auto [lo, hi] = clip_points(hist[static_cast<std::size_t>(c)], kClip);
        out[static_cast<std::size_t>(c)] = stretch(lo, hi, gamma);
      }
    }
  }
  return out;
}

IRect apply_auto(Raster &raster, AutoMode mode, ThreadPool &pool, const Mask *selection) {
  IRect region = raster.bounds();
  if (selection) {
    region = intersect(region, selection->bounds());
  }
  if (region.empty()) {
    return {};
  }
  constexpr int kBand = 256;
  const std::size_t stride = static_cast<std::size_t>(region.w) * 4;
  std::array<std::array<std::uint64_t, 256>, 3> hist{};
  std::vector<std::uint8_t> px;
  std::vector<std::uint8_t> sel;
  auto band = [&](int y0, int rows) {
    px.resize(stride * static_cast<std::size_t>(rows));
    read_pixels(raster, {region.x, y0, region.w, rows}, px.data(), stride, pool);
    if (selection) {
      sel.assign(static_cast<std::size_t>(region.w) * static_cast<std::size_t>(rows), 0);
      read_selection(*selection, {region.x, y0, region.w, rows}, sel.data(), static_cast<std::size_t>(region.w), pool);
    }
  };
  for (int y0 = region.y; y0 < region.bottom(); y0 += kBand) {
    const int rows = std::min(kBand, region.bottom() - y0);
    band(y0, rows);
    // One histogram per 16-row chunk, summed after.
    const std::size_t chunks = static_cast<std::size_t>((rows + 15) / 16);
    std::vector<std::array<std::array<std::uint32_t, 256>, 3>> part(chunks);
    pool.parallel_for(chunks, [&](std::size_t k) {
      auto &h = part[k];
      for (auto &ch : h) {
        ch.fill(0);
      }
      const std::size_t from = k * 16 * static_cast<std::size_t>(region.w);
      const std::size_t to =
          std::min(static_cast<std::size_t>(rows), (k + 1) * 16) * static_cast<std::size_t>(region.w);
      for (std::size_t i = from; i < to; ++i) {
        const std::uint8_t *p = px.data() + i * 4;
        if (p[3] == 0 || (selection && sel[i] == 0)) {
          continue;
        }
        ++h[0][p[0]];
        ++h[1][p[1]];
        ++h[2][p[2]];
      }
    });
    for (const auto &h : part) {
      for (std::size_t c = 0; c < 3; ++c) {
        for (std::size_t v = 0; v < 256; ++v) {
          hist[c][v] += h[c][v];
        }
      }
    }
  }
  const auto tables = auto_tables(mode, hist);
  for (int y0 = region.y; y0 < region.bottom(); y0 += kBand) {
    const int rows = std::min(kBand, region.bottom() - y0);
    band(y0, rows);
    pool.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      for (int x = 0; x < region.w; ++x) {
        const std::size_t i = r * static_cast<std::size_t>(region.w) + static_cast<std::size_t>(x);
        std::uint8_t *p = px.data() + i * 4;
        if (p[3] == 0) {
          continue;
        }
        const float k = selection ? unorm8(sel[i]) : 1.0f;
        for (int c = 0; c < 3; ++c) {
          const float t = tables[static_cast<std::size_t>(c)][p[c]];
          p[c] = static_cast<std::uint8_t>(std::lround(p[c] + (t - p[c]) * k));
        }
      }
    });
    write_pixels(raster, region.x, y0, px.data(), region.w, rows, stride, pool);
  }
  return region;
}

}
