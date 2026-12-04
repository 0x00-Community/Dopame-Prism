#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/base/memory.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/stitch/photomerge.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "panorama_scene.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace editor {

namespace {

namespace ps = panorama_scene;

constexpr double kPi = 3.141592653589793;

struct Options {
  std::string scene;
  int scene_width = 3072;
  int scene_height = 1536;
  int rows = 1;
  int cols = 3;
  int width = 4000;
  int height = 3000;
  double hfov = 60.0;
  double overlap = 0.3;
  PanoLayout layout = PanoLayout::Auto;
  bool blend = true;
  double vignette = 0.0;
  double k1 = 0.0;
  double grain = 10.0;
  double spread = 0.15;
  unsigned threads = 0;
  std::string dump;
  bool metrics = true;
  bool reference = false;
  int repeat = 1;
  int bands = 0;
};

bool parse_layout(const std::string &s, PanoLayout &out) {
  const PanoLayout all[] = {PanoLayout::Auto,      PanoLayout::Perspective, PanoLayout::Cylindrical,
                            PanoLayout::Spherical, PanoLayout::Collage,     PanoLayout::Reposition};
  for (PanoLayout l : all) {
    if (s == pano_layout_name(l)) {
      out = l;
      return true;
    }
  }
  return false;
}

double now_ms() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool load_scene(const std::string &path, ps::Image &out) {
  std::ifstream in(path, std::ios::binary);
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  int w = 0;
  int h = 0;
  if (bytes.empty() || !image_dimensions(bytes.data(), bytes.size(), w, h)) {
    return false;
  }
  out.width = w;
  out.height = h;
  out.rgba.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
  std::string error;
  return decode_image(
      bytes.data(), bytes.size(),
      [&](int row, int rows, const std::uint8_t *rgba, std::size_t stride) {
        for (int r = 0; r < rows; ++r) {
          std::memcpy(out.rgba.data() + static_cast<std::size_t>(row + r) * static_cast<std::size_t>(w) * 4,
                      rgba + static_cast<std::size_t>(r) * stride, static_cast<std::size_t>(w) * 4);
        }
      },
      error);
}

void write_png(const std::string &path, const std::uint8_t *rgba, int w, int h, ThreadPool &pool) {
  const ByteBuffer png = encode_png(rgba, w, h, static_cast<std::size_t>(w) * 4, &pool);
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
}

int label_at(const PhotomergeResult &r, int x, int y) {
  for (std::size_t k = 0; k < r.masks.size(); ++k) {
    if (r.masks[k] && r.masks[k]->at(x, y) == 255) {
      return static_cast<int>(k);
    }
  }
  return -1;
}

const std::uint8_t *visible_pixel(const PhotomergeResult &r, int x, int y) {
  const std::uint8_t *best = nullptr;
  for (std::size_t k = 0; k < r.layers.size(); ++k) {
    if (r.masks[k] && r.masks[k]->at(x, y) == 0) {
      continue;
    }
    const std::uint8_t *p = r.layers[k].pixel(x, y);
    if (p && p[3] > 0) {
      best = p;
    }
  }
  return best;
}

Raster render(const ps::Image &scene, double radius, const ps::View &view, int w, int h, const ps::Grain &grain,
              std::vector<std::uint8_t> &px, ThreadPool &pool) {
  Raster ras(w, h);
  px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
  const int band = 64;
  const int bands = (h + band - 1) / band;
  pool.parallel_for(static_cast<std::size_t>(bands), [&](std::size_t b) {
    const int y0 = static_cast<int>(b) * band;
    const int y1 = std::min(h, y0 + band);
    ps::render_rows(scene, radius, view, w, h, y0, y1, px.data() + static_cast<std::size_t>(y0) * static_cast<std::size_t>(w) * 4, grain);
  });
  write_plane(ras, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return ras;
}

double luma_of(const std::uint8_t *p) { return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]; }

}

