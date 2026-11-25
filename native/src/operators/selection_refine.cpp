#include "editor/operators/selection_refine.hpp"

#include "editor/operators/layer_mask.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace editor {

namespace {

constexpr int kBlock = 256;

std::vector<float> box_mean(const std::vector<float> &src, int w, int h, int r) {
  std::vector<float> tmp(src.size());
  std::vector<float> out(src.size());
  for (int y = 0; y < h; ++y) {
    const float *row = src.data() + static_cast<std::size_t>(y) * w;
    float *dst = tmp.data() + static_cast<std::size_t>(y) * w;
    double sum = 0;
    int lo = 0;
    int hi = -1;
    for (int x = 0; x < w; ++x) {
      const int want_hi = std::min(w - 1, x + r);
      const int want_lo = std::max(0, x - r);
      while (hi < want_hi) {
        sum += row[++hi];
      }
      while (lo < want_lo) {
        sum -= row[lo++];
      }
      dst[x] = static_cast<float>(sum / (hi - lo + 1));
    }
  }
  for (int x = 0; x < w; ++x) {
    double sum = 0;
    int lo = 0;
    int hi = -1;
    for (int y = 0; y < h; ++y) {
      const int want_hi = std::min(h - 1, y + r);
      const int want_lo = std::max(0, y - r);
      while (hi < want_hi) {
        sum += tmp[static_cast<std::size_t>(++hi) * w + x];
      }
      while (lo < want_lo) {
        sum -= tmp[static_cast<std::size_t>(lo++) * w + x];
      }
      out[static_cast<std::size_t>(y) * w + x] = static_cast<float>(sum / (hi - lo + 1));
    }
  }
  return out;
}

void gaussian(std::vector<float> &a, int w, int h, double sigma) {
  if (sigma <= 0.05) {
    return;
  }
  const int r = std::max(1, static_cast<int>(std::lround(std::sqrt(4.0 * sigma * sigma + 1.0) / 2.0)));
  for (int pass = 0; pass < 3; ++pass) {
    a = box_mean(a, w, h, r);
  }
}

}

int refine_margin(const RefineParams &params) {
  return params.radius + static_cast<int>(std::ceil(3.0 * params.feather)) +
         static_cast<int>(std::ceil(params.smooth / 100.0 * 12.0)) + 2;
}

std::vector<float> guided_filter(const std::vector<float> &guide_rgb, const std::vector<float> &input, int w, int h,
                                 int radius, float eps) {
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::array<std::vector<float>, 3> ch;
  for (int c = 0; c < 3; ++c) {
    ch[static_cast<std::size_t>(c)].resize(n);
    for (std::size_t i = 0; i < n; ++i) {
      ch[static_cast<std::size_t>(c)][i] = guide_rgb[i * 3 + c];
    }
  }
  auto product = [&](const std::vector<float> &a, const std::vector<float> &b) {
    std::vector<float> out(n);
    for (std::size_t i = 0; i < n; ++i) {
      out[i] = a[i] * b[i];
    }
    return out;
  };
  const auto mr = box_mean(ch[0], w, h, radius);
  const auto mg = box_mean(ch[1], w, h, radius);
  const auto mb = box_mean(ch[2], w, h, radius);
  const auto mp = box_mean(input, w, h, radius);
  const auto rr = box_mean(product(ch[0], ch[0]), w, h, radius);
  const auto rg = box_mean(product(ch[0], ch[1]), w, h, radius);
  const auto rb = box_mean(product(ch[0], ch[2]), w, h, radius);
  const auto gg = box_mean(product(ch[1], ch[1]), w, h, radius);
  const auto gb = box_mean(product(ch[1], ch[2]), w, h, radius);
  const auto bb = box_mean(product(ch[2], ch[2]), w, h, radius);
  const auto rp = box_mean(product(ch[0], input), w, h, radius);
  const auto gp = box_mean(product(ch[1], input), w, h, radius);
  const auto bp = box_mean(product(ch[2], input), w, h, radius);
  std::vector<float> a0(n), a1(n), a2(n), b(n);
  for (std::size_t i = 0; i < n; ++i) {
    const double s00 = rr[i] - mr[i] * mr[i] + eps;
    const double s01 = rg[i] - mr[i] * mg[i];
    const double s02 = rb[i] - mr[i] * mb[i];
    const double s11 = gg[i] - mg[i] * mg[i] + eps;
    const double s12 = gb[i] - mg[i] * mb[i];
    const double s22 = bb[i] - mb[i] * mb[i] + eps;
    const double c0 = rp[i] - mr[i] * mp[i];
    const double c1 = gp[i] - mg[i] * mp[i];
    const double c2 = bp[i] - mb[i] * mp[i];
    const double i00 = s11 * s22 - s12 * s12;
    const double i01 = s02 * s12 - s01 * s22;
    const double i02 = s01 * s12 - s02 * s11;
    const double i11 = s00 * s22 - s02 * s02;
    const double i12 = s01 * s02 - s00 * s12;
    const double i22 = s00 * s11 - s01 * s01;
    const double det = s00 * i00 + s01 * i01 + s02 * i02;
    const double k = std::fabs(det) > 1e-18 ? 1.0 / det : 0.0;
    const double x0 = (i00 * c0 + i01 * c1 + i02 * c2) * k;
    const double x1 = (i01 * c0 + i11 * c1 + i12 * c2) * k;
    const double x2 = (i02 * c0 + i12 * c1 + i22 * c2) * k;
    a0[i] = static_cast<float>(x0);
    a1[i] = static_cast<float>(x1);
    a2[i] = static_cast<float>(x2);
    b[i] = static_cast<float>(mp[i] - x0 * mr[i] - x1 * mg[i] - x2 * mb[i]);
  }
  const auto ma0 = box_mean(a0, w, h, radius);
  const auto ma1 = box_mean(a1, w, h, radius);
  const auto ma2 = box_mean(a2, w, h, radius);
  const auto mbb = box_mean(b, w, h, radius);
  std::vector<float> q(n);
  for (std::size_t i = 0; i < n; ++i) {
    q[i] = ma0[i] * ch[0][i] + ma1[i] * ch[1][i] + ma2[i] * ch[2][i] + mbb[i];
  }
  return q;
}