int photomerge_bench(int argc, char **argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
    if (a == "--photomerge") {
      continue;
    } else if (a == "--scene") {
      o.scene = next();
    } else if (a == "--scene-size") {
      if (std::sscanf(next().c_str(), "%dx%d", &o.scene_width, &o.scene_height) != 2) {
        return 2;
      }
    } else if (a == "--grid") {
      if (std::sscanf(next().c_str(), "%dx%d", &o.rows, &o.cols) != 2) {
        return 2;
      }
    } else if (a == "--view-size") {
      if (std::sscanf(next().c_str(), "%dx%d", &o.width, &o.height) != 2) {
        return 2;
      }
    } else if (a == "--hfov") {
      o.hfov = std::atof(next().c_str());
    } else if (a == "--overlap") {
      o.overlap = std::atof(next().c_str());
    } else if (a == "--layout") {
      if (!parse_layout(next(), o.layout)) {
        return 2;
      }
    } else if (a == "--no-blend") {
      o.blend = false;
    } else if (a == "--vignette") {
      o.vignette = std::atof(next().c_str());
    } else if (a == "--distortion") {
      o.k1 = std::atof(next().c_str());
    } else if (a == "--grain") {
      o.grain = std::atof(next().c_str());
    } else if (a == "--exposure-spread") {
      o.spread = std::atof(next().c_str());
    } else if (a == "--threads") {
      o.threads = static_cast<unsigned>(std::atoi(next().c_str()));
    } else if (a == "--dump") {
      o.dump = next();
    } else if (a == "--bands") {
      o.bands = std::atoi(next().c_str());
    } else if (a == "--repeat") {
      o.repeat = std::max(1, std::atoi(next().c_str()));
    } else if (a == "--seam-reference") {
      o.reference = true;
    } else if (a == "--no-metrics") {
      o.metrics = false;
    } else {
      std::fprintf(stderr,
                   "usage: editor-bench --photomerge [--scene photo.png|jpg] [--scene-size WxH] [--grid RxC] [--view-size WxH] [--hfov deg] "
                   "[--overlap f] [--layout auto|perspective|cylindrical|spherical|collage|reposition] [--no-blend] "
                   "[--vignette v] [--distortion k1] [--grain amp] [--exposure-spread f] [--threads N] [--dump dir] "
                   "[--bands N] [--repeat N] [--seam-reference] [--no-metrics]\n");
      return 2;
    }
  }
  ThreadPool pool(o.threads);
  ps::Image scene;
  if (!o.scene.empty()) {
    if (!load_scene(o.scene, scene)) {
      std::fprintf(stderr, "cannot read %s\n", o.scene.c_str());
      return 1;
    }
  } else {
    scene = ps::make_scene(o.scene_width, o.scene_height, 21);
  }
  const double radius = scene.width / (2.0 * kPi);
  const double focal = 0.5 * o.width / std::tan(0.5 * o.hfov * kPi / 180.0);
  const double vfov = 2.0 * std::atan(0.5 * o.height / focal) * 180.0 / kPi;
  std::vector<ps::View> views;
  for (int r = 0; r < o.rows; ++r) {
    for (int c = 0; c < o.cols; ++c) {
      ps::View v;
      const int k = r * o.cols + c;
      const double yaw = (c - (o.cols - 1) / 2.0) * o.hfov * (1.0 - o.overlap);
      const double pitch = (r - (o.rows - 1) / 2.0) * vfov * (1.0 - o.overlap);
      v.rotation = ps::rotation_ypr(yaw * kPi / 180.0, pitch * kPi / 180.0 + 0.01 * ((k % 3) - 1), 0.008 * ((k % 2) ? 1 : -1));
      v.focal = focal;
      v.gain = 1.0 + o.spread * (((k * 7) % 5) - 2) / 2.0;
      v.vignette = o.vignette;
      v.k1 = o.k1;
      views.push_back(v);
    }
  }
  const int n = static_cast<int>(views.size());
  std::printf("photomerge bench: %d views %dx%d (%.1f MP), hfov %.1f deg, focal %.1f px, scene %dx%d (radius %.0f), %u threads\n", n,
              o.width, o.height, o.width * static_cast<double>(o.height) / 1e6, o.hfov, focal, scene.width, scene.height, radius,
              pool.threads());
  double t = now_ms();
  std::vector<Raster> rasters;
  ps::Grain grain{o.grain, std::max(1.0, radius / focal * 1.5)};
  for (int k = 0; k < n; ++k) {
    std::vector<std::uint8_t> px;
    Raster ras = render(scene, radius, views[static_cast<std::size_t>(k)], o.width, o.height, grain, px, pool);
    if (!o.dump.empty()) {
      std::filesystem::create_directories(o.dump);
      char name[64];
      std::snprintf(name, sizeof name, "/view-%02d.png", k + 1);
      write_png(o.dump + name, px.data(), o.width, o.height, pool);
    }
    rasters.push_back(std::move(ras));
  }
  std::printf("  rendered views in %.0f ms; footprint %.0f MB\n", now_ms() - t, process_footprint() / 1048576.0);
  std::vector<PanoSource> src;
  for (const Raster &r : rasters) {
    src.push_back({&r, IRect{0, 0, o.width, o.height}});
  }
  PhotomergeParams p;
  p.layout = o.layout;
  p.blend = o.blend;
  p.vignette = o.vignette > 0.0;
  p.distortion = o.k1 != 0.0;
  p.bands = o.bands;
  const std::uint64_t before = process_footprint();
  PhotomergeResult res;
  double total = 0.0;
  for (int r = 0; r < o.repeat; ++r) {
    res = PhotomergeResult{};
    t = now_ms();
    res = photomerge(src, p, pool);
    total = now_ms() - t;
    if (o.repeat > 1) {
      std::printf("  run %d: %.0f ms\n", r + 1, total);
    }
  }
  const PhotomergeStats &s = res.stats;
  std::printf("  result: %s layout -> %s projection, canvas %dx%d (%.1f MP), scale %.3f, placed %d/%d, pairs %d\n", pano_layout_name(s.layout),
              pano_projection_name(s.projection), res.width, res.height, res.width * static_cast<double>(res.height) / 1e6, s.scale,
              s.placed, n, s.pairs);
  std::printf("  model: rms %.3f px (max %.2f), rotation rms %.3f, homography rms %.3f, focal %.1f (truth %.1f), k1 %.4f (truth %.4f), "
              "hspan %.1f, vspan %.1f deg, wave %d\n",
              s.rms, s.max_error, s.rotation_rms, s.homography_rms, s.focal, focal, s.k1, o.k1, s.hspan_deg, s.vspan_deg, s.wave);
  std::printf("  blend: %d bands, %d multi-image tiles, %d corrected tiles; vignette fitted %d (a %.3f b %.3f)\n", s.bands, s.blended_tiles,
              s.corrected_tiles, s.vignette_fitted, s.vignette_a, s.vignette_b);
  std::printf("  time: total %.0f ms = prepare %.0f, features %.0f, match %.0f, align %.0f, low %.0f, seams %.0f, warp %.0f, blend %.0f\n",
              total, s.ms_prepare, s.ms_features, s.ms_match, s.ms_align, s.ms_low, s.ms_seams, s.ms_warp, s.ms_blend);
  std::printf("  footprint: before %.0f MB, after %.0f MB\n", before / 1048576.0, process_footprint() / 1048576.0);
  for (std::size_t k = 0; k < s.gains.size(); ++k) {
    std::printf("  gain %zu: %.3f %.3f %.3f\n", k + 1, s.gains[k][0], s.gains[k][1], s.gains[k][2]);
  }
  for (const std::string &note : s.notes) {
    std::printf("  note: %s\n", note.c_str());
  }
  if (o.metrics) {
    double sum = 0.0;
    double worst = 0.0;
    int samples = 0;
    for (int i = 0; i < n; ++i) {
      for (int j = 0; j < n; ++j) {
        if (i == j || !res.placed[static_cast<std::size_t>(i)] || !res.placed[static_cast<std::size_t>(j)]) {
          continue;
        }
        for (int y = 0; y < o.height; y += 40) {
          for (int x = 0; x < o.width; x += 40) {
            double tx = 0.0;
            double ty = 0.0;
            ps::View a = views[static_cast<std::size_t>(i)];
            ps::View b = views[static_cast<std::size_t>(j)];
            if (o.k1 != 0.0) {
              continue;
            }
            if (!ps::true_map(a, b, o.width, o.height, o.width, o.height, x, y, tx, ty)) {
              continue;
            }
            double cx = 0.0;
            double cy = 0.0;
            double ex = 0.0;
            double ey = 0.0;
            if (!res.map.to_canvas(i, x, y, cx, cy) || !res.map.to_source(j, cx, cy, ex, ey)) {
              continue;
            }
            const double e = std::hypot(ex - tx, ey - ty);
            sum += e;
            worst = std::max(worst, e);
            ++samples;
          }
        }
      }
    }
    if (samples > 0) {
      std::printf("  accuracy: pairwise mapping error mean %.3f px, max %.3f px over %d overlap samples\n", sum / samples, worst, samples);
    }
    if (!s.gains.empty()) {
      double lo = 1e9;
      double hi = 0.0;
      double raw_lo = 1e9;
      double raw_hi = 0.0;
      for (int k = 0; k < n; ++k) {
        if (!res.placed[static_cast<std::size_t>(k)]) {
          continue;
        }
        const double e = s.gains[static_cast<std::size_t>(k)][1] * views[static_cast<std::size_t>(k)].gain;
        lo = std::min(lo, e);
        hi = std::max(hi, e);
        raw_lo = std::min(raw_lo, views[static_cast<std::size_t>(k)].gain);
        raw_hi = std::max(raw_hi, views[static_cast<std::size_t>(k)].gain);
      }
      std::printf("  exposure: source gain spread %.3f, after gain compensation %.3f (max/min)\n", raw_hi / raw_lo, hi / lo);
    }
    if (o.blend && o.reference) {
      std::vector<std::vector<std::uint8_t>> level(static_cast<std::size_t>(n));
      for (int k = 0; k < n; ++k) {
        ps::View v = views[static_cast<std::size_t>(k)];
        v.gain = 1.0;
        v.vignette = 0.0;
        render(scene, radius, v, o.width, o.height, grain, level[static_cast<std::size_t>(k)], pool);
      }
      auto truth = [&](int k, int x, int y, double &out) {
        double sx = 0.0;
        double sy = 0.0;
        if (!res.map.to_source(k, x, y, sx, sy) || sx < 0.0 || sy < 0.0 || sx > o.width - 1.0 || sy > o.height - 1.0) {
          return false;
        }
        const int x0 = std::min(static_cast<int>(sx), o.width - 2);
        const int y0 = std::min(static_cast<int>(sy), o.height - 2);
        const double fx = sx - x0;
        const double fy = sy - y0;
        const std::vector<std::uint8_t> &px = level[static_cast<std::size_t>(k)];
        auto at = [&](int xx, int yy) {
          return luma_of(px.data() + (static_cast<std::size_t>(yy) * static_cast<std::size_t>(o.width) + static_cast<std::size_t>(xx)) * 4);
        };
        const double top = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * fx;
        const double bottom = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * fx;
        out = top + (bottom - top) * fy;
        return true;
      };
      double sum_img = 0.0;
      double sum_ref = 0.0;
      for (int y = 0; y < res.height; y += 16) {
        for (int x = 0; x < res.width; x += 16) {
          const int a = label_at(res, x, y);
          const std::uint8_t *p0 = visible_pixel(res, x, y);
          double r0 = 0.0;
          if (a >= 0 && p0 && truth(a, x, y, r0)) {
            sum_img += luma_of(p0);
            sum_ref += r0;
          }
        }
      }
      const double scale = sum_ref > 0.0 ? sum_img / sum_ref : 1.0;
      double seam = 0.0;
      double inner = 0.0;
      double mean = 0.0;
      long ns = 0;
      long ni = 0;
      for (int y = 0; y < res.height; y += 2) {
        for (int x = 0; x + 1 < res.width; ++x) {
          const int a = label_at(res, x, y);
          const int b = label_at(res, x + 1, y);
          const std::uint8_t *p0 = visible_pixel(res, x, y);
          const std::uint8_t *p1 = visible_pixel(res, x + 1, y);
          double r0 = 0.0;
          double r1 = 0.0;
          if (a < 0 || b < 0 || !p0 || !p1 || !truth(a, x, y, r0) || !truth(b, x + 1, y, r1)) {
            continue;
          }
          const double gr = scale * (r1 - r0);
          const double err = std::fabs((luma_of(p1) - luma_of(p0)) - gr);
          if (a != b) {
            seam += err;
            ++ns;
          } else if ((x & 7) == 0) {
            inner += err;
            mean += std::fabs(gr);
            ++ni;
          }
        }
      }
      if (ns > 0 && ni > 0) {
        std::printf("  seams: gradient error against an equal-exposure reference, in units of the mean gradient: across seams %.3f, "
                    "elsewhere %.3f (%ld seam px)\n",
                    seam / ns / (mean / ni), inner / ni / (mean / ni), ns);
      }
    }
  }
  if (!o.dump.empty()) {
    const int scale = std::max(1, static_cast<int>(std::ceil(std::max(res.width, res.height) / 4096.0)));
    const int w = (res.width + scale - 1) / scale;
    const int h = (res.height + scale - 1) / scale;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
    std::vector<std::uint8_t> labels(out.size(), 0);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const std::uint8_t *p = visible_pixel(res, x * scale, y * scale);
        std::uint8_t *d = out.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
        if (p) {
          std::memcpy(d, p, 4);
        }
        const int l = label_at(res, x * scale, y * scale);
        std::uint8_t *q = labels.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
        if (l >= 0) {
          q[0] = static_cast<std::uint8_t>(60 + (l * 97) % 190);
          q[1] = static_cast<std::uint8_t>(60 + (l * 53) % 190);
          q[2] = static_cast<std::uint8_t>(60 + (l * 151) % 190);
          q[3] = 255;
        }
      }
    }
    write_png(o.dump + "/composite.png", out.data(), w, h, pool);
    for (std::size_t k = 0; k < res.layers.size(); ++k) {
      std::vector<std::uint8_t> lay(out.size(), 0);
      for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
          const std::uint8_t *p = res.layers[k].pixel(x * scale, y * scale);
          if (p) {
            std::memcpy(lay.data() + (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4, p, 4);
          }
        }
      }
      char name[64];
      std::snprintf(name, sizeof name, "/layer-%02zu.png", k + 1);
      write_png(o.dump + name, lay.data(), w, h, pool);
    }
    write_png(o.dump + "/labels.png", labels.data(), w, h, pool);
    std::ofstream truth(o.dump + "/truth.txt");
    truth << "focal " << focal << "\n";
    for (int k = 0; k < n; ++k) {
      const ps::View &v = views[static_cast<std::size_t>(k)];
      truth << "view " << k + 1 << " gain " << v.gain << " rotation";
      for (double m : v.rotation) {
        truth << ' ' << m;
      }
      truth << "\n";
    }
  }
  return 0;
}

}