MaskPtr refine_selection(const Mask &selection, const RefineParams &params, const GuideReader &guide, int width,
                         int height, ThreadPool &pool) {
  const IRect canvas{0, 0, width, height};
  const IRect sb = selection.bounds();
  const int margin = refine_margin(params);
  const IRect r = intersect(IRect{sb.x - margin, sb.y - margin, sb.w + 2 * margin, sb.h + 2 * margin}, canvas);
  if (r.empty()) {
    return std::make_shared<Mask>(selection);
  }
  const int w = r.w;
  const int h = r.h;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::vector<std::uint8_t> m(n, 0);
  read_selection(selection, r, m.data(), static_cast<std::size_t>(w), pool);
  std::vector<float> a(n);
  for (std::size_t i = 0; i < n; ++i) {
    a[i] = m[i] / 255.0f;
  }
  if (params.radius > 0) {
    std::vector<std::uint8_t> rgba(n * 4);
    guide(r, rgba.data(), static_cast<std::size_t>(w) * 4);
    std::vector<float> inside(n);
    for (std::size_t i = 0; i < n; ++i) {
      inside[i] = m[i] >= 128 ? 1.0f : 0.0f;
    }
    const int rad = params.radius;
    const int wide = 2 * rad;
    const int bx = (w + kBlock - 1) / kBlock;
    const int by = (h + kBlock - 1) / kBlock;
    std::vector<float> refined = a;
    pool.parallel_for(static_cast<std::size_t>(bx) * by, [&](std::size_t k) {
      const int x0 = static_cast<int>(k % bx) * kBlock;
      const int y0 = static_cast<int>(k / bx) * kBlock;
      const int x1 = std::min(w, x0 + kBlock);
      const int y1 = std::min(h, y0 + kBlock);
      const int ex0 = std::max(0, x0 - wide);
      const int ey0 = std::max(0, y0 - wide);
      const int ex1 = std::min(w, x1 + wide);
      const int ey1 = std::min(h, y1 + wide);
      const int bw = ex1 - ex0;
      const int bh = ey1 - ey0;
      const std::size_t bn = static_cast<std::size_t>(bw) * bh;
      std::vector<float> in(bn);
      for (int y = 0; y < bh; ++y) {
        for (int x = 0; x < bw; ++x) {
          in[static_cast<std::size_t>(y) * bw + x] = inside[static_cast<std::size_t>(ey0 + y) * w + ex0 + x];
        }
      }
      const std::vector<float> near = box_mean(in, bw, bh, rad);
      bool unknown = false;
      for (float v : near) {
        if (v > 0.0f && v < 1.0f) {
          unknown = true;
          break;
        }
      }
      if (!unknown) {
        return;
      }
      std::vector<float> fg(bn), bg(bn);
      std::array<std::vector<float>, 3> fgc, bgc;
      for (int c = 0; c < 3; ++c) {
        fgc[static_cast<std::size_t>(c)].resize(bn);
        bgc[static_cast<std::size_t>(c)].resize(bn);
      }
      for (std::size_t i = 0; i < bn; ++i) {
        const bool f = near[i] >= 1.0f;
        const bool g = near[i] <= 0.0f;
        fg[i] = f ? 1.0f : 0.0f;
        bg[i] = g ? 1.0f : 0.0f;
        const int y = static_cast<int>(i / bw);
        const int x = static_cast<int>(i % bw);
        const std::uint8_t *px = rgba.data() + (static_cast<std::size_t>(ey0 + y) * w + ex0 + x) * 4;
        for (int c = 0; c < 3; ++c) {
          fgc[static_cast<std::size_t>(c)][i] = f ? px[c] / 255.0f : 0.0f;
          bgc[static_cast<std::size_t>(c)][i] = g ? px[c] / 255.0f : 0.0f;
        }
      }
      const std::vector<float> fw = box_mean(fg, bw, bh, wide);
      const std::vector<float> gw = box_mean(bg, bw, bh, wide);
      std::array<std::vector<float>, 3> fm, gm;
      for (int c = 0; c < 3; ++c) {
        fm[static_cast<std::size_t>(c)] = box_mean(fgc[static_cast<std::size_t>(c)], bw, bh, wide);
        gm[static_cast<std::size_t>(c)] = box_mean(bgc[static_cast<std::size_t>(c)], bw, bh, wide);
      }
      for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
          const std::size_t li = static_cast<std::size_t>(y - ey0) * bw + (x - ex0);
          if (near[li] <= 0.0f || near[li] >= 1.0f) {
            continue;
          }
          const std::size_t gi = static_cast<std::size_t>(y) * w + x;
          if (fw[li] <= 0.0f) {
            refined[gi] = 0.0f;
            continue;
          }
          if (gw[li] <= 0.0f) {
            refined[gi] = 1.0f;
            continue;
          }
          const std::uint8_t *px = rgba.data() + gi * 4;
          double num = 0.0;
          double den = 0.0;
          for (int c = 0; c < 3; ++c) {
            const double F = fm[static_cast<std::size_t>(c)][li] / fw[li];
            const double B = gm[static_cast<std::size_t>(c)][li] / gw[li];
            const double I = px[c] / 255.0;
            num += (I - B) * (F - B);
            den += (F - B) * (F - B);
          }
          refined[gi] = den > 1e-4 ? static_cast<float>(std::clamp(num / den, 0.0, 1.0)) : a[gi];
        }
      }
    });
    a.swap(refined);
  }
  if (params.smooth > 0.0) {
    const double s = params.smooth / 100.0;
    gaussian(a, w, h, s * 4.0);
    const float k = static_cast<float>(1.0 + 2.0 * s);
    for (float &v : a) {
      v = std::clamp((v - 0.5f) * k + 0.5f, 0.0f, 1.0f);
    }
  }
  if (params.feather > 0.0) {
    gaussian(a, w, h, params.feather);
  }
  if (params.contrast > 0.0) {
    const float k = static_cast<float>(1.0 / std::max(0.01, 1.0 - params.contrast / 100.0));
    for (float &v : a) {
      v = std::clamp((v - 0.5f) * k + 0.5f, 0.0f, 1.0f);
    }
  }
  if (params.shift != 0.0) {
    const double g = params.shift > 0.0 ? 1.0 / (1.0 + params.shift / 50.0) : 1.0 - params.shift / 50.0;
    for (float &v : a) {
      v = static_cast<float>(std::pow(std::clamp(v, 0.0f, 1.0f), g));
    }
  }
  for (std::size_t i = 0; i < n; ++i) {
    m[i] = static_cast<std::uint8_t>(std::lround(std::clamp(a[i], 0.0f, 1.0f) * 255.0f));
  }
  return mask_from_bytes(width, height, 0, r, m.data(), static_cast<std::size_t>(w), pool);
}

}
