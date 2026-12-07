#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/assets/store/journal.hpp"
#include "editor/base/mapped_file.hpp"
#include "editor/base/scratch.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/kernel/kernel.hpp"
#include "editor/operators/adjust/adjust.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/filter.hpp"
#include "editor/operators/geometry/liquify.hpp"
#include "editor/operators/geometry/resize.hpp"
#include "editor/operators/geometry/seam_carve.hpp"
#include "editor/operators/geometry/transform.hpp"
#include "editor/operators/paint/brush.hpp"
#include "editor/operators/paint/content_aware.hpp"
#include "editor/operators/paint/flood.hpp"
#include "editor/operators/paint/gradient.hpp"
#include "editor/operators/paint/move_pixels.hpp"
#include "editor/operators/paint/retouch.hpp"
#include "editor/operators/segment/edge_map.hpp"
#include "editor/operators/segment/grabcut.hpp"
#include "editor/operators/segment/quick_select.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/mask_transform.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/operators/style/layer_style.hpp"
#include "editor/operators/style/shape.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/worker/service.hpp"

#include "../src/assets/codecs/compression_internal.hpp"
#include "worker_process.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <map>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

inline std::vector<std::uint8_t> to_vector(const editor::ByteBuffer &b) {
  return std::vector<std::uint8_t>(b.begin(), b.end());
}

using namespace editor;

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }

struct Stats {
  double median = 0;
  double min = 0;
  double max = 0;
};

Stats stats(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  Stats s;
  s.min = v.front();
  s.max = v.back();
  s.median = v[v.size() / 2];
  return s;
}

struct CaseRecord {
  std::string name;
  Stats wall;
  std::size_t n = 0;
  std::string digest;
  double load_start = -1;
};

struct RunInfo {
  std::string json_path;
  unsigned threads = 0;
  double next_load = -1;
  std::vector<CaseRecord> cases;
};

RunInfo &run_info() {
  static RunInfo info;
  return info;
}

double load1() {
  double avg[3] = {0, 0, 0};
  return getloadavg(avg, 3) >= 1 ? avg[0] : -1;
}

Json loadavg_json() {
  double avg[3] = {0, 0, 0};
  if (getloadavg(avg, 3) != 3) {
    return nullptr;
  }
  return Json::array({avg[0], avg[1], avg[2]});
}

void record_case(const std::string &name, const Stats &wall, std::size_t n) {
  RunInfo &info = run_info();
  info.cases.push_back({name, wall, n, {}, info.next_load});
  info.next_load = load1();
}

void record_digest(const std::string &name, const std::string &digest) {
  for (CaseRecord &c : run_info().cases) {
    if (c.name == name) {
      c.digest = digest;
      return;
    }
  }
  run_info().cases.push_back({name, {}, 0, digest, -1});
}

std::string short_digest(const void *data, std::size_t size) { return to_hex(sha256(data, size)).substr(0, 16); }

bool write_json(const std::vector<std::string> &args, const Json &load_start) {
  const RunInfo &info = run_info();
  Json cases = Json::array();
  for (const CaseRecord &c : info.cases) {
    Json one{{"name", c.name}, {"n", c.n}, {"digest", c.digest.empty() ? Json(nullptr) : Json(c.digest)}};
    if (c.n > 0) {
      one["median_ms"] = c.wall.median;
      one["min_ms"] = c.wall.min;
      one["max_ms"] = c.wall.max;
    }
    one["load1_start"] = c.load_start >= 0 ? Json(c.load_start) : Json(nullptr);
    cases.push_back(std::move(one));
  }
  const Json doc{{"tool", "editor-bench"},
                 {"args", args},
                 {"threads", info.threads},
                 {"cores", std::thread::hardware_concurrency()},
                 {"loadavg_start", load_start},
                 {"loadavg_end", loadavg_json()},
                 {"cases", cases}};
  std::ofstream file(info.json_path);
  file << doc.dump(2) << "\n";
  return static_cast<bool>(file);
}

struct Bench {
  ThreadPool pool;
  test_support::TempDir temp{"editor-bench"};
  std::string dir = temp.path();
  Journal journal{dir};
  AssetStore assets{dir};
  Kernel kernel{pool, journal, assets};
  Service service{kernel};
  int counter = 0;

  explicit Bench(unsigned threads) : pool(threads) {}
  ~Bench() { journal.close_all(); }

  struct Result {
    Json response;
    Blob binary;
    double wall_ms = 0;
  };

  Result call(const std::string &method, const Json &payload, const std::vector<std::uint8_t> &bin = {},
              const std::string &key = "") {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "b" + std::to_string(++counter)},
             {"method", method},
             {"payload", payload}};
    if (!key.empty()) {
      req["idempotency_key"] = key;
    }
    InFrame in;
    in.json = req.dump();
    in.binary = bin;
    in.received = Clock::now();
    auto t0 = Clock::now();
    OutFrame out = service.handle(in);
    double wall = ms_since(t0);
    Result r{Json::parse(out.json), out.binary, wall};
    if (!r.response["ok"].get<bool>()) {
      throw std::runtime_error("bench call " + method + " failed: " + out.json);
    }
    return r;
  }

  Json tx(std::uint64_t rev, Json ops) {
    return Json{{"transaction_id", "bench-" + std::to_string(rev)},
                {"expected_revision", rev},
                {"origin", "human"},
                {"label", "bench"},
                {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
                {"operations", ops}};
  }
};

std::uintmax_t chain_bytes(Bench &b, const std::string &doc, bool packs) {
  const Document &d = b.kernel.documents().find(doc);
  std::uintmax_t total = 0;
  auto add = [&](const std::string &name) {
    std::error_code ec;
    const std::uintmax_t n = name.empty() ? 0 : std::filesystem::file_size(b.journal.path(name), ec);
    total += ec ? 0 : n;
  };
  for (const LogEntry &l : d.chain.logs) {
    add(packs ? l.pack : l.name);
  }
  if (packs) {
    for (const std::string &p : d.chain.packs) {
      add(p);
    }
  }
  return total;
}

std::vector<double> diagonal_dabs(int count, double size) {
  std::vector<double> dabs;
  for (int i = 0; i < count; ++i) {
    double t = static_cast<double>(i) / (count - 1);
    dabs.push_back(t * size);
    dabs.push_back(t * size);
  }
  return dabs;
}

Json stroke_op(const std::string &layer, const std::vector<double> &dabs, int color) {
  return Json{{"op", "stroke.apply"},
              {"target_id", layer},
              {"args",
               {{"tool", "brush"},
                {"color", {color, 80, 200 - color / 2}},
                {"size", 100},
                {"hardness", 0.8},
                {"opacity", 1},
                {"flow", 1},
                {"clip", nullptr},
                {"dabs", dabs}}}};
}

std::vector<std::uint8_t> photo_like(int w, int h) {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  std::mt19937 rng(42);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      double fx = static_cast<double>(x) / w;
      double fy = static_cast<double>(y) / h;
      int noise = static_cast<int>(rng() % 9) - 4;
      p[0] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(255 * fx) + noise, 0, 255));
      p[1] = static_cast<std::uint8_t>(
          std::clamp(static_cast<int>(127 + 120 * std::sin(fx * 9 + fy * 7)) + noise, 0, 255));
      p[2] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(255 * fy) + noise, 0, 255));
      p[3] = 255;
    }
  }
  return px;
}

void print(const char *name, const std::vector<double> &wall, const std::vector<double> &worker) {
  Stats w = stats(wall);
  Stats k = stats(worker);
  std::printf("%-44s median %8.2f ms  min %8.2f  max %8.2f  (worker_ms median %8.2f)  n=%zu\n", name, w.median, w.min,
              w.max, k.median, wall.size());
  std::fflush(stdout);
  record_case(name, w, wall.size());
}

std::vector<std::uint8_t> noisy(int w, int h) {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  std::mt19937 rng(7);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    for (int c = 0; c < 3; ++c) {
      px[i + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(92 + rng() % 73);
    }
    px[i + 3] = 255;
  }
  std::size_t seed = (static_cast<std::size_t>(h / 2) * w + static_cast<std::size_t>(w / 2)) * 4;
  px[seed] = 128;
  px[seed + 1] = 128;
  px[seed + 2] = 128;
  return px;
}

FloodParams flood_params(int size, int tolerance, int color) {
  FloodParams p;
  p.x = size / 2;
  p.y = size / 2;
  p.color = {{static_cast<std::uint8_t>(color), 90, 200, 255}};
  p.tolerance = tolerance;
  return p;
}

GradientParams gradient_params(int size) {
  GradientParams g;
  g.x0 = 0.0f;
  g.y0 = 0.0f;
  g.x1 = static_cast<float>(size);
  g.y1 = static_cast<float>(size) * 0.5f;
  g.from = {{255, 120, 0, 255}};
  g.to = {{0, 60, 255, 128}};
  g.opacity = 0.9f;
  return g;
}

GradientParams gradient_stop_params(int size) {
  GradientParams g = gradient_params(size);
  g.color_stops = {{0.0f, 0.5f, {{255, 120, 0, 255}}},
                   {0.3f, 0.3f, {{20, 200, 90, 255}}},
                   {0.55f, 0.5f, {{250, 250, 250, 255}}},
                   {0.8f, 0.7f, {{90, 20, 160, 255}}},
                   {1.0f, 0.5f, {{0, 60, 255, 255}}}};
  g.alpha_stops = {{0.0f, 0.5f, 1.0f}, {0.6f, 0.5f, 0.4f}, {1.0f, 0.5f, 0.5f}};
  return g;
}

Json flood_op(const std::string &layer, int size, int tolerance, int color) {
  return Json{{"op", "fill.flood"},
              {"target_id", layer},
              {"args",
               {{"x", size / 2},
                {"y", size / 2},
                {"color", {color, 90, 200, 255}},
                {"tolerance", tolerance},
                {"contiguous", true},
                {"sample", "layer"}}}};
}

Json gradient_op(const std::string &layer, int size) {
  return Json{{"op", "gradient.apply"},
              {"target_id", layer},
              {"args",
               {{"kind", "linear"},
                {"x0", 0},
                {"y0", 0},
                {"x1", size},
                {"y1", size / 2},
                {"from", {255, 120, 0, 255}},
                {"to", {0, 60, 255, 128}},
                {"opacity", 0.9}}}};
}

std::size_t count_changed(const Raster &a, const Raster &b, ThreadPool &pool) {
  std::size_t bytes = static_cast<std::size_t>(a.width()) * a.height() * 4;
  std::vector<std::uint8_t> x(bytes);
  std::vector<std::uint8_t> y(bytes);
  read_pixels(a, a.canvas(), x.data(), static_cast<std::size_t>(a.width()) * 4, pool);
  read_pixels(b, b.canvas(), y.data(), static_cast<std::size_t>(b.width()) * 4, pool);
  std::size_t n = 0;
  for (std::size_t i = 0; i < bytes; i += 4) {
    n += std::memcmp(x.data() + i, y.data() + i, 4) != 0 ? 1 : 0;
  }
  return n;
}

int fill_bench(Bench &b, int size, int iterations, const std::string &loop, double seconds) {
  Raster white(size, size);
  fill_raw(white, {{255, 255, 255, 255}});
  std::vector<std::uint8_t> noise = noisy(size, size);
  Raster grain(size, size);
  write_pixels(grain, 0, 0, noise.data(), size, size, static_cast<std::size_t>(size) * 4, b.pool);
  std::vector<std::uint8_t> plain(static_cast<std::size_t>(size) * size * 4, 255);
  Raster unshared(size, size);
  write_pixels(unshared, 0, 0, plain.data(), size, size, static_cast<std::size_t>(size) * 4, b.pool);
  if (!loop.empty()) {
    auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
    int n = 0;
    while (Clock::now() < end) {
      if (loop == "flood") {
        Raster r = white;
        flood_fill(r, flood_params(size, 0, n % 200), nullptr, b.pool);
      } else if (loop == "flood-unshared") {
        Raster r = unshared;
        flood_fill(r, flood_params(size, 0, n % 200), nullptr, b.pool);
      } else if (loop == "flood-noisy") {
        Raster r = grain;
        flood_fill(r, flood_params(size, 32, n % 200), nullptr, b.pool);
      } else if (loop == "gradient") {
        Raster r = white;
        apply_gradient(r, gradient_params(size), b.pool);
      } else if (loop == "gradient-stops") {
        Raster r = white;
        apply_gradient(r, gradient_stop_params(size), b.pool);
      } else if (loop == "gradient-perceptual" || loop == "gradient-stops-perceptual") {
        Raster r = white;
        GradientParams g = loop == "gradient-perceptual" ? gradient_params(size) : gradient_stop_params(size);
        g.interpolation = GradientInterpolation::Perceptual;
        apply_gradient(r, g, b.pool);
      } else {
        std::fprintf(stderr, "unknown loop %s\n", loop.c_str());
        return 2;
      }
      ++n;
    }
    std::printf("loop %s: %d iterations\n", loop.c_str(), n);
    return 0;
  }
  {
    std::vector<double> wall;
    IRect rect;
    for (int i = 0; i < iterations; ++i) {
      Raster r = white;
      auto t0 = Clock::now();
      rect = flood_fill(r, flood_params(size, 0, i % 200), nullptr, b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator flood_fill uniform white, contiguous", wall, wall);
    std::printf("  rect %d,%d %dx%d\n", rect.x, rect.y, rect.w, rect.h);
    wall.clear();
    for (int i = 0; i < iterations; ++i) {
      Raster r = unshared;
      auto t0 = Clock::now();
      rect = flood_fill(r, flood_params(size, 0, i % 200), nullptr, b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator flood_fill uniform white, unshared tiles", wall, wall);
  }
  {
    std::vector<double> wall;
    IRect rect;
    Raster last;
    for (int i = 0; i < iterations; ++i) {
      Raster r = grain;
      auto t0 = Clock::now();
      rect = flood_fill(r, flood_params(size, 32, i % 200), nullptr, b.pool);
      wall.push_back(ms_since(t0));
      last = r;
    }
    print("operator flood_fill noisy, tolerance 32", wall, wall);
    std::size_t changed = count_changed(grain, last, b.pool);
    std::printf("  rect %d,%d %dx%d, filled %zu of %zu pixels (%.1f%%)\n", rect.x, rect.y, rect.w, rect.h, changed,
                static_cast<std::size_t>(size) * size, 100.0 * static_cast<double>(changed) / (double(size) * size));
  }
  {
    std::vector<double> wall;
    FloodParams p = flood_params(size, 32, 7);
    p.contiguous = false;
    for (int i = 0; i < iterations; ++i) {
      Raster r = grain;
      auto t0 = Clock::now();
      flood_fill(r, p, nullptr, b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator flood_fill noisy, tolerance 32, global", wall, wall);
  }
  {
    std::vector<double> wall;
    for (int i = 0; i < iterations; ++i) {
      Raster r = white;
      auto t0 = Clock::now();
      apply_gradient(r, gradient_params(size), b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator apply_gradient linear (opaque layer)", wall, wall);
    wall.clear();
    for (int i = 0; i < iterations; ++i) {
      Raster r = white;
      auto t0 = Clock::now();
      apply_gradient(r, gradient_stop_params(size), b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator apply_gradient linear, 5 colour + 3 opacity stops (opaque layer)", wall, wall);
    wall.clear();
    Raster empty(size, size);
    for (int i = 0; i < iterations; ++i) {
      Raster r = empty;
      auto t0 = Clock::now();
      apply_gradient(r, gradient_params(size), b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator apply_gradient linear (empty layer)", wall, wall);
  }
  for (int side : {64, 256, 512}) {
    const std::vector<std::uint8_t> ones(static_cast<std::size_t>(side) * side, 255);
    MaskPtr sel = mask_from_bytes(size, size, 0, IRect{size / 4, size / 4, side, side}, ones.data(),
                                  static_cast<std::size_t>(side), b.pool);
    std::vector<double> wall;
    for (int i = 0; i < std::min(iterations, 5); ++i) {
      Raster r = grain;
      auto t0 = Clock::now();
      apply_patch(r, *sel, side + 16, 0, false, b.pool);
      wall.push_back(ms_since(t0));
    }
    print(
        ("operator apply_patch source " + std::to_string(side) + "x" + std::to_string(side) + " (noisy layer)").c_str(),
        wall, wall);
  }
  Json made = b.call("document.create", {{"name", "fill"}, {"width", size}, {"height", size}, {"background", "white"}})
                  .response["result"];
  std::string doc = made["document_id"];
  std::string bg = made["nodes"][0]["id"];
  std::vector<std::uint8_t> noise_png =
      to_vector(encode_png(noise.data(), size, size, static_cast<std::size_t>(size) * 4, &b.pool));
  Json opened = b.call("document.open_png", {{"name", "noise"}}, noise_png).response["result"];
  std::string ndoc = opened["document_id"];
  std::string nbg = opened["nodes"][0]["id"];
  auto commit_loop = [&](const char *name, const std::string &d, const std::function<Json(int)> &ops) {
    std::vector<double> wall;
    std::vector<double> worker;
    std::vector<double> undo_wall;
    std::uint64_t rev = b.call("document.snapshot", {{"document_id", d}}).response["result"]["revision"];
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r = b.call("edit.commit", {{"document_id", d}, {"transaction", b.tx(rev, ops(i))}});
      ++rev;
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
      Bench::Result u = b.call("edit.undo", {{"document_id", d}, {"expected_revision", rev}});
      ++rev;
      undo_wall.push_back(u.wall_ms);
    }
    print(name, wall, worker);
    std::string undo_name = std::string("  edit.undo of it");
    print(undo_name.c_str(), undo_wall, undo_wall);
  };
  commit_loop("edit.commit fill.flood uniform white", doc,
              [&](int i) { return Json::array({flood_op(bg, size, 0, (i * 20) % 200)}); });
  commit_loop("edit.commit fill.flood noisy tol 32", ndoc,
              [&](int i) { return Json::array({flood_op(nbg, size, 32, (i * 20) % 200)}); });
  commit_loop("edit.commit gradient.apply linear", doc, [&](int) { return Json::array({gradient_op(bg, size)}); });
  return 0;
}

Raster photo_raster(int size, ThreadPool &pool) {
  std::vector<std::uint8_t> px = photo_like(size, size);
  Raster r(size, size);
  write_pixels(r, 0, 0, px.data(), size, size, static_cast<std::size_t>(size) * 4, pool);
  return r;
}

std::vector<Raster> five_layers(int size, ThreadPool &pool) {
  std::vector<Raster> layers;
  layers.push_back(photo_raster(size, pool));
  layers.emplace_back(size, size);
  const Rgba8 fills[3] = {{{250, 200, 120, 160}}, {{20, 60, 140, 200}}, {{128, 30, 220, 255}}};
  for (const Rgba8 &c : fills) {
    Raster r(size, size);
    fill_raw(r, c);
    layers.push_back(std::move(r));
  }
  return layers;
}

std::vector<const Raster *> pointers(const std::vector<Raster> &layers) {
  std::vector<const Raster *> out;
  for (const Raster &r : layers) {
    out.push_back(&r);
  }
  return out;
}

void time_op(const char *name, int iterations, const std::function<void()> &fn) {
  std::vector<double> wall;
  for (int i = 0; i < iterations; ++i) {
    auto t0 = Clock::now();
    fn();
    wall.push_back(ms_since(t0));
  }
  print(name, wall, wall);
}

std::string effects_digest(const LayerEffects &fx, ThreadPool &pool) {
  std::vector<std::uint8_t> all;
  for (const Raster *r : {&fx.shadow, &fx.stroke, &fx.gradient_fill, &fx.glow, &fx.inner, &fx.inner_glow,
                          &fx.bevel_highlight, &fx.bevel_shadow}) {
    if (r->width() > 0 && r->height() > 0) {
      const std::size_t at = all.size();
      all.resize(at + static_cast<std::size_t>(r->width()) * static_cast<std::size_t>(r->height()) * 4);
      read_pixels(*r, r->canvas(), all.data() + at, static_cast<std::size_t>(r->width()) * 4, pool);
    }
  }
  return short_digest(all.data(), all.size());
}

LayerStyle all_effects_style() {
  LayerStyle s;
  s.shadow.enabled = s.stroke.enabled = s.glow.enabled = s.inner.enabled = true;
  s.inner_glow.enabled = s.bevel.enabled = s.gradient.enabled = true;
  s.shadow.size = s.glow.size = s.inner.size = s.inner_glow.size = s.bevel.size = 20;
  s.stroke.size = 6;
  return s;
}

int style_bench(Bench &b, int size, int iterations, const std::string &loop, double seconds) {
  ShapeSpec shape;
  shape.kind = ShapeLayerKind::RoundedRect;
  shape.x = size * 0.1;
  shape.y = size * 0.1;
  shape.w = size * 0.8;
  shape.h = size * 0.8;
  shape.radius = size * 0.05;
  shape.fill = {40, 90, 200};
  const Raster pixels = render_shape(shape, size, size, b.pool);
  auto styled = [](auto set) {
    LayerStyle s;
    set(s);
    return s;
  };
  const std::vector<std::pair<const char *, LayerStyle>> cases = {
      {"drop shadow 20", styled([](LayerStyle &s) {
         s.shadow.enabled = true;
         s.shadow.size = 20;
         s.shadow.distance = 10;
       })},
      {"stroke 6", styled([](LayerStyle &s) {
         s.stroke.enabled = true;
         s.stroke.size = 6;
       })},
      {"outer glow 20", styled([](LayerStyle &s) {
         s.glow.enabled = true;
         s.glow.size = 20;
       })},
      {"inner shadow 20", styled([](LayerStyle &s) {
         s.inner.enabled = true;
         s.inner.size = 20;
       })},
      {"inner glow 20", styled([](LayerStyle &s) {
         s.inner_glow.enabled = true;
         s.inner_glow.size = 20;
       })},
      {"bevel 20", styled([](LayerStyle &s) {
         s.bevel.enabled = true;
         s.bevel.size = 20;
       })},
      {"gradient overlay", styled([](LayerStyle &s) { s.gradient.enabled = true; })},
      {"angle overlay + gradient stroke", styled([](LayerStyle &s) {
         s.gradient.enabled = true;
         s.gradient.style = GradientStyle::Angle;
         s.stroke.enabled = true;
         s.stroke.size = 20;
         s.stroke.fill = StrokeFill::Gradient;
         s.stroke.gradient.style = GradientStyle::Diamond;
       })},
      {"all + contours + noise", [] {
         LayerStyle s = all_effects_style();
         Contour ring;
         ring.name = "Ring - Double";
         ring.points = {{0, 0, false}, {48, 230, false}, {96, 30, false}, {160, 30, false}, {208, 230, false}, {255, 0, false}};
         s.shadow.contour = s.glow.contour = s.inner.contour = s.inner_glow.contour = s.satin.contour = ring;
         s.shadow.anti_aliased = s.glow.anti_aliased = true;
         s.shadow.noise = s.glow.noise = s.inner.noise = s.inner_glow.noise = 0.5;
         s.bevel.gloss = ring;
         s.bevel.contour_enabled = true;
         s.bevel.contour = ring;
         s.stroke.fill = StrokeFill::Gradient;
         return s;
       }()},
      {"all + 2 shadows, inner shadow, stroke more", [] {
         LayerStyle s = all_effects_style();
         DropShadow d = s.shadow;
         d.enabled = true;
         d.distance = 15;
         s.more_shadows = {d, d};
         s.more_shadows[1].angle = 30;
         InnerShadow in = s.inner;
         in.enabled = true;
         s.more_inner = {in};
         StrokeEffect st = s.stroke;
         st.enabled = true;
         st.size = 12;
         s.more_strokes = {st};
         return s;
       }()},
      {"all of them", all_effects_style()},
  };
  auto render = [&](const LayerStyle &style) {
    LayerEffects::Source source;
    source.style_version = 1;
    return render_effects(pixels, nullptr, style, source, b.pool);
  };
  if (!loop.empty()) {
    auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
    int n = 0;
    while (Clock::now() < end) {
      render(cases.back().second);
      ++n;
    }
    std::printf("%s: %d renders in %.1f s\n", loop.c_str(), n, seconds);
    return 0;
  }
  for (const auto &c : cases) {
    time_op(c.first, iterations, [&] { render(c.second); });
  }
  for (const auto &c : cases) {
    const std::string digest = effects_digest(*render(c.second), b.pool);
    std::printf("digest %-24s %s\n", c.first, digest.c_str());
    record_digest(c.first, digest);
  }
  {
    const LayerStyle &all = cases.back().second;
    const std::shared_ptr<const LayerEffects> base =
        render_effects(pixels, nullptr, all, effects_source(pixels, nullptr, 1), b.pool);
    Raster dabbed = pixels;
    const double cx = shape.x;
    const double cy = size * 0.5;
    const double radius = 150.0;
    for (int ty = static_cast<int>(cy - radius) / kTileSize; ty <= static_cast<int>(cy + radius) / kTileSize; ++ty) {
      for (int tx = std::max(0, static_cast<int>(cx - radius)) / kTileSize;
           tx <= static_cast<int>(cx + radius) / kTileSize; ++tx) {
        Tile &t = dabbed.writable(tx, ty);
        const IRect tr = dabbed.tile_rect(tx, ty);
        for (int y = tr.y; y < tr.bottom(); ++y) {
          for (int x = tr.x; x < tr.right(); ++x) {
            const double cov = std::clamp(radius - std::hypot(x + 0.5 - cx, y + 0.5 - cy) + 0.5, 0.0, 1.0);
            std::uint8_t *p = t.px + static_cast<std::size_t>(y - tr.y) * kTileStride +
                              static_cast<std::size_t>(x - tr.x) * 4;
            p[3] = static_cast<std::uint8_t>(std::lround(p[3] * (1.0 - cov)));
          }
        }
        dabbed.finish(tx, ty);
      }
    }
    EffectsUpdate info;
    time_op("all of them, incremental after a 300 px dab", iterations, [&] {
      update_effects(base, dabbed, nullptr, all, effects_source(dabbed, nullptr, 1), b.pool, &info);
    });
    std::printf("  %d changed tiles, window %d x %d, %s\n", info.changed_tiles, info.window.w, info.window.h,
                info.kind == EffectsUpdate::Kind::Partial ? "partial" : "full");
    const LayerStyle &shaped = cases[cases.size() - 3].second;
    const std::shared_ptr<const LayerEffects> shaped_base =
        render_effects(pixels, nullptr, shaped, effects_source(pixels, nullptr, 1), b.pool);
    time_op("all + contours + noise, incremental after the dab", iterations, [&] {
      update_effects(shaped_base, dabbed, nullptr, shaped, effects_source(dabbed, nullptr, 1), b.pool, &info);
    });
    std::printf("  %d changed tiles, window %d x %d, %s\n", info.changed_tiles, info.window.w, info.window.h,
                info.kind == EffectsUpdate::Kind::Partial ? "partial" : "full");
  }
  Json made = b.call("document.create", {{"name", "styles"}, {"width", size}, {"height", size}, {"background", "white"}})
                  .response["result"];
  const std::string doc = made["document_id"];
  std::uint64_t rev = b.call("document.snapshot", {{"document_id", doc}}).response["result"]["revision"];
  const Json shape_json{{"kind", "rounded_rect"}, {"x", shape.x},           {"y", shape.y},       {"w", shape.w},
                        {"h", shape.h},           {"radius", shape.radius}, {"fill", {40, 90, 200}}};
  Json created = b.call("edit.commit", {{"document_id", doc},
                                        {"transaction", b.tx(rev, {{{"op", "shape.create"}, {"args", {{"shape", shape_json}}}}})}})
                     .response["result"];
  rev = created["revision"];
  const std::string layer = created["snapshot"]["nodes"].back()["id"];
  rev = b.call("edit.commit",
               {{"document_id", doc},
                {"transaction",
                 b.tx(rev, {{{"op", "layer.rasterize"}, {"target_id", layer}},
                            {{"op", "layer.style.set"},
                             {"target_id", layer},
                             {"args", {{"style", style_json(cases.back().second)}}}}})}})
            .response["result"]["revision"];
  const Json erase{{"op", "stroke.apply"},
                   {"target_id", layer},
                   {"args",
                    {{"tool", "eraser"},
                     {"color", {0, 0, 0}},
                     {"size", 300},
                     {"hardness", 1},
                     {"opacity", 1},
                     {"flow", 1},
                     {"clip", nullptr},
                     {"dabs", {shape.x, size * 0.5}}}}};
  std::vector<double> wall;
  std::vector<double> worker;
  for (int i = 0; i < iterations; ++i) {
    Bench::Result c = b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({erase}))}});
    ++rev;
    wall.push_back(c.wall_ms);
    worker.push_back(c.response["worker_ms"].get<double>());
    b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
    ++rev;
  }
  print("edit.commit 300 px eraser dab, all effects", wall, worker);
  return 0;
}

int resize_bench(Bench &b, int size, int iterations, const std::string &loop, double seconds) {
  const int half = size / 2;
  const int grown = size + size * 904 / 4096;
  Raster big = photo_raster(size, b.pool);
  Raster small = photo_raster(half, b.pool);
  std::vector<Raster> stack = five_layers(size, b.pool);
  std::vector<const Raster *> stack_ptrs = pointers(stack);
  const Rgba8 white{{255, 255, 255, 255}};
  if (!loop.empty()) {
    auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
    int n = 0;
    while (Clock::now() < end) {
      if (loop == "resize-down") {
        resample_layers({&big}, half, half, Resample::Bicubic, b.pool);
      } else if (loop == "resize-up") {
        resample_layers({&small}, size, size, Resample::Bicubic, b.pool);
      } else if (loop == "canvas") {
        int d = (grown - size) / 2;
        resize_canvas(stack_ptrs, grown, grown, d, d, &white, b.pool);
      } else {
        std::fprintf(stderr, "unknown loop %s\n", loop.c_str());
        return 2;
      }
      ++n;
    }
    std::printf("loop %s: %d iterations\n", loop.c_str(), n);
    return 0;
  }
  char name[128];
  const struct {
    Resample mode;
    const char *label;
  } modes[] = {{Resample::Bicubic, "bicubic"}, {Resample::Bilinear, "bilinear"}, {Resample::Nearest, "nearest"}};
  for (const auto &m : modes) {
    std::snprintf(name, sizeof(name), "resample %d->%d %s, 1 opaque layer", size, half, m.label);
    time_op(name, iterations, [&] { resample_layers({&big}, half, half, m.mode, b.pool); });
    std::snprintf(name, sizeof(name), "resample %d->%d %s, 1 opaque layer", half, size, m.label);
    time_op(name, iterations, [&] { resample_layers({&small}, size, size, m.mode, b.pool); });
  }
  const int wide = size * 1000 / 4096;
  std::snprintf(name, sizeof(name), "resample %d->%d bicubic (widened x%.2f)", size, wide,
                static_cast<double>(size) / wide);
  time_op(name, iterations, [&] { resample_layers({&big}, wide, wide, Resample::Bicubic, b.pool); });
  std::snprintf(name, sizeof(name), "resample 5 layers %d->%d bicubic", size, half);
  time_op(name, iterations, [&] { resample_layers(stack_ptrs, half, half, Resample::Bicubic, b.pool); });
  const int centre = anchor_offset(grown, size, 0.5);
  std::snprintf(name, sizeof(name), "canvas 5 layers %d->%d centre (d=%d)", size, grown, centre);
  time_op(name, iterations, [&] { resize_canvas(stack_ptrs, grown, grown, centre, centre, &white, b.pool); });
  std::snprintf(name, sizeof(name), "canvas 5 layers %d->%d top-left", size, grown);
  time_op(name, iterations, [&] { resize_canvas(stack_ptrs, grown, grown, 0, 0, &white, b.pool); });
  std::snprintf(name, sizeof(name), "canvas 5 layers %d->%d centre (d=%d)", size, size + 1024, 512);
  time_op(name, iterations, [&] { resize_canvas(stack_ptrs, size + 1024, size + 1024, 512, 512, &white, b.pool); });

  {
    std::vector<Raster> photos;
    for (int i = 0; i < 5; ++i) {
      photos.push_back(photo_raster(size, b.pool));
    }
    std::vector<const Raster *> ptrs = pointers(photos);
    std::snprintf(name, sizeof(name), "canvas 5 opaque photo layers %d->%d centre", size, grown);
    time_op(name, iterations, [&] { resize_canvas(ptrs, grown, grown, centre, centre, &white, b.pool); });
    std::snprintf(name, sizeof(name), "resample 5 opaque photo layers %d->%d bicubic", size, half);
    time_op(name, iterations, [&] { resample_layers(ptrs, half, half, Resample::Bicubic, b.pool); });
  }

  std::vector<std::uint8_t> photo = photo_like(size, size);
  std::vector<std::uint8_t> png =
      to_vector(encode_png(photo.data(), size, size, static_cast<std::size_t>(size) * 4, &b.pool));
  Json snap = b.call("document.open_png", {{"name", "resize"}}, png).response["result"];
  std::string doc = snap["document_id"];
  Json made =
      b.call("edit.commit",
             {{"document_id", doc},
              {"transaction",
               b.tx(0, {{{"op", "layer.create"}, {"args", {{"name", "Paint"}}}},
                        {{"op", "layer.create"}, {"args", {{"name", "Multiply"}, {"fill", {250, 200, 120, 160}}}}},
                        {{"op", "layer.create"}, {"args", {{"name", "Screen"}, {"fill", {20, 60, 140, 200}}}}},
                        {{"op", "layer.create"}, {"args", {{"name", "Overlay"}, {"fill", {128, 30, 220, 255}}}}}})}})
          .response["result"];
  std::uint64_t rev = made["revision"];
  std::vector<std::uint8_t> half_png =
      to_vector(encode_png(photo.data(), half, half, static_cast<std::size_t>(size) * 4, &b.pool));
  std::string single = b.call("document.open_png", {{"name", "one"}}, png).response["result"]["document_id"];
  std::string single_half = b.call("document.open_png", {{"name", "half"}}, half_png).response["result"]["document_id"];
  auto commit_loop = [&](const char *label, const std::string &d, std::uint64_t &r, const Json &op) {
    std::vector<double> wall;
    std::vector<double> worker;
    std::vector<double> undo;
    for (int i = 0; i < iterations; ++i) {
      Bench::Result c = b.call("edit.commit", {{"document_id", d}, {"transaction", b.tx(r, Json::array({op}))}});
      ++r;
      wall.push_back(c.wall_ms);
      worker.push_back(c.response["worker_ms"].get<double>());
      Bench::Result u = b.call("edit.undo", {{"document_id", d}, {"expected_revision", r}});
      ++r;
      undo.push_back(u.wall_ms);
    }
    print(label, wall, worker);
    print("  edit.undo of it", undo, undo);
  };
  auto canvas_op = [](int w, double a) {
    return Json{{"op", "canvas.resize"},
                {"target_id", ""},
                {"args", {{"width", w}, {"height", w}, {"anchor", {a, a}}, {"fill", {255, 255, 255, 255}}}}};
  };
  auto image_op = [](int w, const char *mode) {
    return Json{{"op", "image.resize"}, {"target_id", ""}, {"args", {{"width", w}, {"height", w}, {"resample", mode}}}};
  };
  commit_loop("edit.commit canvas.resize 5 layers centre", doc, rev, canvas_op(grown, 0.5));
  commit_loop("edit.commit canvas.resize 5 layers top-left", doc, rev, canvas_op(grown, 0.0));
  std::uint64_t r1 = 0;
  commit_loop("edit.commit image.resize 1 layer down bicubic", single, r1, image_op(half, "bicubic"));
  std::uint64_t r2 = 0;
  commit_loop("edit.commit image.resize 1 layer up bicubic", single_half, r2, image_op(size, "bicubic"));
  commit_loop("edit.commit image.resize 5 layers down bicubic", doc, rev, image_op(half, "bicubic"));
  return 0;
}

Affine rotate_about(double degrees, double scale, double cx, double cy) {
  const double r = degrees * 3.14159265358979323846 / 180.0;
  Affine m;
  m.a = std::cos(r) * scale;
  m.b = std::sin(r) * scale;
  m.c = -std::sin(r) * scale;
  m.d = std::cos(r) * scale;
  m.e = cx - (m.a * cx + m.c * cy);
  m.f = cy - (m.b * cx + m.d * cy);
  return m;
}

int journal_bench(Bench &b, int size, int iterations, std::uint64_t history_budget, int history_limit, double hold) {
  Json snap =
      b.call("document.create", {{"name", "journal"}, {"width", size}, {"height", size}, {"background", "white"}})
          .response["result"];
  const std::string doc = snap["document_id"];
  if (history_limit > 0) {
    b.call("history.configure", {{"limit", history_limit}});
  }
  if (history_budget > 0) {
    b.call("history.configure", {{"document_id", doc}, {"budget_bytes", history_budget}});
  }
  std::uint64_t rev = 0;
  Json made =
      b.call("edit.commit", {{"document_id", doc},
                             {"transaction", b.tx(rev, {{{"op", "layer.create"}, {"args", {{"name", "Paint"}}}}})}})
          .response["result"];
  rev = made["revision"];
  const std::string layer = made["snapshot"]["nodes"][1]["id"];
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> pos(0.0, size);
  auto file_mb = [&b, &doc](bool packs) { return static_cast<double>(chain_bytes(b, doc, packs)) / (1024.0 * 1024.0); };
  for (int i = 1; i <= iterations; ++i) {
    std::vector<double> dabs;
    double x = pos(rng);
    double y = pos(rng);
    for (int k = 0; k < 60; ++k) {
      x = std::clamp(x + pos(rng) / 40 - size / 80.0, 0.0, static_cast<double>(size));
      y = std::clamp(y + pos(rng) / 40 - size / 80.0, 0.0, static_cast<double>(size));
      dabs.push_back(x);
      dabs.push_back(y);
    }
    Json r =
        b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, {stroke_op(layer, dabs, i % 255)})}})
            .response["result"];
    rev = r["revision"];
    if (i % 100 == 0 || i == iterations) {
      auto t_list = Clock::now();
      const Json listed = b.call("history.list", {{"document_id", doc}}).response["result"];
      const double list_ms = ms_since(t_list);
      const Json &memory = listed["memory"];
      const double mib = 1024.0 * 1024.0;
      std::printf("journal %5d edits: wal %8.2f MiB, pack %8.2f MiB, history %4zu steps %8.2f MiB of %8.2f MiB "
                  "(history.list %.2f ms), footprint %8.2f MiB\n",
                  i, file_mb(false), file_mb(true), listed["entries"].size(),
                  memory["history_bytes"].get<double>() / mib, memory["budget_bytes"].get<double>() / mib, list_ms,
                  static_cast<double>(process_footprint()) / mib);
    }
  }
  if (hold > 0) {
    std::printf("holding pid %d for %.0f s\n", static_cast<int>(::getpid()), hold);
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long long>(hold * 1000)));
  }
  b.journal.close_all();
  Journal journal2{b.dir};
  AssetStore assets2{b.dir};
  Kernel kernel2{b.pool, journal2, assets2};
  Service service2{kernel2};
  Json req{{"protocol_version", "1.0"},
           {"request_id", "r1"},
           {"method", "document.recover"},
           {"payload", {{"journal_id", doc}}}};
  InFrame in;
  in.json = req.dump();
  in.received = Clock::now();
  auto t0 = Clock::now();
  OutFrame out = service2.handle(in);
  const double ms = ms_since(t0);
  Json rec = Json::parse(out.json);
  std::printf("recover: %.1f ms, ok %d, records %s, tiles %s\n", ms, rec["ok"].get<bool>() ? 1 : 0,
              rec["result"]["recovery"]["records"].dump().c_str(), rec["result"]["recovery"]["tiles"].dump().c_str());
  journal2.close_all();
  return 0;
}

int transform_bench(Bench &b, int size, int iterations, const std::string &loop, double seconds) {
  Raster photo = photo_raster(size, b.pool);
  const double c = size / 2.0;
  const Affine rot = rotate_about(15.0, 1.0, c, c);
  const Affine half{0.5, 0.0, 0.0, 0.5, c / 2.0, c / 2.0};
  if (!loop.empty()) {
    auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
    int n = 0;
    while (Clock::now() < end) {
      if (loop == "transform-rotate") {
        transform_raster(photo, rot, Resample::Bicubic, b.pool);
      } else if (loop == "transform-scale") {
        transform_raster(photo, half, Resample::Bicubic, b.pool);
      } else {
        std::fprintf(stderr, "unknown loop %s\n", loop.c_str());
        return 2;
      }
      ++n;
    }
    std::printf("loop %s: %d iterations\n", loop.c_str(), n);
    return 0;
  }
  char name[128];
  const struct {
    Resample mode;
    const char *label;
  } modes[] = {{Resample::Bicubic, "bicubic"}, {Resample::Bilinear, "bilinear"}, {Resample::Nearest, "nearest"}};
  for (const auto &m : modes) {
    std::snprintf(name, sizeof(name), "transform %d rotate 15 %s", size, m.label);
    time_op(name, iterations, [&] { transform_raster(photo, rot, m.mode, b.pool); });
    std::snprintf(name, sizeof(name), "transform %d scale 50%% %s", size, m.label);
    time_op(name, iterations, [&] { transform_raster(photo, half, m.mode, b.pool); });
  }
  std::snprintf(name, sizeof(name), "transform %d rotate 15 scale 30%% bicubic", size);
  time_op(name, iterations, [&] { transform_raster(photo, rotate_about(15.0, 0.3, c, c), Resample::Bicubic, b.pool); });
  std::snprintf(name, sizeof(name), "transform %d scale 200%% bicubic", size);
  time_op(name, iterations,
          [&] { transform_raster(photo, Affine{2.0, 0.0, 0.0, 2.0, -c, -c}, Resample::Bicubic, b.pool); });

  std::vector<std::uint8_t> px = photo_like(size, size);
  std::vector<std::uint8_t> png =
      to_vector(encode_png(px.data(), size, size, static_cast<std::size_t>(size) * 4, &b.pool));
  Json snap = b.call("document.open_png", {{"name", "transform"}}, png).response["result"];
  std::string doc = snap["document_id"];
  std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto commit_loop = [&](const char *label, const Affine &m) {
    Json op{{"op", "layer.transform"},
            {"target_id", layer},
            {"args", {{"matrix", {m.a, m.b, m.c, m.d, m.e, m.f}}, {"resample", "bicubic"}}}};
    std::vector<double> wall;
    std::vector<double> worker;
    std::vector<double> undo;
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r = b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({op}))}});
      ++rev;
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
      Bench::Result u = b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
      ++rev;
      undo.push_back(u.wall_ms);
    }
    print(label, wall, worker);
    print("  edit.undo of it", undo, undo);
  };
  commit_loop("edit.commit layer.transform rotate 15 bicubic", rot);
  commit_loop("edit.commit layer.transform scale 50% bicubic", half);
  return 0;
}

SelectionShape bench_ellipse() {
  SelectionShape e;
  e.kind = ShapeKind::Ellipse;
  e.x = 200.0;
  e.y = 150.0;
  e.w = 3600.0;
  e.h = 2700.0;
  return e;
}

SelectionPtr select_ellipse(double feather, ThreadPool &pool) {
  return apply_coverage(nullptr, rasterize_shape(bench_ellipse(), true, 4000, 3000, pool), feather, SelectMode::Replace,
                        pool);
}

FloodParams wand_params(int tolerance, bool contiguous) {
  FloodParams p;
  p.x = 960;
  p.y = 540;
  p.tolerance = tolerance;
  p.contiguous = contiguous;
  return p;
}

SelectionPtr wand(const Raster &layer, const FloodParams &p, ThreadPool &pool) {
  Coverage c{flood_select(layer, p, nullptr, pool), 255};
  return apply_coverage(nullptr, c, 0.0, SelectMode::Replace, pool);
}

int selection_bench(Bench &b, int iterations, const std::string &loop, double seconds) {
  std::vector<std::uint8_t> photo = photo_like(1920, 1080);
  Raster photo_layer(1920, 1080);
  write_pixels(photo_layer, 0, 0, photo.data(), 1920, 1080, 1920 * 4, b.pool);
  std::vector<std::uint8_t> grain = noisy(1920, 1080);
  Raster noisy_layer(1920, 1080);
  write_pixels(noisy_layer, 0, 0, grain.data(), 1920, 1080, 1920 * 4, b.pool);
  if (!loop.empty()) {
    auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
    int n = 0;
    while (Clock::now() < end) {
      if (loop == "select-feather") {
        select_ellipse(40.0, b.pool);
      } else if (loop == "select-wand") {
        wand(noisy_layer, wand_params(32, true), b.pool);
      } else {
        std::fprintf(stderr, "unknown loop %s\n", loop.c_str());
        return 2;
      }
      ++n;
    }
    std::printf("loop %s: %d iterations\n", loop.c_str(), n);
    return 0;
  }
  SelectionPtr sharp = select_ellipse(0.0, b.pool);
  SelectionPtr soft = select_ellipse(40.0, b.pool);
  std::printf("ellipse 3600x2700 in 4000x3000: bounds %d,%d %dx%d; feather 40 bounds %d,%d %dx%d\n", sharp->bounds().x,
              sharp->bounds().y, sharp->bounds().w, sharp->bounds().h, soft->bounds().x, soft->bounds().y,
              soft->bounds().w, soft->bounds().h);
  time_op("selection.set ellipse 4000x3000 antialias", iterations, [&] { select_ellipse(0.0, b.pool); });
  time_op("selection.set ellipse 4000x3000 feather 40", iterations, [&] { select_ellipse(40.0, b.pool); });
  time_op("selection.feather 40 of that ellipse", iterations, [&] { feather_selection(*sharp, 40.0, b.pool); });
  SelectionShape all;
  all.kind = ShapeKind::All;
  time_op("selection.set all 4000x3000 feather 40", iterations, [&] {
    apply_coverage(nullptr, rasterize_shape(all, true, 4000, 3000, b.pool), 40.0, SelectMode::Replace, b.pool);
  });
  for (int tol : {0, 32}) {
    char name[128];
    SelectionPtr s = wand(photo_layer, wand_params(tol, true), b.pool);
    std::printf("wand photo 1920x1080 tolerance %d contiguous: bounds %dx%d\n", tol, s->bounds().w, s->bounds().h);
    std::snprintf(name, sizeof(name), "selection.wand photo 1920x1080 tol %d contiguous", tol);
    time_op(name, iterations, [&] { wand(photo_layer, wand_params(tol, true), b.pool); });
    std::snprintf(name, sizeof(name), "selection.wand photo 1920x1080 tol %d global", tol);
    time_op(name, iterations, [&] { wand(photo_layer, wand_params(tol, false), b.pool); });
  }
  time_op("selection.wand noisy 1920x1080 tol 32 contiguous", iterations,
          [&] { wand(noisy_layer, wand_params(32, true), b.pool); });
  time_op("selection.wand noisy 1920x1080 tol 32 global", iterations,
          [&] { wand(noisy_layer, wand_params(32, false), b.pool); });

  Json created = b.call("document.create", {{"name", "select"}, {"width", 4000}, {"height", 3000}}).response["result"];
  std::string doc = created["document_id"];
  std::string bg = created["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto commit_loop = [&](const char *label, const std::string &document, std::uint64_t &revision, const Json &op) {
    std::vector<double> wall;
    std::vector<double> worker;
    std::vector<double> undo;
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r =
          b.call("edit.commit", {{"document_id", document}, {"transaction", b.tx(revision, Json::array({op}))}});
      ++revision;
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
      Bench::Result u = b.call("edit.undo", {{"document_id", document}, {"expected_revision", revision}});
      ++revision;
      undo.push_back(u.wall_ms);
    }
    print(label, wall, worker);
    print("  edit.undo of it", undo, undo);
  };
  Json ellipse_op{{"op", "selection.set"},
                  {"target_id", ""},
                  {"args",
                   {{"mode", "replace"},
                    {"shape", {{"kind", "ellipse"}, {"x", 200}, {"y", 150}, {"w", 3600}, {"h", 2700}}},
                    {"antialias", true},
                    {"feather", 40}}}};
  commit_loop("edit.commit selection.set ellipse feather 40", doc, rev, ellipse_op);
  b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({ellipse_op}))}});
  ++rev;
  std::vector<double> reads;
  std::vector<double> read_worker;
  for (int i = 0; i < iterations; ++i) {
    Bench::Result r = b.call("selection.read", {{"document_id", doc}});
    reads.push_back(r.wall_ms);
    read_worker.push_back(r.response["worker_ms"].get<double>());
  }
  print("selection.read whole feathered ellipse", reads, read_worker);
  Json stroke = stroke_op(bg, diagonal_dabs(2000, 3000), 120);
  commit_loop("edit.commit stroke.apply inside the selection", doc, rev, stroke);

  std::vector<std::uint8_t> png = to_vector(encode_png(photo.data(), 1920, 1080, 1920 * 4, &b.pool));
  Json opened = b.call("document.open_png", {{"name", "wand"}}, png).response["result"];
  std::string wdoc = opened["document_id"];
  std::uint64_t wrev = 0;
  Json wand_op{{"op", "selection.wand"},
               {"target_id", opened["nodes"][0]["id"]},
               {"args", {{"x", 960}, {"y", 540}, {"tolerance", 32}, {"contiguous", true}, {"mode", "replace"}}}};
  commit_loop("edit.commit selection.wand photo tol 32", wdoc, wrev, wand_op);
  return 0;
}

std::vector<std::uint8_t> quick_scene(int w, int h) {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  std::mt19937 rng(11);
  const double cx = w * 0.62;
  const double cy = h * 0.58;
  const double rad = h * 0.3;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const int noise = static_cast<int>(rng() % 13) - 6;
      const double fy = static_cast<double>(y) / h;
      int r = static_cast<int>(90 + 60 * fy);
      int g = static_cast<int>(140 + 50 * fy);
      int b = static_cast<int>(220 - 40 * fy);
      if ((x - cx) * (x - cx) + (y - cy) * (y - cy) < rad * rad) {
        r = 190;
        g = 120 + static_cast<int>(30 * std::sin(x * 0.01));
        b = 60;
      } else if (x > w / 10 && x < w / 10 + h / 8 && y > h / 10 && y < h / 10 + h / 8) {
        r = 40;
        g = 160;
        b = 70;
      }
      p[0] = static_cast<std::uint8_t>(std::clamp(r + noise, 0, 255));
      p[1] = static_cast<std::uint8_t>(std::clamp(g + noise, 0, 255));
      p[2] = static_cast<std::uint8_t>(std::clamp(b + noise, 0, 255));
      p[3] = 255;
    }
  }
  return px;
}

int quick_bench(Bench &b, int iterations, const std::string &loop, double seconds) {
  struct Case {
    const char *name;
    std::vector<double> dabs;
    double size;
  };
  for (const auto &dim : std::vector<std::pair<int, int>>{{3840, 2160}, {6000, 4000}}) {
    const int w = dim.first;
    const int h = dim.second;
    Raster layer(w, h);
    std::vector<std::uint8_t> px = quick_scene(w, h);
    write_pixels(layer, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
    std::vector<std::uint8_t>().swap(px);
    RgbaReader read = [&](const IRect &r, std::uint8_t *dst, std::size_t stride) {
      read_pixels(layer, r, dst, stride, b.pool);
    };
    const double cx = w * 0.62;
    const double cy = h * 0.58;
    std::vector<double> disc;
    for (int i = 0; i < 8; ++i) {
      disc.push_back(cx - h * 0.1 + i * h * 0.025);
      disc.push_back(cy + std::sin(i * 0.7) * h * 0.03);
    }
    std::vector<double> sky;
    for (int i = 0; i < 40; ++i) {
      sky.push_back(w * 0.05 + i * w * 0.02);
      sky.push_back(h * 0.05 + std::sin(i * 0.3) * h * 0.02);
    }
    const std::vector<Case> cases = {
        {"click 30 px in the background", {w * 0.4, h * 0.5}, 30.0},
        {"click 30 px on the small square", {w / 10.0 + h / 16.0, h / 10.0 + h / 16.0}, 30.0},
        {"drag 120 px inside the disc", disc, 120.0},
        {"drag 200 px across the sky (40 dabs)", sky, 200.0},
    };
    if (!loop.empty()) {
      const Case &c = loop == "quick-sky" ? cases[3] : cases[2];
      if (w != 6000) {
        continue;
      }
      auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
      int n = 0;
      while (Clock::now() < end) {
        QuickRegion region;
        quick_select(read, w, h, c.dabs, c.size, nullptr, QuickBias::None, b.pool, region);
        ++n;
      }
      std::printf("loop %s %dx%d: %d iterations\n", loop.c_str(), w, h, n);
      continue;
    }
    for (const Case &c : cases) {
      std::vector<double> wall;
      QuickRegion region;
      QuickStats st;
      for (int i = 0; i < iterations; ++i) {
        region = QuickRegion();
        st = QuickStats();
        auto t0 = Clock::now();
        quick_select(read, w, h, c.dabs, c.size, nullptr, QuickBias::None, b.pool, region, &st);
        wall.push_back(ms_since(t0));
      }
      std::size_t selected = 0;
      for (std::uint8_t v : region.cover) {
        selected += v >= 128 ? 1 : 0;
      }
      char name[160];
      std::snprintf(name, sizeof(name), "%dx%d %s", w, h, c.name);
      print(name, wall, wall);
      std::printf("  window %dx%d step %d, %d window sizes, %zu graph nodes, %zu px selected; last run: read %.1f cut %.1f "
                  "upsample %.1f ms\n",
                  region.rect.w, region.rect.h, region.step, region.windows, region.nodes, selected, st.read_ms,
                  st.cut_ms, st.upsample_ms);
    }
    std::vector<double> tiles;
    for (int k = 0; k < 64; ++k) {
      const IRect area = intersect(IRect{(k * 7 % 15) * 256, (k * 5 % 9) * 256, 256, 256}, IRect{0, 0, w, h});
      const IRect source = edge_source_rect(area, IRect{0, 0, w, h});
      auto t0 = Clock::now();
      std::vector<std::uint8_t> rgba(static_cast<std::size_t>(source.w) * source.h * 4);
      read(source, rgba.data(), static_cast<std::size_t>(source.w) * 4);
      std::vector<std::uint8_t> out(static_cast<std::size_t>(area.w) * area.h * 4);
      edge_features(rgba.data(), source, area, out.data(), b.pool);
      tiles.push_back(ms_since(t0));
    }
    char tile_name[160];
    std::snprintf(tile_name, sizeof(tile_name), "%dx%d edges.read one 256x256 tile (read + edge map)", w, h);
    print(tile_name, tiles, tiles);
    SelectionShape band_shape;
    band_shape.kind = ShapeKind::Rect;
    band_shape.x = w * 0.3;
    band_shape.y = h * 0.05;
    band_shape.w = 240.0;
    band_shape.h = h * 0.6;
    SelectionPtr band = apply_coverage(nullptr, rasterize_shape(band_shape, false, w, h, b.pool), 0.0,
                                       SelectMode::Replace, b.pool);
    std::vector<double> across;
    for (int i = 0; i <= 12; ++i) {
      across.push_back(w * 0.3 - 80.0 + i * 33.0);
      across.push_back(h * 0.3);
    }
    for (const QuickBias bias : {QuickBias::Subtract, QuickBias::Add}) {
      std::vector<double> wall;
      QuickRegion region;
      QuickStats st;
      for (int i = 0; i < iterations; ++i) {
        region = QuickRegion();
        st = QuickStats();
        auto t0 = Clock::now();
        quick_select(read, w, h, across, 150.0, band.get(), bias, b.pool, region, &st);
        wall.push_back(ms_since(t0));
      }
      char name[160];
      std::snprintf(name, sizeof(name), "%dx%d %s 150 px across a 240 px band", w, h,
                    bias == QuickBias::Subtract ? "subtract" : "add");
      print(name, wall, wall);
      std::printf("  window %dx%d, %d window sizes, %zu graph nodes; last run: read %.1f cut %.1f upsample %.1f ms\n",
                  region.rect.w, region.rect.h, region.windows, region.nodes, st.read_ms, st.cut_ms, st.upsample_ms);
    }
    std::vector<double> updates;
    for (std::size_t k = 2; k <= sky.size(); k += 8) {
      std::vector<double> prefix(sky.begin(), sky.begin() + static_cast<std::ptrdiff_t>(k));
      QuickRegion region;
      auto t0 = Clock::now();
      quick_select(read, w, h, prefix, 200.0, nullptr, QuickBias::None, b.pool, region);
      updates.push_back(ms_since(t0));
    }
    char name[160];
    std::snprintf(name, sizeof(name), "%dx%d sky stroke updates (2..40 dabs)", w, h);
    print(name, updates, updates);
  }
  return 0;
}

std::vector<std::uint8_t> object_scene(int w, int h) {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  const double cx = w * 0.5;
  const double cy = h * 0.55;
  const double rx = h * 0.22;
  const double ry = h * 0.28;
  std::vector<std::uint8_t> noise(4096);
  std::mt19937 rng(23);
  for (std::uint8_t &v : noise) {
    v = static_cast<std::uint8_t>(rng() % 41);
  }
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const int n = noise[static_cast<std::size_t>((x * 7 + y * 13) & 4095)] - 20;
      const double a = std::atan2(y - cy, x - cx);
      const double r = 1.0 + 0.18 * std::sin(3.0 * a) + 0.08 * std::cos(5.0 * a);
      const double dx = (x - cx) / rx;
      const double dy = (y - cy) / ry;
      int c[3];
      if (dx * dx + dy * dy <= r * r) {
        const bool alt = (x / 9 + y / 13) % 3 == 0;
        c[0] = alt ? 170 : 205;
        c[1] = alt ? 55 : 80;
        c[2] = alt ? 95 : 60;
      } else {
        const bool stripe = ((x + 2 * y) / 23) % 2 == 0;
        const bool leaf = ((x / 41) * 7 + (y / 37) * 3) % 5 == 0;
        c[0] = leaf ? 70 : stripe ? 150 : 120;
        c[1] = leaf ? 120 : stripe ? 160 : 135;
        c[2] = leaf ? 60 : stripe ? 120 : 150;
      }
      for (int k = 0; k < 3; ++k) {
        p[k] = static_cast<std::uint8_t>(std::clamp(c[k] + n, 0, 255));
      }
      p[3] = 255;
    }
  }
  return px;
}

void dump_selection(const RgbaReader &read, int w, int h, const SegmentResult &out, const std::string &path) {
  const int k = std::max(1, std::max(w, h) / 1500);
  const int dw = w / k;
  const int dh = h / k;
  std::vector<std::uint8_t> img(static_cast<std::size_t>(dw) * dh * 4);
  std::vector<std::uint8_t> row(static_cast<std::size_t>(w) * 4);
  for (int y = 0; y < dh; ++y) {
    read(IRect{0, y * k, w, 1}, row.data(), row.size());
    const int sy = y * k - out.rect.y;
    for (int x = 0; x < dw; ++x) {
      const int sx = x * k - out.rect.x;
      const bool in = sx >= 0 && sy >= 0 && sx < out.rect.w && sy < out.rect.h &&
                      out.cover[static_cast<std::size_t>(sy) * out.rect.w + sx] >= 128;
      const std::uint8_t *p = row.data() + static_cast<std::size_t>(x) * k * 4;
      std::uint8_t *o = img.data() + (static_cast<std::size_t>(y) * dw + x) * 4;
      o[0] = in ? p[0] : static_cast<std::uint8_t>(p[0] / 4);
      o[1] = in ? p[1] : static_cast<std::uint8_t>(p[1] / 4);
      o[2] = in ? p[2] : static_cast<std::uint8_t>(p[2] / 4 + 96);
      o[3] = 255;
    }
  }
  const ByteBuffer png = encode_png(img.data(), dw, dh, static_cast<std::size_t>(dw) * 4, nullptr);
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
}

int object_bench(Bench &b, int iterations, const std::string &loop, double seconds, const std::string &image,
                 const std::vector<int> &image_box, const std::string &dump) {
  Image photo;
  if (!image.empty()) {
    std::ifstream in(image, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    if (!decode_png(bytes.data(), bytes.size(), photo, error)) {
      std::fprintf(stderr, "cannot read %s: %s\n", image.c_str(), error.c_str());
      return 1;
    }
  }
  const std::vector<std::pair<int, int>> dims =
      image.empty() ? std::vector<std::pair<int, int>>{{3840, 2160}, {6000, 4000}}
                    : std::vector<std::pair<int, int>>{{photo.width, photo.height}};
  for (const auto &dim : dims) {
    const int w = dim.first;
    const int h = dim.second;
    if (!loop.empty() && image.empty() && w != 6000) {
      continue;
    }
    Raster layer(w, h);
    std::vector<std::uint8_t> px = image.empty() ? object_scene(w, h) : std::move(photo.rgba);
    write_pixels(layer, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
    std::vector<std::uint8_t>().swap(px);
    RgbaReader read = [&](const IRect &r, std::uint8_t *dst, std::size_t stride) {
      read_pixels(layer, r, dst, stride, b.pool);
    };
    ObjectSeed box;
    box.box = {static_cast<int>(w * 0.5 - h * 0.3), static_cast<int>(h * 0.55 - h * 0.36), static_cast<int>(h * 0.6),
               static_cast<int>(h * 0.72)};
    if (image_box.size() == 4) {
      box.box = {image_box[0], image_box[1], image_box[2], image_box[3]};
    }
    ObjectSeed lasso;
    for (int k = 0; k < 16; ++k) {
      const double a = k * 3.14159265358979 / 8.0;
      lasso.polygon.push_back(w * 0.5 + h * 0.3 * std::cos(a));
      lasso.polygon.push_back(h * 0.55 + h * 0.36 * std::sin(a));
    }
    lasso.box = {static_cast<int>(w * 0.5 - h * 0.3), static_cast<int>(h * 0.55 - h * 0.36), static_cast<int>(h * 0.6) + 1,
                 static_cast<int>(h * 0.72) + 1};
    struct Case {
      const char *name;
      std::function<bool(SegmentResult &, SegmentStats &)> run;
    };
    const std::vector<Case> cases = {
        {"object box around the blob",
         [&](SegmentResult &out, SegmentStats &st) { return object_select(read, w, h, box, false, b.pool, out, &st); }},
        {"object lasso around the blob",
         [&](SegmentResult &out, SegmentStats &st) { return object_select(read, w, h, lasso, false, b.pool, out, &st); }},
        {"select subject",
         [&](SegmentResult &out, SegmentStats &st) {
           return subject_select(read, w, h, SubjectBackend::Classic, nullptr, false, b.pool, out, &st);
         }},
    };
    if (!loop.empty()) {
      const Case &c = loop == "subject" ? cases[2] : cases[0];
      auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
      int n = 0;
      while (Clock::now() < end) {
        SegmentResult out;
        SegmentStats st;
        c.run(out, st);
        ++n;
      }
      std::printf("loop %s %dx%d: %d iterations\n", loop.c_str(), w, h, n);
      continue;
    }
    for (const Case &c : cases) {
      std::vector<double> wall;
      SegmentResult out;
      SegmentStats st;
      for (int i = 0; i < iterations; ++i) {
        out = SegmentResult();
        st = SegmentStats();
        auto t0 = Clock::now();
        c.run(out, st);
        wall.push_back(ms_since(t0));
      }
      std::size_t selected = 0;
      for (std::uint8_t v : out.cover) {
        selected += v >= 128 ? 1 : 0;
      }
      char name[160];
      std::snprintf(name, sizeof(name), "%dx%d %s", w, h, c.name);
      print(name, wall, wall);
      if (!dump.empty()) {
        const std::string path = dump + "-" + std::to_string(w) + "-" + std::to_string(&c - cases.data()) + ".png";
        dump_selection(read, w, h, out, path);
      }
      if (!dump.empty()) {
        const std::string path = dump + "-" + std::to_string(w) + "-" + std::to_string(&c - cases.data()) + ".png";
        dump_selection(read, w, h, out, path);
      }
      std::printf("  window %dx%d step %d, %d iterations, %zu coarse nodes, %zu band nodes in %zu tiles, %zu px "
                  "selected; last run: read %.1f model %.1f cut %.1f refine %.1f (tiles %.1f, band cut %.1f in %zu "
                  "pieces) ms\n",
                  out.rect.w, out.rect.h, st.step, st.iterations, st.nodes, st.band_nodes, st.band_tiles, selected,
                  st.read_ms, st.model_ms, st.cut_ms, st.refine_ms, st.tile_ms, st.band_cut_ms, st.band_pieces);
    }
  }
  return 0;
}

struct PipeWorker {
  PipeWorker(const std::string &path, const std::string &data_dir) : process(path, {"--data-dir", data_dir}) {}

  test_support::WorkerProcess process;
  int counter = 0;

  Json call(const std::string &method, const Json &payload, const std::vector<std::uint8_t> &bin, double &round_ms,
            double &worker_ms, std::size_t &bin_size) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "p" + std::to_string(++counter)},
             {"method", method},
             {"payload", payload}};
    auto t0 = Clock::now();
    write_frame(process.to(), req.dump(), bin.data(), bin.size());
    InFrame in;
    if (read_frame(process.from(), in, kMaxJsonBytes, kMaxBinBytes) != ReadStatus::Ok) {
      throw std::runtime_error("pipe read failed");
    }
    round_ms = ms_since(t0);
    Json r = Json::parse(in.json);
    worker_ms = r.value("worker_ms", 0.0);
    bin_size = in.binary.size();
    if (!r["ok"].get<bool>()) {
      throw std::runtime_error("pipe call " + method + " failed: " + in.json);
    }
    return r["result"];
  }

  int stop() { return process.wait(); }
};

void pipe_bench(const std::string &worker, int size, int iterations, const std::vector<double> &dabs) {
  const test_support::TempDir temp("editor-bench");
  PipeWorker w(worker, temp.path());
  double round = 0;
  double inside = 0;
  std::size_t bytes = 0;
  Json snap =
      w.call("document.create", {{"width", size}, {"height", size}, {"background", "white"}}, {}, round, inside, bytes);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  std::vector<double> rw;
  std::vector<double> ww;
  for (int i = 0; i < iterations; ++i) {
    Json tx{{"transaction_id", "p-" + std::to_string(rev)},
            {"expected_revision", rev},
            {"origin", "human"},
            {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
            {"operations", Json::array({stroke_op(bg, dabs, (i * 20) % 200)})}};
    w.call("edit.commit", {{"document_id", doc}, {"transaction", tx}}, {}, round, inside, bytes);
    ++rev;
    rw.push_back(round);
    ww.push_back(inside);
  }
  print("pipe: edit.commit stroke 2000 dabs", rw, ww);
  rw.clear();
  ww.clear();
  for (int i = 0; i < iterations; ++i) {
    w.call("layer.read",
           {{"document_id", doc}, {"layer_id", bg}, {"rect", {{"x", 0}, {"y", 0}, {"w", size}, {"h", size}}}}, {},
           round, inside, bytes);
    rw.push_back(round);
    ww.push_back(inside);
  }
  print("pipe: layer.read full layer (64 MiB at 4096)", rw, ww);
  rw.clear();
  ww.clear();
  for (int i = 0; i < iterations; ++i) {
    w.call("layer.read",
           {{"document_id", doc}, {"layer_id", bg}, {"rect", {{"x", 0}, {"y", 0}, {"w", 256}, {"h", 256}}}}, {}, round,
           inside, bytes);
    rw.push_back(round);
    ww.push_back(inside);
  }
  print("pipe: layer.read 256x256", rw, ww);
  std::printf("pipe worker exit code %d\n", w.stop());
}

struct AsyncWorker {
  AsyncWorker(const std::string &path, const std::string &data_dir, const std::vector<std::string> &extra)
      : process(path, args(data_dir, extra)), reader([this] { read_loop(); }) {}
  ~AsyncWorker() {
    process.close_input();
    reader.join();
  }

  static std::vector<std::string> args(const std::string &data_dir, const std::vector<std::string> &extra) {
    std::vector<std::string> all{"--data-dir", data_dir};
    all.insert(all.end(), extra.begin(), extra.end());
    return all;
  }

  struct Arrival {
    Json response;
    Clock::time_point at;
  };

  test_support::WorkerProcess process;
  std::mutex mutex;
  std::condition_variable arrived;
  std::map<std::string, Arrival> replies;
  int counter = 0;
  std::thread reader;

  void read_loop() {
    for (;;) {
      InFrame in;
      if (read_frame(process.from(), in, kMaxJsonBytes, kMaxBinBytes) != ReadStatus::Ok) {
        return;
      }
      const Clock::time_point at = Clock::now();
      Json r = Json::parse(in.json);
      std::lock_guard<std::mutex> lock(mutex);
      if (!r["request_id"].is_string()) {
        std::fprintf(stderr, "reply without request_id: %s\n", in.json.c_str());
        continue;
      }
      const std::string id = r["request_id"].get<std::string>();
      replies[id] = Arrival{std::move(r), at};
      arrived.notify_all();
    }
  }

  std::string send(const std::string &method, const Json &payload) {
    const std::string id = "j" + std::to_string(++counter);
    Json req{{"protocol_version", "1.0"}, {"request_id", id}, {"method", method}, {"payload", payload}};
    write_frame(process.to(), req.dump(), nullptr, 0);
    return id;
  }

  bool has(const std::string &id) {
    std::lock_guard<std::mutex> lock(mutex);
    return replies.count(id) != 0;
  }

  Arrival wait(const std::string &id) {
    std::unique_lock<std::mutex> lock(mutex);
    arrived.wait(lock, [&] { return replies.count(id) != 0; });
    return replies[id];
  }

  Json call(const std::string &method, const Json &payload) {
    Json r = wait(send(method, payload)).response;
    if (!r["ok"].get<bool>()) {
      throw std::runtime_error(method + " failed: " + r.dump());
    }
    return r["result"];
  }
};

double percentile(std::vector<double> v, double p) {
  if (v.empty()) {
    return 0;
  }
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, static_cast<std::size_t>(p * static_cast<double>(v.size() - 1) + 0.5))];
}

int jobs_bench(const std::string &worker, int rounds, const std::vector<std::string> &extra) {
  const test_support::TempDir temp("editor-bench");
  AsyncWorker w(worker, temp.path(), extra);
  const int width = 2048;
  const int height = 1536;
  Json snap = w.call("document.create", {{"width", width}, {"height", height}, {"background", "white"}});
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto tx = [&](const std::string &id, const Json &args) {
    return Json{{"document_id", doc},
                {"transaction",
                 {{"transaction_id", id},
                  {"expected_revision", rev},
                  {"origin", "human"},
                  {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
                  {"operations", Json::array({{{"op", "filter.apply"}, {"target_id", layer}, {"args", args}}})}}}};
  };
  const Json noise{{"kind", "add_noise"}, {"amount", 0.4}, {"distribution", "uniform"}, {"seed", 7}};
  const Json radial{{"kind", "radial_blur"}, {"amount", 100}, {"method", "zoom"}, {"quality", "best"}};
  rev = w.call("edit.commit", tx("noise", noise))["revision"].get<std::uint64_t>();
  std::printf("editor-bench jobs: %s, %d x %d, radial blur zoom best, layer.read + composite.read every 16 ms\n",
              worker.c_str(), width, height);
  std::vector<double> rtt;
  std::vector<double> crtt;
  std::vector<double> filter_ms;
  std::vector<double> quiet_ms;
  int k = 0;
  for (int round = 0; round < rounds; ++round) {
    const Json quiet = w.wait(w.send("edit.commit", tx("quiet-" + std::to_string(round), radial))).response;
    quiet_ms.push_back(quiet["worker_ms"].get<double>());
    rev = quiet["result"]["revision"].get<std::uint64_t>();
    const std::string job = w.send("edit.commit", tx("long-" + std::to_string(round), radial));
    std::vector<std::pair<std::string, Clock::time_point>> reads;
    std::vector<std::pair<std::string, Clock::time_point>> composites;
    while (!w.has(job)) {
      const int tx0 = (k % 8) * 256;
      const int ty0 = ((k / 8) % 6) * 256;
      ++k;
      const Clock::time_point sent = Clock::now();
      reads.emplace_back(w.send("layer.read", {{"document_id", doc},
                                               {"layer_id", layer},
                                               {"rect", {{"x", tx0}, {"y", ty0}, {"w", 256}, {"h", 256}}}}),
                         sent);
      composites.emplace_back(
          w.send("composite.read", {{"document_id", doc},
                                    {"level", 2},
                                    {"rect", {{"x", (k % 2) * 256}, {"y", 0}, {"w", 256}, {"h", 256}}}}),
          sent);
      std::this_thread::sleep_until(sent + std::chrono::milliseconds(16));
    }
    const Json done = w.wait(job).response;
    filter_ms.push_back(done["worker_ms"].get<double>());
    rev = done["result"]["revision"].get<std::uint64_t>();
    for (const auto &[id, sent] : reads) {
      rtt.push_back(std::chrono::duration<double, std::milli>(w.wait(id).at - sent).count());
    }
    for (const auto &[id, sent] : composites) {
      crtt.push_back(std::chrono::duration<double, std::milli>(w.wait(id).at - sent).count());
    }
  }
  std::printf("  layer.read round trip during the filter: p50 %.2f ms  p95 %.2f ms  max %.2f ms  n=%zu\n",
              percentile(rtt, 0.5), percentile(rtt, 0.95), percentile(rtt, 1.0), rtt.size());
  std::printf("  composite.read level 2 256x256 round trip:  p50 %.2f ms  p95 %.2f ms  max %.2f ms  n=%zu\n",
              percentile(crtt, 0.5), percentile(crtt, 0.95), percentile(crtt, 1.0), crtt.size());
  std::printf("  filter worker_ms alone: median %.1f   with reads: median %.1f\n", percentile(quiet_ms, 0.5),
              percentile(filter_ms, 0.5));
  std::vector<double> to_job;
  std::vector<double> to_ack;
  std::vector<std::string> codes;
  for (int round = 0; round < rounds; ++round) {
    const std::string id = "cancel-" + std::to_string(round);
    const std::string job = w.send("edit.commit", tx(id, radial));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const Clock::time_point sent = Clock::now();
    const std::string ack = w.send("job.cancel", {{"transaction_id", id}});
    const AsyncWorker::Arrival done = w.wait(job);
    to_job.push_back(std::chrono::duration<double, std::milli>(done.at - sent).count());
    to_ack.push_back(std::chrono::duration<double, std::milli>(w.wait(ack).at - sent).count());
    if (done.response["ok"].get<bool>()) {
      codes.push_back("ok");
      rev = done.response["result"]["revision"].get<std::uint64_t>();
    } else {
      codes.push_back(done.response["error"]["code"].get<std::string>());
    }
  }
  std::printf("  cancel 150 ms in: job reply after p50 %.2f ms (max %.2f), cancel reply after p50 %.2f ms, job ended",
              percentile(to_job, 0.5), percentile(to_job, 1.0), percentile(to_ack, 0.5));
  for (const std::string &c : codes) {
    std::printf(" %s", c.c_str());
  }
  std::printf("\n");
  return 0;
}

}

struct AdjustCase {
  const char *name;
  AdjustParams params;
};

std::vector<AdjustCase> adjust_cases() {
  std::vector<AdjustCase> out;
  AdjustParams p;
  p.kind = AdjustKind::Invert;
  out.push_back({"invert", p});
  p.kind = AdjustKind::Desaturate;
  out.push_back({"desaturate", p});
  p.kind = AdjustKind::Threshold;
  p.level = 128;
  out.push_back({"threshold 128", p});
  p = AdjustParams{};
  p.kind = AdjustKind::Levels;
  p.in_black = 30;
  p.in_white = 220;
  p.gamma = 1.7f;
  p.out_black = 10;
  p.out_white = 240;
  out.push_back({"levels 30/220 gamma 1.7 out 10/240", p});
  p = AdjustParams{};
  p.kind = AdjustKind::HueSaturation;
  p.hue = 73;
  p.saturation = 40;
  p.lightness = -20;
  out.push_back({"hue_saturation 73/40/-20", p});
  p = AdjustParams{};
  p.kind = AdjustKind::Curves;
  for (int i = 0; i < 256; ++i) {
    p.lut[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((i * i) / 255);
  }
  out.push_back({"curves (v*v/255)", p});
  p = AdjustParams{};
  p.kind = AdjustKind::BrightnessContrast;
  p.brightness = 40;
  p.contrast = 60;
  out.push_back({"brightness_contrast 40/60", p});
  p = AdjustParams{};
  p.kind = AdjustKind::Posterize;
  p.posterize = 4;
  out.push_back({"posterize 4", p});
  return out;
}

struct FilterCase {
  const char *name;
  FilterParams params;
};

std::vector<FilterCase> filter_cases() {
  std::vector<FilterCase> out;
  out.push_back({"gaussian_blur r8", FilterParams(FilterKind::GaussianBlur, RadiusParams{8.0})});
  out.push_back({"unsharp_mask r3", FilterParams(FilterKind::UnsharpMask, UnsharpMaskParams{3.0, 1.0, 0})});
  out.push_back({"add_noise", FilterParams(FilterKind::AddNoise, AddNoiseParams{0.25, false, false, 7})});
  out.push_back({"box_blur r10", FilterParams(FilterKind::BoxBlur, RadiusParams{10.0})});
  out.push_back({"motion_blur 30deg d20", FilterParams(FilterKind::MotionBlur, MotionBlurParams{30.0, 20})});
  out.push_back({"high_pass r10", FilterParams(FilterKind::HighPass, RadiusParams{10.0})});
  out.push_back({"minimum r3", FilterParams(FilterKind::Minimum, RadiusParams{3.0})});
  out.push_back({"emboss", FilterParams(FilterKind::Emboss, EmbossParams{135.0, 3, 1.0})});
  out.push_back({"find_edges", FilterParams(FilterKind::FindEdges, {})});
  out.push_back({"twirl 90deg", FilterParams(FilterKind::Twirl, DistortParams{IRect{}, 90.0})});
  out.push_back({"clouds", FilterParams(FilterKind::Clouds, CloudsParams{1, {0, 0, 0}, {255, 255, 255}})});
  out.push_back({"radial_blur spin 10 good",
                 FilterParams(FilterKind::RadialBlur, RadialBlurParams{10.0, false, 1, 0.5, 0.5})});
  out.push_back({"radial_blur zoom 60 best",
                 FilterParams(FilterKind::RadialBlur, RadialBlurParams{60.0, true, 2, 0.3, 0.35})});
  out.push_back({"mosaic 16", FilterParams(FilterKind::Mosaic, MosaicParams{16})});
  out.push_back({"facet", FilterParams(FilterKind::Facet, {})});
  out.push_back({"lens_blur r15 hex",
                 FilterParams(FilterKind::LensBlur, LensBlurParams{15, 6, 0, 0, 30, 200, 0, 0, false, 0, nullptr})});
  out.push_back({"lens_blur r100 hex",
                 FilterParams(FilterKind::LensBlur, LensBlurParams{100, 6, 0, 0, 30, 200, 0, 0, false, 0, nullptr})});
  out.push_back({"gallery crosshatch 50",
                 FilterParams(FilterKind::Crosshatch, GalleryParams{gallery::Crosshatch{50.0, 20.0, 3.0}})});
  out.push_back(
      {"gallery dry_brush 10", FilterParams(FilterKind::DryBrush, GalleryParams{gallery::DryBrush{10.0, 10.0, 3.0}})});
  out.push_back({"gallery watercolor 1",
                 FilterParams(FilterKind::Watercolor, GalleryParams{gallery::Watercolor{1.0, 10.0, 3.0}})});
  out.push_back({"gallery graphic_pen 15",
                 FilterParams(FilterKind::GraphicPen, GalleryParams{gallery::GraphicPen{15.0, 50.0, 0.0}})});
  out.push_back({"gallery spatter 25", FilterParams(FilterKind::Spatter, GalleryParams{gallery::Spatter{25.0, 15.0}})});
  out.push_back({"gallery stained_glass 2",
                 FilterParams(FilterKind::StainedGlass, GalleryParams{gallery::StainedGlass{2.0, 20.0, 10.0}})});
  out.push_back(
      {"gallery neon_glow 24", FilterParams(FilterKind::NeonGlow, GalleryParams{gallery::NeonGlow{24.0, 50.0}})});
  out.push_back({"glass 5 3 100", FilterParams(FilterKind::Glass, GalleryParams{gallery::Glass{5.0, 3.0, 100.0}})});
  out.push_back(
      {"ocean_ripple 9 9", FilterParams(FilterKind::OceanRipple, GalleryParams{gallery::OceanRipple{9.0, 9.0}})});
  out.push_back({"diffuse_glow 6 10 15",
                 FilterParams(FilterKind::DiffuseGlow, GalleryParams{gallery::DiffuseGlow{6.0, 10.0, 15.0}})});
  out.push_back({"smart_blur r10 t25 high", FilterParams(FilterKind::SmartBlur, SmartBlurParams{10.0, 25.0, 2, 0})});
  out.push_back({"smart_blur r10 t25 low", FilterParams(FilterKind::SmartBlur, SmartBlurParams{10.0, 25.0, 0, 0})});
  out.push_back({"surface_blur r10 t25", FilterParams(FilterKind::SurfaceBlur, SurfaceBlurParams{10.0, 25})});
  out.push_back({"fragment", FilterParams(FilterKind::Fragment, {})});
  out.push_back({"mezzotint long strokes", FilterParams(FilterKind::Mezzotint, MezzotintParams{9, 0})});
  out.push_back({"crystallize 20", FilterParams(FilterKind::Crystallize, CrystallizeParams{20, {255, 255, 255}})});
  out.push_back({"sharpen", FilterParams(FilterKind::Sharpen, {})});
  out.push_back({"median r3", FilterParams(FilterKind::Median, MedianParams{3.0, 0})});
  out.push_back({"diffuse", FilterParams(FilterKind::Diffuse, {})});
  out.push_back({"offset wrap", FilterParams(FilterKind::Offset, OffsetParams{100, 50, 2})});
  out.push_back({"trace_contour 128", FilterParams(FilterKind::TraceContour, TraceContourParams{128, false})});
  out.push_back({"tiles", FilterParams(FilterKind::Tiles, TilesParams{100, 0.1, {255, 255, 255}})});
  CustomParams identity;
  identity.kernel[12] = 1;
  out.push_back({"custom identity", FilterParams(FilterKind::Custom, identity)});
  out.push_back({"fibers", FilterParams(FilterKind::Fibers, FibersParams{16, 4, 0, {0, 0, 0}, {255, 255, 255}})});
  out.push_back({"average", FilterParams(FilterKind::Average, {})});
  out.push_back({"hsb_hsl", FilterParams(FilterKind::HsbHsl, HsbHslParams{false})});
  return out;
}

std::vector<std::uint8_t> textured_like(int w, int h) {
  std::vector<std::uint8_t> px = photo_like(w, h);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * w + x) * 4;
      const double t = 28.0 * std::sin((x + 0.6 * y) * 0.26) + 12.0 * std::sin(y * 0.11 - x * 0.05);
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(std::clamp(static_cast<int>(p[c] * 0.7 + 30 + t), 0, 255));
      }
    }
  }
  return px;
}

struct RemoveCase {
  int w = 3840;
  int h = 2160;
  int cx = 1900;
  int cy = 1000;
  int object = 140;
  int hole = 152;
};

double hole_error(const Raster &r, const std::vector<std::uint8_t> &truth, const RemoveCase &c, double inner,
                  double outer) {
  double sum = 0;
  long n = 0;
  for (int y = c.cy - c.hole; y <= c.cy + c.hole; ++y) {
    for (int x = c.cx - c.hole; x <= c.cx + c.hole; ++x) {
      const double d = std::hypot(x - c.cx + 0.5, y - c.cy + 0.5);
      if (d < inner || d >= outer) {
        continue;
      }
      const std::uint8_t *a = r.pixel(x, y);
      const std::uint8_t *t = truth.data() + (static_cast<std::size_t>(y) * c.w + x) * 4;
      for (int k = 0; k < 3; ++k) {
        sum += std::abs(a[k] - t[k]);
      }
      n += 3;
    }
  }
  return n ? sum / static_cast<double>(n) : 0.0;
}

struct HoleContrast {
  double detail = 0;
  double sd = 0;
};

HoleContrast hole_contrast(const std::vector<std::uint8_t> &px, const RemoveCase &c) {
  constexpr int kWindow = 3;
  double detail = 0;
  double sum = 0;
  double sq = 0;
  long n = 0;
  for (int y = c.cy - c.hole; y <= c.cy + c.hole; ++y) {
    for (int x = c.cx - c.hole; x <= c.cx + c.hole; ++x) {
      if (std::hypot(x - c.cx + 0.5, y - c.cy + 0.5) >= c.hole - kWindow) {
        continue;
      }
      for (int k = 0; k < 3; ++k) {
        double local = 0;
        for (int dy = -kWindow; dy <= kWindow; ++dy) {
          for (int dx = -kWindow; dx <= kWindow; ++dx) {
            local += px[(static_cast<std::size_t>(y + dy) * c.w + x + dx) * 4 + k];
          }
        }
        local /= (2 * kWindow + 1) * (2 * kWindow + 1);
        const double v = px[(static_cast<std::size_t>(y) * c.w + x) * 4 + k];
        detail += std::abs(v - local);
        sum += v;
        sq += v * v;
        ++n;
      }
    }
  }
  const double mean = sum / static_cast<double>(n);
  return {detail / static_cast<double>(n), std::sqrt(std::max(0.0, sq / static_cast<double>(n) - mean * mean))};
}

double lowpass_error(const Raster &r, const std::vector<std::uint8_t> &truth, const RemoveCase &c) {
  double worst = 0;
  for (int y = c.cy - c.hole; y <= c.cy + c.hole; y += 8) {
    for (int x = c.cx - c.hole; x <= c.cx + c.hole; x += 8) {
      if (std::hypot(x - c.cx, y - c.cy) > c.hole - 12) {
        continue;
      }
      double a[3] = {0, 0, 0};
      double t[3] = {0, 0, 0};
      for (int yy = y - 12; yy <= y + 12; ++yy) {
        for (int xx = x - 12; xx <= x + 12; ++xx) {
          const std::uint8_t *p = r.pixel(xx, yy);
          const std::uint8_t *q = truth.data() + (static_cast<std::size_t>(yy) * c.w + xx) * 4;
          for (int k = 0; k < 3; ++k) {
            a[k] += p[k];
            t[k] += q[k];
          }
        }
      }
      for (int k = 0; k < 3; ++k) {
        worst = std::max(worst, std::abs(a[k] - t[k]) / 625.0);
      }
    }
  }
  return worst;
}

void dump_remove(const std::string &path, const std::vector<std::uint8_t> &px, const std::vector<std::uint8_t> &got,
                 const RemoveCase &c, ThreadPool &pool) {
  const IRect crop{c.cx - 3 * c.hole, c.cy - 2 * c.hole, 6 * c.hole, 4 * c.hole};
  std::vector<std::uint8_t> both(static_cast<std::size_t>(crop.w) * crop.h * 8);
  for (int y = 0; y < crop.h; ++y) {
    const std::size_t row = static_cast<std::size_t>(crop.y + y) * c.w + crop.x;
    std::memcpy(both.data() + static_cast<std::size_t>(y) * crop.w * 8, px.data() + row * 4,
                static_cast<std::size_t>(crop.w) * 4);
    std::memcpy(both.data() + static_cast<std::size_t>(y) * crop.w * 8 + static_cast<std::size_t>(crop.w) * 4,
                got.data() + row * 4, static_cast<std::size_t>(crop.w) * 4);
  }
  std::vector<std::uint8_t> png =
      to_vector(encode_png(both.data(), crop.w * 2, crop.h, static_cast<std::size_t>(crop.w) * 8, &pool));
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
}

int remove_bench(Bench &b, int iterations, const std::string &loop, double seconds, const std::string &dump) {
  RemoveCase c;
  const std::vector<std::uint8_t> truth = textured_like(c.w, c.h);
  std::vector<std::uint8_t> px = truth;
  for (int y = c.cy - c.object; y <= c.cy + c.object; ++y) {
    for (int x = c.cx - c.object; x <= c.cx + c.object; ++x) {
      if (std::hypot(x - c.cx + 0.5, y - c.cy + 0.5) < c.object) {
        std::uint8_t *p = px.data() + (static_cast<std::size_t>(y) * c.w + x) * 4;
        p[0] = 200;
        p[1] = 30;
        p[2] = 40;
      }
    }
  }
  Raster photo(c.w, c.h);
  write_pixels(photo, 0, 0, px.data(), c.w, c.h, static_cast<std::size_t>(c.w) * 4, b.pool);
  const int side = 2 * c.hole + 1;
  std::vector<std::uint8_t> disc(static_cast<std::size_t>(side) * side, 0);
  for (int y = 0; y < side; ++y) {
    for (int x = 0; x < side; ++x) {
      disc[static_cast<std::size_t>(y) * side + x] = std::hypot(x - c.hole + 0.5, y - c.hole + 0.5) < c.hole ? 255 : 0;
    }
  }
  MaskPtr hole = mask_from_bytes(c.w, c.h, 0, IRect{c.cx - c.hole, c.cy - c.hole, side, side}, disc.data(),
                                 static_cast<std::size_t>(side), b.pool);
  ContentAwareParams params;
  params.seed = 7;
  std::string error;
  struct Run {
    std::string name;
    ContentAwareParams params;
  };
  std::vector<Run> runs{{"defaults", params}};
  const auto add = [&](const char *name, const std::function<void(ContentAwareParams &)> &edit) {
    ContentAwareParams p = params;
    edit(p);
    runs.push_back({name, p});
  };
  add("no texture/adapt", [](ContentAwareParams &p) {
    p.texture = false;
    p.adapt = false;
  });
  add("Remove tool patch", [](ContentAwareParams &p) { p.patch = kRemovePatch; });
  for (const auto &[name, degrees] : {std::pair<const char *, float>{"rotation low", 15.0f}, {"rotation medium", 45.0f},
                                      {"rotation high", 90.0f}, {"rotation full", 180.0f}}) {
    const float radians = degrees * 3.14159265f / 180.0f;
    add(name, [radians](ContentAwareParams &p) { p.rotation = radians; });
  }
  add("scale", [](ContentAwareParams &p) { p.scale = true; });
  add("mirror", [](ContentAwareParams &p) { p.mirror = true; });
  add("colour high", [](ContentAwareParams &p) {
    p.gain = 1.15f;
    p.bias = 16.0f;
    p.seamless = true;
  });
  add("colour very high", [](ContentAwareParams &p) {
    p.gain = 1.4f;
    p.bias = 40.0f;
    p.seamless = true;
  });
  add("all adaptations", [](ContentAwareParams &p) {
    p.rotation = 3.14159265f;
    p.scale = true;
    p.mirror = true;
    p.gain = 1.4f;
    p.bias = 40.0f;
    p.seamless = true;
  });
  const auto slug = [](std::string name) {
    std::replace(name.begin(), name.end(), ' ', '-');
    std::replace(name.begin(), name.end(), '/', '-');
    return name;
  };
  if (!loop.empty()) {
    const Run *chosen = &runs[0];
    for (const Run &run : runs) {
      if (loop == "remove-" + slug(run.name)) {
        chosen = &run;
      }
    }
    auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
    int n = 0;
    Raster r;
    while (Clock::now() < end) {
      r = photo;
      content_aware_fill(r, *hole, chosen->params, b.pool, nullptr, error);
      ++n;
    }
    std::printf("loop %s (%s): %d iterations\n", loop.c_str(), chosen->name.c_str(), n);
    if (!dump.empty() && n > 0) {
      std::vector<std::uint8_t> got(static_cast<std::size_t>(c.w) * c.h * 4);
      read_pixels(r, IRect{0, 0, c.w, c.h}, got.data(), static_cast<std::size_t>(c.w) * 4, b.pool);
      dump_remove(dump, px, got, c, b.pool);
    }
    return 0;
  }
  const HoleContrast truth_contrast = hole_contrast(truth, c);
  for (const Run &run : runs) {
    const bool defaults = &run == &runs[0];
    ContentAwareStats st;
    Raster out;
    std::vector<double> search;
    std::vector<double> vote;
    const std::string label = "remove 3840x2160, 304 px disc, " + run.name;
    time_op(label.c_str(), iterations, [&] {
      out = photo;
      content_aware_fill(out, *hole, run.params, b.pool, &st, error);
      search.push_back(st.search_ms);
      vote.push_back(st.vote_ms);
    });
    std::printf("  levels %d, hole %d px, area %dx%d, search median %.1f ms, vote median %.1f ms, adapt %.1f ms\n",
                st.levels, st.hole_pixels, st.area.w, st.area.h, stats(search).median, stats(vote).median, st.adapt_ms);
    std::printf("  error vs truth: band(0-6 px inside edge) %.2f, whole hole %.2f, centre r<60 %.2f\n",
                hole_error(out, truth, c, c.hole - 6, c.hole), hole_error(out, truth, c, 0, c.hole),
                hole_error(out, truth, c, 0, 60));
    std::printf("  worst 25x25 mean colour error inside the hole %.2f\n", lowpass_error(out, truth, c));
    std::vector<std::uint8_t> got(static_cast<std::size_t>(c.w) * c.h * 4);
    read_pixels(out, IRect{0, 0, c.w, c.h}, got.data(), static_cast<std::size_t>(c.w) * 4, b.pool);
    std::printf("digest remove %s\n", to_hex(sha256(got.data(), got.size())).substr(0, 16).c_str());
    const HoleContrast got_contrast = hole_contrast(got, c);
    std::printf("  inside the hole: local detail %.2f (truth %.2f), standard deviation %.2f (truth %.2f)\n",
                got_contrast.detail, truth_contrast.detail, got_contrast.sd, truth_contrast.sd);
    if (defaults && !dump.empty()) {
      dump_remove(dump, px, got, c, b.pool);
    }
  }
  for (const auto &[structure, color] : {std::pair<int, int>{4, 0}, {7, 10}, {1, 5}}) {
    ContentAwarePatch patch;
    patch.dx = 700;
    patch.dy = 40;
    patch.structure = structure;
    patch.color = color;
    patch.seed = 7;
    ContentAwareStats st;
    const std::string label = "content-aware patch 3840x2160, 304 px disc, structure " + std::to_string(structure) +
                              " color " + std::to_string(color);
    time_op(label.c_str(), iterations, [&] {
      Raster out = photo;
      content_aware_patch(out, *hole, patch, b.pool, &st, error);
    });
    std::printf("  levels %d, area %dx%d, search %.1f ms, vote %.1f ms, adapt %.1f ms\n", st.levels, st.area.w,
                st.area.h, st.search_ms, st.vote_ms, st.adapt_ms);
  }
  return error.empty() ? 0 : 1;
}

int filter_bench(Bench &b, int iterations) {
  const int w = 2048;
  const int h = 1536;
  std::vector<std::uint8_t> px = photo_like(w, h);
  Raster photo(w, h);
  write_pixels(photo, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
  SelectionPtr soft = select_ellipse(40.0, b.pool);
  char name[160];
  std::vector<FilterCase> cases = filter_cases();
  for (FilterCase &c : cases) {
    if (c.params.kind == FilterKind::Twirl) {
      c.params.as<DistortParams>().box = {0, 0, w, h};
    }
  }
  for (const FilterCase &c : cases) {
    std::snprintf(name, sizeof(name), "filter %s 2048x1536", c.name);
    time_op(name, iterations, [&] {
      Raster r = photo;
      apply_filter(r, c.params, b.pool);
    });
  }
  for (const FilterCase &c : cases) {
    std::snprintf(name, sizeof(name), "filter %s, feathered ellipse selection", c.name);
    time_op(name, iterations, [&] {
      Raster r = photo;
      apply_filter(r, c.params, b.pool, soft.get());
    });
  }
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (const FilterCase &c : cases) {
    for (const Mask *sel : {static_cast<const Mask *>(nullptr), static_cast<const Mask *>(soft.get())}) {
      Raster r = photo;
      apply_filter(r, c.params, b.pool, sel);
      read_pixels(r, {0, 0, w, h}, pixels.data(), static_cast<std::size_t>(w) * 4, b.pool);
      const std::string digest = short_digest(pixels.data(), pixels.size());
      std::printf("digest %-24s %-9s %s\n", c.name, sel ? "selection" : "whole", digest.c_str());
      std::snprintf(name, sizeof(name), sel ? "filter %s, feathered ellipse selection" : "filter %s 2048x1536", c.name);
      record_digest(name, digest);
    }
  }
  return 0;
}

int seam_bench(Bench &b, int iterations) {
  RgbaImage photo;
  photo.w = 1920;
  photo.h = 1080;
  photo.px = photo_like(photo.w, photo.h);
  const std::pair<const char *, int> cases[] = {{"seam_carve 1920x1080 -> 1336 wide (584 seams)", 1336},
                                                {"seam_carve 1920x1080 -> 1820 wide (100 seams)", 1820},
                                                {"seam_carve 1920x1080 -> 2020 wide (100 seams)", 2020}};
  char name[160];
  for (const auto &c : cases) {
    const int width = c.second;
    RgbaImage out;
    for (ThreadPool *pool : {static_cast<ThreadPool *>(nullptr), &b.pool}) {
      std::snprintf(name, sizeof(name), "%s, %s", c.first, pool ? "pool" : "1 thread");
      time_op(name, iterations, [&] { out = seam_carve(photo, width, photo.h, pool); });
    }
    const std::string digest = short_digest(out.px.data(), out.px.size());
    std::printf("digest %-44s %s\n", c.first, digest.c_str());
    for (const char *threads : {"1 thread", "pool"}) {
      std::snprintf(name, sizeof(name), "%s, %s", c.first, threads);
      record_digest(name, digest);
    }
  }
  return 0;
}

int adjust_bench(Bench &b, int iterations, const std::string &loop, double seconds) {
  const int w = 4000;
  const int h = 3000;
  std::vector<std::uint8_t> px = photo_like(w, h);
  Raster photo(w, h);
  write_pixels(photo, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
  std::vector<AdjustCase> cases = adjust_cases();
  if (!loop.empty()) {
    const AdjustParams &p = loop == "adjust-hsl" ? cases[4].params : cases[3].params;
    auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
    int n = 0;
    while (Clock::now() < end) {
      Raster r = photo;
      apply_adjustment(r, p, b.pool);
      ++n;
    }
    std::printf("loop %s: %d iterations\n", loop.c_str(), n);
    return 0;
  }
  SelectionPtr soft = select_ellipse(40.0, b.pool);
  char name[160];
  for (const AdjustCase &c : cases) {
    std::snprintf(name, sizeof(name), "adjust %s 4000x3000", c.name);
    time_op(name, iterations, [&] {
      Raster r = photo;
      apply_adjustment(r, c.params, b.pool);
    });
  }
  for (const AdjustCase &c : cases) {
    std::snprintf(name, sizeof(name), "adjust %s, feathered ellipse selection", c.name);
    time_op(name, iterations, [&] {
      Raster r = photo;
      apply_adjustment(r, c.params, b.pool, soft.get());
    });
  }
  Raster white(w, h);
  fill_raw(white, {{255, 255, 255, 255}});
  time_op("adjust invert on a shared white fill_raw layer", iterations, [&] {
    Raster r = white;
    apply_adjustment(r, cases[0].params, b.pool);
  });

  std::vector<std::uint8_t> png = to_vector(encode_png(px.data(), w, h, static_cast<std::size_t>(w) * 4, &b.pool));
  Json opened = b.call("document.open_png", {{"name", "adjust"}}, png).response["result"];
  std::string doc = opened["document_id"];
  std::string layer = opened["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto commit_loop = [&](const char *label, const Json &args) {
    std::vector<double> wall;
    std::vector<double> worker;
    std::vector<double> undo;
    Json op{{"op", "adjust.apply"}, {"target_id", layer}, {"args", args}};
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r = b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({op}))}});
      ++rev;
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
      Bench::Result u = b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
      ++rev;
      undo.push_back(u.wall_ms);
    }
    print(label, wall, worker);
    print("  edit.undo of it", undo, undo);
  };
  commit_loop("edit.commit adjust.apply invert 4000x3000", {{"kind", "invert"}});
  commit_loop("edit.commit adjust.apply hue_saturation 4000x3000",
              {{"kind", "hue_saturation"}, {"hue", 73}, {"saturation", 40}, {"lightness", -20}});
  Json lut = Json::array();
  for (int i = 0; i < 256; ++i) {
    lut.push_back((i * i) / 255);
  }
  commit_loop("edit.commit adjust.apply curves 4000x3000", {{"kind", "curves"}, {"lut", lut}});
  commit_loop("edit.commit adjust.apply brightness_contrast 4000x3000",
              {{"kind", "brightness_contrast"}, {"brightness", 40}, {"contrast", 60}});
  commit_loop("edit.commit adjust.apply posterize 4000x3000", {{"kind", "posterize"}, {"levels", 4}});

  Json mask_op{{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "reveal_all"}}}};
  Json grad_op{{"op", "gradient.apply"},
               {"target_id", layer},
               {"args",
                {{"kind", "linear"},
                 {"x0", 0},
                 {"y0", 0},
                 {"x1", w},
                 {"y1", 0},
                 {"from", {0, 0, 0, 255}},
                 {"to", {255, 255, 255, 255}},
                 {"channel", "mask"}}}};
  Json sel_op{
      {"op", "selection.set"},
      {"target_id", ""},
      {"args",
       {{"mode", "replace"}, {"shape", {{"kind", "ellipse"}, {"x", 200}, {"y", 150}, {"w", 3600}, {"h", 2700}}}}}};
  b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({mask_op, grad_op, sel_op}))}});
  ++rev;
  auto crop_loop = [&](const char *label, int x, int y, int cw, int ch) {
    std::vector<double> wall;
    std::vector<double> worker;
    std::vector<double> undo;
    Json op{{"op", "canvas.crop"}, {"target_id", ""}, {"args", {{"x", x}, {"y", y}, {"w", cw}, {"h", ch}}}};
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r = b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({op}))}});
      ++rev;
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
      Bench::Result u = b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
      ++rev;
      undo.push_back(u.wall_ms);
    }
    print(label, wall, worker);
    print("  edit.undo of it", undo, undo);
  };
  crop_loop("edit.commit canvas.crop 4000x3000 -> 3000x2000 at (500,500), mask + selection", 500, 500, 3000, 2000);
  crop_loop("edit.commit canvas.crop 4000x3000 -> 3584x2560 at (256,256) tile-aligned", 256, 256, 3584, 2560);
  return 0;
}

std::vector<float> mask_dabs(int count, int w, int h) {
  std::vector<float> dabs;
  for (int i = 0; i < count; ++i) {
    double t = static_cast<double>(i) / (count - 1);
    dabs.push_back(static_cast<float>(t * w));
    dabs.push_back(static_cast<float>(t * h));
  }
  return dabs;
}

LayerMask gradient_mask(int w, int h, float x0, float x1, ThreadPool &pool) {
  LayerMask m;
  m.value = 255;
  m.grid = std::make_shared<const Mask>(w, h);
  GradientParams g;
  g.x0 = x0;
  g.y0 = 0.0f;
  g.x1 = x1;
  g.y1 = static_cast<float>(h);
  g.from = {{0, 0, 0, 255}};
  g.to = {{255, 255, 255, 255}};
  apply_gradient_mask(m, g, pool);
  return m;
}

int mask_bench(Bench &b, int iterations) {
  const int w = 4000;
  const int h = 3000;
  std::vector<std::uint8_t> px = photo_like(w, h);
  Raster photo(w, h);
  write_pixels(photo, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
  SelectionPtr soft = select_ellipse(40.0, b.pool);

  StrokeParams stroke;
  stroke.color = {{0, 0, 0}};
  stroke.size = 100;
  stroke.hardness = 0.8f;
  stroke.dabs = mask_dabs(1000, w, h);
  LayerMask reveal;
  reveal.value = 255;
  reveal.grid = std::make_shared<const Mask>(w, h);
  time_op("stroke on mask, 1000 dabs size 100, reveal_all", iterations, [&] {
    LayerMask m = reveal;
    apply_stroke_mask(m, stroke, b.pool);
  });
  LayerMask full = gradient_mask(w, h, 0.0f, static_cast<float>(w), b.pool);
  time_op("stroke on mask, 1000 dabs, fully stored mask", iterations, [&] {
    LayerMask m = full;
    apply_stroke_mask(m, stroke, b.pool);
  });
  time_op("stroke on mask, 1000 dabs, feathered selection", iterations, [&] {
    LayerMask m = reveal;
    apply_stroke_mask(m, stroke, b.pool, soft.get());
  });

  LayerMask from_sel = make_layer_mask(MaskSource::Selection, soft, w, h, b.pool);
  time_op("mask.apply 4000x3000, feathered-ellipse mask", iterations, [&] {
    Raster r = photo;
    apply_mask_to_alpha(r, from_sel, b.pool);
  });
  time_op("mask.apply 4000x3000, gradient mask (all stored)", iterations, [&] {
    Raster r = photo;
    apply_mask_to_alpha(r, full, b.pool);
  });
  time_op("  reference: Raster copy + COW of 192 tiles", iterations, [&] {
    Raster r = photo;
    for (int ty = 0; ty < r.tiles_y(); ++ty) {
      for (int tx = 0; tx < r.tiles_x(); ++tx) {
        r.writable(tx, ty);
      }
    }
  });

  time_op("pixels.move 4000x3000, feathered ellipse, (137,-89)", iterations, [&] {
    Raster r = photo;
    move_pixels(r, *soft, 137, -89, nullptr, b.pool);
  });
  const Rgba8 white{{255, 255, 255, 255}};
  time_op("pixels.move, same, with fill", iterations, [&] {
    Raster r = photo;
    move_pixels(r, *soft, 137, -89, &white, b.pool);
  });
  time_op("  selection.translate of it", iterations, [&] { translate_selection(*soft, 137, -89, b.pool); });

  const Affine spin = rotate_about(15.0, 1.0, w / 2.0, h / 2.0);
  time_op("mask follows layer.transform 15 deg bicubic (gradient mask)", iterations,
          [&] { transform_mask(*full.grid, full.value, spin, Resample::Bicubic, b.pool); });
  time_op("mask follows layer.transform, feathered-ellipse mask", iterations,
          [&] { transform_mask(*from_sel.grid, from_sel.value, spin, Resample::Bicubic, b.pool); });
  time_op("mask follows image.resize 50% bicubic (gradient mask)", iterations,
          [&] { resample_mask(*full.grid, full.value, w / 2, h / 2, Resample::Bicubic, b.pool); });
  time_op("mask follows layer.translate (137,-89), gradient mask", iterations,
          [&] { shift_mask(*full.grid, full.value, w, h, 137, -89, b.pool); });

  std::vector<Raster> stack;
  stack.push_back(photo);
  const Rgba8 fills[4] = {{{200, 120, 40, 255}}, {{40, 90, 220, 200}}, {{250, 250, 250, 180}}, {{10, 160, 90, 255}}};
  const BlendMode modes[4] = {BlendMode::Multiply, BlendMode::Screen, BlendMode::Overlay, BlendMode::Normal};
  const float opacities[4] = {1.0f, 0.7f, 0.35f, 0.8f};
  for (const Rgba8 &c : fills) {
    Raster r(w, h);
    fill_raw(r, c);
    stack.push_back(std::move(r));
  }
  std::vector<LayerMask> masks;
  for (int i = 0; i < 5; ++i) {
    masks.push_back(gradient_mask(w, h, static_cast<float>(i * 300), static_cast<float>(w - i * 200), b.pool));
  }
  std::vector<CompositeLayer> plain;
  std::vector<CompositeLayer> masked;
  for (std::size_t i = 0; i < stack.size(); ++i) {
    CompositeLayer l{&stack[i], i == 0 ? 1.0f : opacities[i - 1], i == 0 ? BlendMode::Normal : modes[i - 1]};
    plain.push_back(l);
    l.mask = masks[i].grid.get();
    l.mask_value = masks[i].value;
    masked.push_back(l);
  }
  std::vector<std::uint8_t> out(static_cast<std::size_t>(w) * h * 4);
  time_op("composite 5 layers 4000x3000, no masks", iterations,
          [&] { composite_region(plain, {0, 0, w, h}, out.data(), static_cast<std::size_t>(w) * 4, b.pool); });
  time_op("composite 5 layers 4000x3000, 5 gradient masks", iterations,
          [&] { composite_region(masked, {0, 0, w, h}, out.data(), static_cast<std::size_t>(w) * 4, b.pool); });

  std::vector<std::uint8_t> png = to_vector(encode_png(px.data(), w, h, static_cast<std::size_t>(w) * 4, &b.pool));
  Json opened = b.call("document.open_png", {{"name", "mask"}}, png).response["result"];
  std::string doc = opened["document_id"];
  std::string layer = opened["nodes"][0]["id"];
  std::uint64_t rev = 0;
  Json add{{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "reveal_all"}}}};
  b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({add}))}});
  ++rev;
  auto commit_loop = [&](const char *label, const Json &ops) {
    std::vector<double> wall;
    std::vector<double> worker;
    std::vector<double> undo;
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r = b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, ops)}});
      ++rev;
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
      Bench::Result u = b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
      ++rev;
      undo.push_back(u.wall_ms);
    }
    print(label, wall, worker);
    print("  edit.undo of it", undo, undo);
  };
  Json dabs = Json::array();
  for (float v : stroke.dabs) {
    dabs.push_back(v);
  }
  Json mask_stroke{{"op", "stroke.apply"},
                   {"target_id", layer},
                   {"args",
                    {{"tool", "brush"},
                     {"color", {0, 0, 0}},
                     {"size", 100},
                     {"hardness", 0.8},
                     {"dabs", dabs},
                     {"channel", "mask"}}}};
  commit_loop("edit.commit stroke.apply on the mask (1000 dabs)", Json::array({mask_stroke}));
  Json ellipse{
      {"op", "selection.set"},
      {"target_id", ""},
      {"args", {{"shape", {{"kind", "ellipse"}, {"x", 200}, {"y", 150}, {"w", 3600}, {"h", 2700}}}, {"feather", 40}}}};
  b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({ellipse}))}});
  ++rev;
  Json move{{"op", "pixels.move"}, {"target_id", layer}, {"args", {{"dx", 137}, {"dy", -89}}}};
  commit_loop("edit.commit pixels.move (feathered ellipse)", Json::array({move}));
  Json apply_sel{{"op", "mask.apply"}, {"target_id", layer}, {"args", Json::object()}};
  Json from_selection{{"op", "mask.delete"}, {"target_id", layer}, {"args", Json::object()}};
  Json add_sel{{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "selection"}}}};
  b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, Json::array({from_selection, add_sel}))}});
  ++rev;
  commit_loop("edit.commit mask.apply (feathered-ellipse mask)", Json::array({apply_sel}));
  return 0;
}

struct FiveLayerDoc {
  std::vector<std::uint8_t> photo;
  std::size_t png_bytes = 0;
  std::string doc;
  std::string bg;
  std::string paint;
  std::uint64_t rev = 0;
};

FiveLayerDoc five_layer_document(Bench &b, int size) {
  FiveLayerDoc d;
  d.photo = photo_like(size, size);
  const std::vector<std::uint8_t> photo_png =
      to_vector(encode_png(d.photo.data(), size, size, static_cast<std::size_t>(size) * 4, &b.pool));
  Json snap = b.call("document.open_png", {{"name", "bench"}}, photo_png).response["result"];
  d.doc = snap["document_id"];
  d.bg = snap["nodes"][0]["id"];
  Json made =
      b.call("edit.commit",
             {{"document_id", d.doc},
              {"transaction",
               b.tx(d.rev, {{{"op", "layer.create"}, {"args", {{"name", "Paint"}}}},
                          {{"op", "layer.create"}, {"args", {{"name", "Multiply"}, {"fill", {250, 200, 120, 160}}}}},
                          {{"op", "layer.create"}, {"args", {{"name", "Screen"}, {"fill", {20, 60, 140, 200}}}}},
                          {{"op", "layer.create"}, {"args", {{"name", "Overlay"}, {"fill", {128, 30, 220, 255}}}}}})}})
          .response["result"];
  d.rev = made["revision"];
  std::vector<std::string> ids;
  for (const Json &n : made["snapshot"]["nodes"]) {
    ids.push_back(n["id"]);
  }
  d.paint = ids[1];
  b.call("edit.commit",
         {{"document_id", d.doc},
          {"transaction",
           b.tx(d.rev, {{{"op", "layer.blend.set"}, {"target_id", ids[2]}, {"args", {{"mode", "multiply"}}}},
                      {{"op", "layer.blend.set"}, {"target_id", ids[3]}, {"args", {{"mode", "screen"}}}},
                      {{"op", "layer.opacity.set"}, {"target_id", ids[3]}, {"args", {{"opacity", 0.7}}}},
                      {{"op", "layer.blend.set"}, {"target_id", ids[4]}, {"args", {{"mode", "overlay"}}}},
                      {{"op", "layer.opacity.set"}, {"target_id", ids[4]}, {"args", {{"opacity", 0.35}}}}})}});
  ++d.rev;
  d.png_bytes = photo_png.size();
  return d;
}

std::string raster_digest(const Raster &r, ThreadPool &pool) {
  const IRect c = r.canvas();
  std::vector<std::uint8_t> px(static_cast<std::size_t>(c.w) * static_cast<std::size_t>(c.h) * 4);
  read_pixels(r, c, px.data(), static_cast<std::size_t>(c.w) * 4, pool);
  return short_digest(px.data(), px.size());
}

void gate_raster(Bench &b, const std::string &name, int iterations, const Raster &src,
                 const std::function<void(Raster &)> &fn) {
  std::vector<double> wall;
  Raster last = src;
  for (int i = 0; i < iterations; ++i) {
    Raster r = src;
    auto t0 = Clock::now();
    fn(r);
    wall.push_back(ms_since(t0));
    if (i + 1 == iterations) {
      last = std::move(r);
    }
  }
  print(name.c_str(), wall, wall);
  record_digest(name, raster_digest(last, b.pool));
}

std::string read_asset(Bench &b, const Json &exported) {
  const std::size_t size = exported["size"];
  const std::size_t chunk = 16u << 20;
  std::string bytes;
  for (std::size_t at = 0; at < size; at += chunk) {
    Bench::Result r = b.call("asset.read", {{"asset_id", exported["asset_id"]}, {"offset", at}, {"length", chunk}});
    bytes.append(reinterpret_cast<const char *>(r.binary.bytes()), r.binary.size);
  }
  return bytes;
}

Json full_rect(int w, int h) { return Json{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}; }

int export_deep_bench(Bench &b, int size, int iterations, const std::string &loop, double seconds) {
  FiveLayerDoc d = five_layer_document(b, size);
  struct Variant {
    const char *name;
    Json extra;
  };
  const Variant variants[] = {
      {"none", Json::object()},
      {"resize", {{"width", size / 2}, {"height", size / 2}}},
      {"matte", {{"matte", {255, 255, 255}}}},
      {"convert", {{"convert_srgb", true}}},
      {"all", {{"width", size / 2}, {"height", size / 2}, {"matte", {255, 255, 255}}, {"convert_srgb", true}}},
  };
  auto run = [&](const Variant &v, const char *format) {
    Json payload{{"document_id", d.doc}, {"format", format}, {"convert_srgb", false}};
    payload.update(v.extra);
    Json result = b.call("document.export", payload).response["result"];
    b.call("asset.release", {{"asset_id", result["asset_id"]}});
    return result;
  };
  for (int depth : {8, 16}) {
    if (depth == 16) {
      b.call("edit.commit", {{"document_id", d.doc},
                             {"transaction", b.tx(d.rev, {{{"op", "image.mode"}, {"args", {{"depth", 16}}}},
                                                          {{"op", "image.assign_profile"}, {"args", {{"profile", "display-p3"}}}}})}});
      ++d.rev;
    }
    for (const Variant &v : variants) {
      const std::string name = std::string("export-") + std::to_string(depth) + "-" + v.name;
      if (!loop.empty()) {
        if (loop != name) {
          continue;
        }
        auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
        int n = 0;
        while (Clock::now() < end) {
          run(v, "png");
          ++n;
        }
        std::printf("loop %s: %d iterations\n", name.c_str(), n);
        return 0;
      }
      std::vector<double> wall;
      Json last;
      for (int i = 0; i < iterations; ++i) {
        auto t0 = Clock::now();
        last = run(v, "png");
        wall.push_back(ms_since(t0));
      }
      const std::string label = "png document.export " + std::to_string(depth) + "-bit " + v.name + " " + std::to_string(size) +
                                " (" + std::to_string(last["written"]["bits_per_channel"].get<int>()) + "-bit file, " +
                                std::to_string(last["size"].get<std::size_t>() >> 20) + " MiB)";
      print(label.c_str(), wall, wall);
    }
  }
  if (!loop.empty()) {
    std::fprintf(stderr, "unknown loop %s (export-8-none ... export-16-all)\n", loop.c_str());
    return 2;
  }
  return 0;
}

std::string composite_digest(Bench &b, const std::string &doc, int w, int h) {
  Bench::Result r = b.call("composite.read", {{"document_id", doc}, {"rect", full_rect(w, h)}});
  return short_digest(r.binary.bytes(), r.binary.size);
}

std::string layer_digest(Bench &b, const std::string &doc, const std::string &layer, int w, int h) {
  Bench::Result r = b.call("layer.read", {{"document_id", doc}, {"layer_id", layer}, {"rect", full_rect(w, h)}});
  return short_digest(r.binary.bytes(), r.binary.size);
}

struct Timed {
  std::vector<double> wall;
  std::vector<double> worker;

  void add(const Bench::Result &r) {
    wall.push_back(r.wall_ms);
    worker.push_back(r.response["worker_ms"].get<double>());
  }
  void done(const std::string &name, const std::string &digest) {
    print(name.c_str(), wall, worker);
    record_digest(name, digest);
    wall.clear();
    worker.clear();
  }
};

void gate_document(Bench &b, int iterations) {
  const int size = 4096;
  FiveLayerDoc d = five_layer_document(b, size);
  const std::vector<double> dabs = diagonal_dabs(2000, size);
  Timed t;
  for (int i = 0; i < iterations; ++i) {
    const Json ops = Json::array({stroke_op(d.paint, dabs, i * 20 % 200)});
    t.add(b.call("edit.commit", {{"document_id", d.doc}, {"transaction", b.tx(d.rev, ops)}}));
    ++d.rev;
  }
  t.done("doc edit.commit stroke.apply 2000 dabs 4096", layer_digest(b, d.doc, d.paint, size, size));
  for (int i = 0; i < iterations; ++i) {
    t.add(b.call("edit.undo", {{"document_id", d.doc}, {"expected_revision", d.rev}}));
    ++d.rev;
  }
  t.done("doc edit.undo stroke 4096", composite_digest(b, d.doc, size, size));
  std::string digest;
  for (int i = 0; i < iterations; ++i) {
    Bench::Result r = b.call("composite.read", {{"document_id", d.doc}, {"rect", full_rect(size, size)}});
    t.add(r);
    digest = short_digest(r.binary.bytes(), r.binary.size);
  }
  t.done("doc composite.read 5 layers 4096", digest);
  for (int i = 0; i < std::max(3, iterations / 3); ++i) {
    Bench::Result r = b.call("document.export_png", {{"document_id", d.doc}});
    t.add(r);
    digest = short_digest(r.binary.bytes(), r.binary.size);
  }
  t.done("doc document.export_png 5 layers 4096", digest);
  b.call("document.close", {{"document_id", d.doc}});
}

void gate_psd(Bench &b, int iterations) {
  const int size = 2048;
  FiveLayerDoc d = five_layer_document(b, size);
  Timed t;
  std::string file;
  for (int i = 0; i < std::max(3, iterations / 3); ++i) {
    Bench::Result r = b.call("document.export", {{"document_id", d.doc}, {"format", "psd"}});
    t.add(r);
    file = read_asset(b, r.response["result"]);
  }
  t.done("psd document.export 5 layers 2048", short_digest(file.data(), file.size()));
  b.call("document.close", {{"document_id", d.doc}});
  const std::vector<std::uint8_t> bytes(file.begin(), file.end());
  std::string digest;
  for (int i = 0; i < iterations; ++i) {
    const Json begun = b.call("asset.begin", {{"name", "gate.psd"}, {"size", bytes.size()}}).response["result"];
    const std::size_t chunk = begun["chunk_bytes"];
    for (std::size_t at = 0; at < bytes.size(); at += chunk) {
      const auto from = bytes.begin() + static_cast<std::ptrdiff_t>(at);
      const std::vector<std::uint8_t> part(from, from + static_cast<std::ptrdiff_t>(std::min(chunk, bytes.size() - at)));
      b.call("asset.chunk", {{"asset_id", begun["asset_id"]}, {"offset", at}}, part);
    }
    b.call("asset.commit", {{"asset_id", begun["asset_id"]}});
    Bench::Result r = b.call("document.open", {{"asset_id", begun["asset_id"]}});
    t.add(r);
    const std::string doc = r.response["result"]["document_id"];
    if (i + 1 == iterations) {
      digest = composite_digest(b, doc, size, size);
    }
    b.call("document.close", {{"document_id", doc}});
  }
  t.done("psd document.open 5 layers 2048", digest);
}

void gate_journal(Bench &b, int iterations, int edits) {
  const int size = 4096;
  const Json create{{"name", "journal"}, {"width", size}, {"height", size}, {"background", "white"}};
  const std::string doc = b.call("document.create", create).response["result"]["document_id"];
  const Json paint = Json::array({{{"op", "layer.create"}, {"args", {{"name", "Paint"}}}}});
  Json made = b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(0, paint)}}).response["result"];
  std::uint64_t rev = made["revision"];
  const std::string layer = made["snapshot"]["nodes"][1]["id"];
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> pos(0.0, size);
  Timed t;
  for (int i = 1; i <= edits; ++i) {
    std::vector<double> dabs;
    double x = pos(rng);
    double y = pos(rng);
    for (int k = 0; k < 60; ++k) {
      x = std::clamp(x + pos(rng) / 40 - size / 80.0, 0.0, static_cast<double>(size));
      y = std::clamp(y + pos(rng) / 40 - size / 80.0, 0.0, static_cast<double>(size));
      dabs.push_back(x);
      dabs.push_back(y);
    }
    const Json ops = Json::array({stroke_op(layer, dabs, i % 255)});
    Bench::Result r = b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, ops)}});
    rev = r.response["result"]["revision"];
    t.add(r);
  }
  const std::string n = std::to_string(edits);
  t.done("journal edit.commit 60-dab stroke, " + n + " edits 4096", layer_digest(b, doc, layer, size, size));
  std::string entries;
  for (int i = 0; i < iterations; ++i) {
    Bench::Result r = b.call("history.list", {{"document_id", doc}});
    t.add(r);
    entries = "entries " + std::to_string(r.response["result"]["entries"].size());
  }
  t.done("journal history.list after " + n + " edits", short_digest(entries.data(), entries.size()));
  b.call("document.close", {{"document_id", doc}});
}

int gate_bench(Bench &b, int iterations) {
  const int size = 4096;
  {
    StrokeParams params;
    params.size = 100;
    params.hardness = 0.8f;
    params.color = {{200, 80, 100}};
    for (double d : diagonal_dabs(2000, size)) {
      params.dabs.push_back(static_cast<float>(d));
    }
    StrokeParams dual = params;
    dual.has_dual = true;
    dual.dual.size = 15.0f;
    for (std::size_t i = 0; i + 1 < params.dabs.size(); i += 2) {
      for (int k = 0; k < 2; ++k) {
        const float j = static_cast<float>((i * 7 + static_cast<std::size_t>(k) * 13) % 61) - 30.0f;
        dual.dual.dabs.push_back(params.dabs[i] + j);
        dual.dual.dabs.push_back(params.dabs[i + 1] - j * 0.7f);
      }
    }
    StrokeParams smudge = params;
    smudge.smudge = true;
    smudge.size = 225.0f;
    smudge.opacity = 0.87f;
    smudge.dabs.clear();
    for (float t = 0.0f; t < static_cast<float>(size) * 0.4f; t += 11.25f) {
      smudge.dabs.push_back(t);
      smudge.dabs.push_back(t);
    }
    const Raster empty(size, size);
    Raster filled(size, size);
    fill_raw(filled, {{10, 20, 30, 255}});
    const Raster photo = photo_raster(size, b.pool);
    gate_raster(b, "stroke 2000 dabs empty layer 4096", iterations, empty,
                [&](Raster &r) { apply_stroke(r, params, b.pool); });
    gate_raster(b, "stroke 2000 dabs + dual brush empty layer 4096", iterations, empty,
                [&](Raster &r) { apply_stroke(r, dual, b.pool); });
    gate_raster(b, "stroke 2000 dabs opaque layer 4096", iterations, filled,
                [&](Raster &r) { apply_stroke(r, params, b.pool); });
    gate_raster(b, "smudge 146 dabs photo layer 4096", iterations, photo,
                [&](Raster &r) { apply_stroke(r, smudge, b.pool); });
    const double c = size / 2.0;
    const Affine rot = rotate_about(15.0, 1.0, c, c);
    const Affine half{0.5, 0.0, 0.0, 0.5, c / 2.0, c / 2.0};
    gate_raster(b, "transform rotate 15 bicubic 4096", iterations, photo,
                [&](Raster &r) { r = transform_raster(photo, rot, Resample::Bicubic, b.pool); });
    gate_raster(b, "transform scale 50% bicubic 4096", iterations, photo,
                [&](Raster &r) { r = transform_raster(photo, half, Resample::Bicubic, b.pool); });
  }
  {
    const int w = 2048;
    const int h = 1536;
    std::vector<std::uint8_t> px = photo_like(w, h);
    Raster photo(w, h);
    write_pixels(photo, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
    const std::vector<std::string> wanted = {"gaussian_blur r8",     "unsharp_mask r3",       "median r3",
                                             "surface_blur r10 t25", "motion_blur 30deg d20", "lens_blur r15 hex"};
    const std::vector<FilterCase> cases = filter_cases();
    for (const std::string &want : wanted) {
      for (const FilterCase &fc : cases) {
        if (want == fc.name) {
          gate_raster(b, "filter " + want + " 2048x1536", iterations, photo,
                      [&](Raster &r) { apply_filter(r, fc.params, b.pool); });
        }
      }
    }
  }
  {
    const int w = 4000;
    const int h = 3000;
    std::vector<std::uint8_t> px = photo_like(w, h);
    Raster photo(w, h);
    write_pixels(photo, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
    const std::vector<AdjustCase> cases = adjust_cases();
    for (std::size_t i : {std::size_t{3}, std::size_t{4}, std::size_t{5}}) {
      const AdjustCase &ac = cases[i];
      gate_raster(b, std::string("adjust ") + ac.name + " 4000x3000", iterations, photo,
                  [&](Raster &r) { apply_adjustment(r, ac.params, b.pool); });
    }
  }
  {
    const int s = 2048;
    ShapeSpec shape;
    shape.kind = ShapeLayerKind::RoundedRect;
    shape.x = s * 0.1;
    shape.y = s * 0.1;
    shape.w = s * 0.8;
    shape.h = s * 0.8;
    shape.radius = s * 0.05;
    shape.fill = {40, 90, 200};
    const Raster pixels = render_shape(shape, s, s, b.pool);
    const LayerStyle style = all_effects_style();
    LayerEffects::Source source;
    source.style_version = 1;
    std::shared_ptr<const LayerEffects> fx;
    time_op("layer style all effects 2048", iterations,
            [&] { fx = render_effects(pixels, nullptr, style, source, b.pool); });
    record_digest("layer style all effects 2048", effects_digest(*fx, b.pool));
  }
  gate_document(b, iterations);
  gate_psd(b, iterations);
  gate_journal(b, iterations, 1000);
  return 0;
}

struct PackRow {
  std::size_t offset = 0;
  std::size_t length = 0;
  std::size_t want = 0;
};

std::uint32_t be_count(const std::uint8_t *p, bool wide) {
  return wide ? (static_cast<std::uint32_t>(p[0]) << 24 | static_cast<std::uint32_t>(p[1]) << 16 |
                 static_cast<std::uint32_t>(p[2]) << 8 | p[3])
              : (static_cast<std::uint32_t>(p[0]) << 8 | p[1]);
}

void packbits_rows_of(const std::string &path, std::vector<PackRow> &rows,
                      ThreadPool &pool) {
  MappedFile map(path);
  PsdDocument psd;
  std::string error;
  rows.clear();
  if (!read_psd(map.data(), map.size(), psd, error, pool, PsdPixels::Streamed) || psd.depth < 8) {
    return;
  }
  const std::uint8_t *data = map.data();
  const bool wide = psd.version == 2;
  const std::size_t bpc = static_cast<std::size_t>(psd.depth / 8);
  for (const PsdLayer &l : psd.layers) {
    for (const PsdChannelData &c : l.channels) {
      if (c.id < -1 || c.length < 2 || l.rect.w <= 0 || l.rect.h <= 0) {
        continue;
      }
      const std::uint8_t *p = data + c.offset;
      if ((p[0] << 8 | p[1]) != 1) {
        continue;
      }
      const std::size_t h = static_cast<std::size_t>(l.rect.h);
      std::size_t at = c.offset + 2 + h * (wide ? 4 : 2);
      for (std::size_t y = 0; y < h; ++y) {
        const std::size_t n = be_count(p + 2 + y * (wide ? 4 : 2), wide);
        if (at + n > c.offset + c.length) {
          break;
        }
        rows.push_back({at, n, static_cast<std::size_t>(l.rect.w) * bpc});
        at += n;
      }
    }
  }
  if (psd.composite.present && psd.composite.compression == 1) {
    for (std::size_t i = 0; i < psd.composite.starts.size(); ++i) {
      rows.push_back({psd.composite.starts[i], psd.composite.lengths[i],
                      static_cast<std::size_t>(psd.composite.width) * bpc});
    }
  }
}

int packbits_bench(Bench &b, const std::vector<std::string> &files, int iterations) {
  struct Set {
    std::string path;
    std::vector<std::uint8_t> file;
    std::vector<PackRow> rows;
    std::size_t out = 0;
    std::size_t in = 0;
  };
  std::vector<Set> sets;
  std::size_t out = 0;
  std::size_t in = 0;
  std::size_t widest = 0;
  for (const std::string &f : files) {
    Set s;
    s.path = f;
    if (f == "mixed") {
      std::mt19937 rng(7);
      const std::size_t w = 8192;
      std::vector<std::uint8_t> line(w);
      for (int y = 0; y < 4096; ++y) {
        for (std::size_t x = 0; x < w;) {
          const std::size_t n = std::min<std::size_t>(w - x, 1 + rng() % 10);
          const bool flat = rng() % 2 == 0;
          const std::uint8_t v = static_cast<std::uint8_t>(rng());
          for (std::size_t k = 0; k < n; ++k) {
            line[x + k] = flat ? v : static_cast<std::uint8_t>(rng());
          }
          x += n;
        }
        ByteBuffer packed;
        packbits_encode(line.data(), w, packed);
        s.rows.push_back({s.file.size(), packed.size(), w});
        s.file.insert(s.file.end(), packed.data(), packed.data() + packed.size());
      }
    } else {
      packbits_rows_of(f, s.rows, b.pool);
    }
    for (const PackRow &r : s.rows) {
      s.out += r.want;
      s.in += r.length;
      widest = std::max(widest, r.want);
    }
    if (s.rows.empty()) {
      continue;
    }
    out += s.out;
    in += s.in;
    sets.push_back(std::move(s));
  }
  std::printf("packbits: %zu files with RLE rows, %.1f MiB packed -> %.1f MiB, %u threads\n", sets.size(),
              static_cast<double>(in) / 1048576.0, static_cast<double>(out) / 1048576.0, b.pool.threads());
  if (sets.empty()) {
    return 1;
  }
  const std::size_t chunk = 16;
  std::uint64_t checksum = 0;
  {
    Sha256 all;
    std::size_t failed = 0;
    std::vector<std::uint8_t> line(widest);
    for (const Set &s : sets) {
      MappedFile map;
      const std::uint8_t *base = s.file.data();
      if (s.path != "mixed") {
        map = MappedFile(s.path);
        base = map.data();
      }
      for (const PackRow &r : s.rows) {
        if (!packbits_decode(base + r.offset, r.length, line.data(), r.want)) {
          ++failed;
          continue;
        }
        all.update(line.data(), r.want);
      }
    }
    std::printf("  decoded rows sha256 %s, %zu rows refused\n", to_hex(all.finish()).c_str(), failed);
  }
  auto decode = [&](const std::uint8_t *base, const std::vector<PackRow> &rows, std::size_t r0, std::size_t r1,
                    std::vector<std::uint8_t> &scratch) {
    std::uint64_t sum = 0;
    for (std::size_t r = r0; r < r1; ++r) {
      const PackRow &row = rows[r];
      std::uint8_t *dst = scratch.data() + (r - r0) * widest;
      if (!packbits_decode(base + row.offset, row.length, dst, row.want)) {
        sum += 1;
      }
      sum += dst[0] + dst[row.want - 1];
    }
    return sum;
  };
  auto run_mode = [&](const char *label, bool threaded, bool mapped) {
    double best = 1e30;
    for (int it = 0; it < iterations; ++it) {
      std::vector<MappedFile> maps;
      const auto t0 = std::chrono::steady_clock::now();
      for (Set &s : sets) {
        const std::uint8_t *base = s.file.data();
        if (mapped && s.path != "mixed") {
          maps.emplace_back(s.path);
          base = maps.back().data();
        }
        if (!threaded) {
          std::vector<std::uint8_t> scratch(widest * chunk);
          for (std::size_t r = 0; r < s.rows.size(); r += chunk) {
            checksum += decode(base, s.rows, r, std::min(s.rows.size(), r + chunk), scratch);
          }
          continue;
        }
        std::vector<std::uint64_t> sums((s.rows.size() + chunk - 1) / chunk);
        b.pool.parallel_for(sums.size(), [&](std::size_t j) {
          thread_local std::vector<std::uint8_t> scratch;
          scratch.resize(widest * chunk);
          sums[j] = decode(base, s.rows, j * chunk, std::min(s.rows.size(), (j + 1) * chunk), scratch);
        });
        for (std::uint64_t v : sums) {
          checksum += v;
        }
      }
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      best = std::min(best, ms);
    }
    std::printf("  %-28s best %8.1f ms  %8.0f MB/s out  %8.0f MB/s in\n", label, best,
                static_cast<double>(out) / 1e3 / best, static_cast<double>(in) / 1e3 / best);
  };
  run_mode("fresh mapping pool", true, true);
  run_mode("fresh mapping 1 thread", false, true);
  for (Set &s : sets) {
    if (s.path == "mixed") {
      continue;
    }
    std::ifstream in(s.path, std::ios::binary);
    s.file.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  run_mode("heap 1 thread", false, false);
  run_mode("heap pool", true, false);
  std::printf("  checksum %llu\n", static_cast<unsigned long long>(checksum));
  return 0;
}

struct LatencySample {
  double ms = 0;
  bool shrank = false;
  bool rotated = false;
  bool overlapped = false;
};

std::uintmax_t pack_bytes(Bench &b, const std::string &doc) { return chain_bytes(b, doc, true); }

bool compacting(const Document &doc) {
  return doc.chain.running && doc.chain.running->done.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
}

void print_latency(const std::string &name, const std::vector<LatencySample> &samples) {
  std::vector<double> all;
  std::vector<double> plain;
  std::vector<double> rotated;
  std::vector<double> overlapped;
  std::vector<double> shrank;
  for (const LatencySample &s : samples) {
    all.push_back(s.ms);
    if (s.rotated) {
      rotated.push_back(s.ms);
    }
    if (s.overlapped) {
      overlapped.push_back(s.ms);
    }
    if (s.shrank) {
      shrank.push_back(s.ms);
    }
    if (!s.rotated && !s.overlapped && !s.shrank) {
      plain.push_back(s.ms);
    }
  }
  std::printf("%-10s n=%3zu p50=%7.2f p95=%7.2f p99=%7.2f max=%7.2f ms | plain n=%3zu p50=%7.2f p95=%7.2f p99=%7.2f "
              "max=%7.2f | started n=%2zu p50=%7.2f max=%7.2f | overlapped n=%2zu p50=%7.2f max=%7.2f | pack shrank "
              "n=%2zu p50=%7.2f max=%7.2f\n",
              name.c_str(), all.size(), percentile(all, 0.5), percentile(all, 0.95), percentile(all, 0.99),
              percentile(all, 1.0), plain.size(), percentile(plain, 0.5), percentile(plain, 0.95),
              percentile(plain, 0.99), percentile(plain, 1.0), rotated.size(), percentile(rotated, 0.5),
              percentile(rotated, 1.0), overlapped.size(), percentile(overlapped, 0.5), percentile(overlapped, 1.0),
              shrank.size(), percentile(shrank, 0.5), percentile(shrank, 1.0));
  std::fflush(stdout);
}

int commit_latency_bench(Bench &b, int size, int rounds) {
  const int side = 4096;
  const std::vector<std::uint8_t> photo = photo_like(side, side);
  auto encode_variant = [&](int n) {
    std::vector<std::uint8_t> px = photo;
    for (std::size_t i = 0; i < px.size(); i += 4) {
      px[i] = static_cast<std::uint8_t>(px[i] + n * 37);
    }
    return to_vector(encode_png(px.data(), side, side, static_cast<std::size_t>(side) * 4, &b.pool));
  };
  const std::vector<std::uint8_t> base_png = encode_variant(0);
  const std::vector<double> dabs = diagonal_dabs(400, size * 0.6);
  std::printf("commit latency: %d x %d document (photo layer + paint layer), %s sync per commit; stroke = 400 dabs of a "
              "100 px brush, fill = 3000 x 2000 rect, adjust = hue/saturation of the whole photo layer, paste = %d x %d "
              "RGBA (%.1f MiB PNG, new pixels each time); each commit is undone (not timed) before the next; "
              "started = the commit began a compaction, overlapped = a compaction was running when it began, pack shrank "
              "= the base tile pack shrank during it, plain = none of these; every request carries an idempotency_key\n",
              size, size, b.journal.commit_sync() == Durability::Device ? "F_FULLFSYNC" : "fsync", side, side,
              static_cast<double>(base_png.size()) / 1048576.0);
  std::fflush(stdout);
  int n = 0;
  for (int depth : {8, 16}) {
    const std::string doc =
        b.call("document.create", {{"name", "latency"}, {"width", size}, {"height", size}, {"background", "white"}})
            .response["result"]["document_id"];
    std::uint64_t rev = 0;
    auto commit = [&](Json ops, const std::vector<std::uint8_t> &bin) {
      Json tx = b.tx(rev, std::move(ops));
      tx["document_id"] = doc;
      const std::string key = "latency-" + doc + "-" + std::to_string(rev);
      tx["transaction_id"] = key;
      Bench::Result r = b.call("edit.commit", {{"document_id", doc}, {"transaction", tx}}, bin, key);
      ++rev;
      return r;
    };
    commit(Json::array({Json{{"op", "image.place"},
                             {"args", {{"name", "Photo"}, {"x", 0}, {"y", 0}, {"binary_index", 0}}}}}),
           base_png);
    commit(Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}), {});
    if (depth == 16) {
      commit(Json::array({Json{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"depth", 16}}}}}), {});
    }
    const Json nodes = b.call("document.snapshot", {{"document_id", doc}}).response["result"]["nodes"];
    std::string photo_layer;
    std::string paint;
    for (const Json &node : nodes) {
      if (node["name"] == "Photo") {
        photo_layer = node["id"];
      } else if (node["name"] == "Paint") {
        paint = node["id"];
      }
    }
    std::map<std::string, std::vector<LatencySample>> samples;
    auto timed = [&](const std::string &what, Json ops, const std::vector<std::uint8_t> &bin) {
      const Document &d = b.kernel.documents().find(doc);
      const std::uintmax_t before = pack_bytes(b, doc);
      const std::uint64_t rotations = d.chain.rotations;
      LatencySample sample;
      sample.overlapped = compacting(d);
      sample.ms = commit(std::move(ops), bin).wall_ms;
      sample.shrank = pack_bytes(b, doc) < before;
      sample.rotated = d.chain.rotations != rotations;
      samples[what].push_back(sample);
      b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}, {}, "latency-undo-" + doc + "-" + std::to_string(rev));
      ++rev;
    };
    for (int round = 0; round < rounds; ++round) {
      for (int i = 0; i < 25; ++i) {
        timed("stroke", Json::array({stroke_op(paint, dabs, ++n % 200)}), {});
      }
      for (int i = 0; i < 10; ++i) {
        ++n;
        timed("fill",
              Json::array({Json{{"op", "fill.apply"},
                                {"target_id", paint},
                                {"args",
                                 {{"color", {n % 256, 90, 200, 255}},
                                  {"rect", {{"x", 37 * (n % 23)}, {"y", 29 * (n % 31)}, {"w", 3000}, {"h", 2000}}}}}}}),
              {});
      }
      for (int i = 0; i < 4; ++i) {
        ++n;
        timed("adjust",
              Json::array({Json{{"op", "adjust.apply"},
                                {"target_id", photo_layer},
                                {"args", {{"kind", "hue_saturation"}, {"hue", n % 360 - 180}, {"saturation", 40}, {"lightness", -20}}}}}),
              {});
      }
      if (depth == 8) {
        for (int i = 0; i < 3; ++i) {
          const std::vector<std::uint8_t> png = encode_variant(++n);
          timed("paste",
                Json::array({Json{{"op", "image.place"},
                                  {"args", {{"name", "Pasted"}, {"x", 0}, {"y", 0}, {"binary_index", 0}}}}}),
                png);
        }
      }
    }
    for (const char *what : {"stroke", "fill", "adjust", "paste"}) {
      if (samples.count(what) != 0) {
        print_latency(std::string(what) + (depth == 16 ? "16" : "8"), samples[what]);
      }
    }
    b.kernel.persistence().settle(b.kernel.documents().find(doc));
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    const DeviceFlushStats flushes = b.kernel.persistence().device_flushes(b.kernel.documents().find(doc));
    std::printf("idle device flush%s: %llu requests, %llu F_FULLFSYNC calls, %.2f ms each\n", depth == 16 ? " (16-bit)" : "",
                static_cast<unsigned long long>(flushes.requested), static_cast<unsigned long long>(flushes.calls),
                flushes.calls == 0 ? 0.0 : static_cast<double>(flushes.nanos) / 1e6 / static_cast<double>(flushes.calls));
    b.call("document.close", {{"document_id", doc}});
  }
  return 0;
}

int checkpoint_bench(Bench &b, int size, int strokes, double seconds) {
  std::string doc =
      b.call("document.create", {{"name", "checkpoint"}, {"width", size}, {"height", size}, {"background", "white"}})
          .response["result"]["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Json tx = b.tx(rev, std::move(ops));
    tx["document_id"] = doc;
    Json r = b.call("edit.commit", {{"document_id", doc}, {"transaction", tx}}).response["result"];
    rev = r["revision"];
    return r;
  };
  const Json made = commit(Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}));
  const std::string paint = made["snapshot"]["nodes"][1]["id"];
  std::mt19937 rng(11);
  std::uniform_real_distribution<double> pos(0.0, size);
  for (int i = 0; i < strokes; ++i) {
    std::vector<double> dabs;
    for (int k = 0; k < 40; ++k) {
      dabs.push_back(pos(rng));
      dabs.push_back(pos(rng));
    }
    commit(Json::array({stroke_op(paint, dabs, i % 200)}));
  }
  Document &d = b.kernel.documents().find(doc);
  b.kernel.persistence().set_compaction(1, 0.0);
  std::vector<double> rotation;
  std::vector<double> install;
  std::vector<double> held;
  const auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
  int n = 0;
  do {
    std::vector<double> dabs;
    for (int k = 0; k < 40; ++k) {
      dabs.push_back(pos(rng));
      dabs.push_back(pos(rng));
    }
    b.kernel.persistence().set_compaction(~0ull, 1e18);
    commit(Json::array({stroke_op(paint, dabs, ++n % 200)}));
    b.kernel.persistence().set_compaction(1, 0.0);
    const HeapState heap0 = heap_state();
    const auto t0 = Clock::now();
    b.kernel.persistence().checkpoint_quietly(d);
    rotation.push_back(ms_since(t0));
    const HeapState heap1 = heap_state();
    held.push_back((static_cast<double>(heap1.in_use) - static_cast<double>(heap0.in_use)) / 1024.0);
    const auto t1 = Clock::now();
    b.kernel.persistence().settle(d);
    install.push_back(ms_since(t1));
  } while (Clock::now() < end);
  std::printf("checkpoint %d x %d, %d strokes: base pack %.1f MiB; n=%zu; rotation on the calling thread p50=%.2f "
              "p95=%.2f max=%.2f ms; background install p50=%.1f p95=%.1f max=%.1f ms; heap held by the running "
              "compaction p50=%.0f KiB max=%.0f KiB\n",
              size, size, strokes, static_cast<double>(pack_bytes(b, doc)) / 1048576.0, rotation.size(),
              percentile(rotation, 0.5), percentile(rotation, 0.95), percentile(rotation, 1.0),
              percentile(install, 0.5), percentile(install, 0.95), percentile(install, 1.0), percentile(held, 0.5),
              percentile(held, 1.0));
  return 0;
}

int scratch_bench(Bench &b, int size) {
  ShapeSpec shape;
  shape.kind = ShapeLayerKind::RoundedRect;
  shape.x = size * 0.1;
  shape.y = size * 0.1;
  shape.w = size * 0.8;
  shape.h = size * 0.8;
  shape.radius = size * 0.05;
  shape.fill = {40, 90, 200};
  const double mib = 1024.0 * 1024.0;
  const double start = static_cast<double>(process_footprint()) / mib;
  {
    const Raster pixels = render_shape(shape, size, size, b.pool);
    LayerEffects::Source source;
    source.style_version = 1;
    const auto t0 = Clock::now();
    render_effects(pixels, nullptr, all_effects_style(), source, b.pool);
    std::printf("all effects %d x %d: %.1f ms\n", size, size, ms_since(t0));
    const auto t1 = Clock::now();
    feather_selection(*select_ellipse(0.0, b.pool), 250.0, b.pool);
    std::printf("feather 250 of a 4000 x 3000 ellipse: %.1f ms\n", ms_since(t1));
  }
  release_free_heap();
  const double before = static_cast<double>(process_footprint()) / mib;
  const std::size_t trimmed = trim_scratch(0);
  release_free_heap();
  const double after = static_cast<double>(process_footprint()) / mib;
  std::printf("footprint: start %.1f MiB, after the job and heap relief %.1f MiB, scratch freed %.1f MiB, "
              "after trim_scratch and heap relief %.1f MiB\n",
              start, before, static_cast<double>(trimmed) / mib, after);
  return 0;
}

WarpGrid warp_mesh(int n, const std::function<void(double, double, double &, double &)> &at) {
  WarpGrid grid;
  grid.cols = n;
  grid.rows = n;
  for (int k = 0; k <= n; ++k) {
    grid.us.push_back(static_cast<double>(k) / n);
    grid.vs.push_back(static_cast<double>(k) / n);
  }
  const int side = 3 * n + 1;
  for (int j = 0; j < side; ++j) {
    for (int i = 0; i < side; ++i) {
      double x = 0;
      double y = 0;
      at(static_cast<double>(i) / (side - 1), static_cast<double>(j) / (side - 1), x, y);
      grid.points.push_back(x);
      grid.points.push_back(y);
    }
  }
  return grid;
}

std::string warp_digest(const Raster &r, ThreadPool &pool) {
  const IRect c = r.canvas();
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(c.w) * static_cast<std::size_t>(c.h) * 4);
  read_pixels(r, c, bytes.data(), static_cast<std::size_t>(c.w) * 4, pool);
  for (int ty = 0; ty < r.tiles_y(); ++ty) {
    for (int tx = 0; tx < r.tiles_x(); ++tx) {
      const Tile *t = r.tile(tx, ty);
      const int fields[5] = {t ? 1 : 0, t ? t->bounds.x : 0, t ? t->bounds.y : 0, t ? t->bounds.w : 0,
                             t ? t->bounds.h : 0};
      const auto *raw = reinterpret_cast<const std::uint8_t *>(fields);
      bytes.insert(bytes.end(), raw, raw + sizeof(fields));
    }
  }
  return short_digest(bytes.data(), bytes.size());
}

int warp_bench(Bench &b, int iterations, const std::string &loop) {
  const int w = 3840;
  const int h = 2160;
  const double pi = 3.14159265358979323846;
  std::vector<std::uint8_t> px = photo_like(w, h);
  Raster photo(w, h);
  write_pixels(photo, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      if ((x / 96 + y / 64) % 3 == 0) {
        std::memset(px.data() + (static_cast<std::size_t>(y) * w + x) * 4, 0, 4);
      }
    }
  }
  Raster sparse(w, h);
  write_pixels(sparse, 0, 0, px.data(), w, h, static_cast<std::size_t>(w) * 4, b.pool);
  const auto wave = [&](double scale) {
    return [=](double s, double t, double &x, double &y) {
      x = w * (0.5 + scale * (s - 0.5) + 0.06 * std::sin(2 * pi * t));
      y = h * (0.5 + scale * (t - 0.5) + 0.08 * std::sin(2 * pi * s));
    };
  };
  const auto twist = [&](double s, double t, double &x, double &y) {
    const double dx = (s - 0.5) * w;
    const double dy = (t - 0.5) * h;
    const double r = std::hypot(dx, dy) / (0.5 * h);
    const double a = r < 1 ? 1.4 * (1 - r) * (1 - r) : 0.0;
    x = w * 0.5 + dx * std::cos(a) - dy * std::sin(a);
    y = h * 0.5 + dx * std::sin(a) + dy * std::cos(a);
  };
  const auto arc = [&](double s, double t, double &x, double &y) {
    x = w * s;
    y = h * (t - 0.25 * (1 - (2 * s - 1) * (2 * s - 1)) * (1 - 0.4 * t));
  };
  const struct {
    const char *key;
    const char *label;
    const Raster *src;
    WarpGrid grid;
  } cases[] = {
      {"warp-wave1", "warp wave 1x1 3840x2160", &photo, warp_mesh(1, wave(1.0))},
      {"warp-wave5", "warp wave 5x5 3840x2160", &photo, warp_mesh(5, wave(1.0))},
      {"warp-twist30", "warp twist 30x30 3840x2160", &photo, warp_mesh(30, twist)},
      {"warp-arc5", "warp arc 5x5 3840x2160", &photo, warp_mesh(5, arc)},
      {"warp-small5", "warp wave 5x5 at 55% 3840x2160", &photo, warp_mesh(5, wave(0.55))},
      {"warp-sparse5", "warp wave 5x5 sparse layer 3840x2160", &sparse, warp_mesh(5, wave(1.0))},
  };
  const IRect box{0, 0, w, h};
  for (const auto &c : cases) {
    if (!loop.empty() && loop != c.key) {
      continue;
    }
    Raster out;
    if (!loop.empty()) {
      for (int i = 0; i < iterations; ++i) {
        out = warp_grid_raster(*c.src, c.grid, box, b.pool);
      }
      std::printf("loop %s: %d iterations, digest %s\n", c.key, iterations, warp_digest(out, b.pool).c_str());
      return 0;
    }
    time_op(c.label, iterations, [&] { out = warp_grid_raster(*c.src, c.grid, box, b.pool); });
    const std::string digest = warp_digest(out, b.pool);
    std::printf("digest %-44s %s\n", c.label, digest.c_str());
    record_digest(c.label, digest);
  }
  if (!loop.empty()) {
    std::fprintf(stderr, "unknown loop %s\n", loop.c_str());
    return 2;
  }
  return 0;
}

int run(int argc, char **argv) {
  std::string loop;
  int iterations = 9;
  double seconds = 15;
  unsigned threads = 0;
  int size = 4096;
  std::string dump;
  std::string worker;
  bool fill_only = false;
  bool resize_only = false;
  bool transform_only = false;
  bool export_deep = false;
  bool selection_only = false;
  bool adjust_only = false;
  bool mask_only = false;
  bool styles_only = false;
  bool scratch_only = false;
  bool filter_only = false;
  bool seam_only = false;
  bool remove_only = false;
  bool warp_only = false;
  bool jobs_only = false;
  bool gate = false;
  bool latency_only = false;
  bool quick_only = false;
  bool object_only = false;
  std::string object_image;
  std::vector<std::string> packbits_files;
  std::vector<int> object_box;
  std::vector<std::string> worker_args;
  std::string commit_sync;
  bool device_flush = true;
  std::uint64_t history_budget = 0;
  int history_limit = 0;
  double hold = 0;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--loop" && i + 1 < argc) {
      loop = argv[++i];
    } else if (a == "--iterations" && i + 1 < argc) {
      iterations = std::atoi(argv[++i]);
    } else if (a == "--seconds" && i + 1 < argc) {
      seconds = std::atof(argv[++i]);
    } else if (a == "--threads" && i + 1 < argc) {
      threads = static_cast<unsigned>(std::atoi(argv[++i]));
    } else if (a == "--size" && i + 1 < argc) {
      size = std::atoi(argv[++i]);
    } else if (a == "--history-budget" && i + 1 < argc) {
      history_budget = static_cast<std::uint64_t>(std::atof(argv[++i]) * 1024.0 * 1024.0);
    } else if (a == "--history-limit" && i + 1 < argc) {
      history_limit = std::atoi(argv[++i]);
    } else if (a == "--hold" && i + 1 < argc) {
      hold = std::atof(argv[++i]);
    } else if (a == "--worker" && i + 1 < argc) {
      worker = argv[++i];
    } else if (a == "--fill") {
      fill_only = true;
    } else if (a == "--resize") {
      resize_only = true;
    } else if (a == "--transform") {
      transform_only = true;
    } else if (a == "--export-deep") {
      export_deep = true;
    } else if (a == "--selection") {
      selection_only = true;
    } else if (a == "--adjust") {
      adjust_only = true;
    } else if (a == "--mask") {
      mask_only = true;
    } else if (a == "--filter") {
      filter_only = true;
    } else if (a == "--seam") {
      seam_only = true;
    } else if (a == "--warp") {
      warp_only = true;
    } else if (a == "--remove") {
      remove_only = true;
    } else if (a == "--quick") {
      quick_only = true;
    } else if (a == "--object") {
      object_only = true;
    } else if (a == "--image" && i + 1 < argc) {
      object_image = argv[++i];
    } else if (a == "--box" && i + 4 < argc) {
      for (int k = 0; k < 4; ++k) {
        object_box.push_back(std::atoi(argv[++i]));
      }
    } else if (a == "--packbits" && i + 1 < argc) {
      while (i + 1 < argc && std::string(argv[i + 1]).rfind("--", 0) != 0) {
        packbits_files.push_back(argv[++i]);
      }
    } else if (a == "--jobs") {
      jobs_only = true;
    } else if (a == "--gate") {
      gate = true;
    } else if (a == "--json" && i + 1 < argc) {
      run_info().json_path = argv[++i];
    } else if (a == "--read-threads" && i + 1 < argc) {
      worker_args = {"--read-threads", argv[++i]};
    } else if (a == "--styles") {
      styles_only = true;
    } else if (a == "--scratch") {
      scratch_only = true;
    } else if (a == "--commit-latency") {
      latency_only = true;
    } else if (a == "--dump" && i + 1 < argc) {
      dump = argv[++i];
    } else if (a == "--device-flush" && i + 1 < argc &&
               (std::string(argv[i + 1]) == "on" || std::string(argv[i + 1]) == "off")) {
      device_flush = std::string(argv[++i]) == "on";
    } else if (a == "--commit-sync" && i + 1 < argc &&
               (std::string(argv[i + 1]) == "os" || std::string(argv[i + 1]) == "device")) {
      commit_sync = argv[++i];
    } else {
      std::fprintf(stderr,
                   "usage: editor-bench [--iterations N] [--threads N] [--size S] [--fill] [--resize] [--transform] "
                   "[--selection] [--quick] [--object [--image in.png] [--box x y w h]] [--adjust] [--mask] [--filter] [--seam] [--remove] [--warp] [--jobs [--read-threads N]] "
                   "[--export-deep] [--gate] [--json out.json] [--packbits file.psd...] [--scratch] [--commit-latency] "
                   "[--loop "
                   "stroke|smudge|composite|read|export|commit|flood|flood-unshared|flood-noisy|gradient|gradient-"
                   "stops|resize-down|"
                   "resize-up|canvas|transform-rotate|transform-scale|select-feather|select-wand|quick-disc|quick-sky|object-box|subject|"
                   "adjust-levels|adjust-hsl|checkpoint|remove|warp-wave1|warp-wave5|warp-twist30|warp-arc5|warp-small5|warp-sparse5 "
                   "--seconds S] [--dump export.png] [--commit-sync os|device] [--device-flush on|off] "
                   "[--history-budget MiB] [--history-limit N] [--hold S] "
                   "[--worker path]\n");
      return 2;
    }
  }
  if (!worker.empty() && jobs_only) {
    return jobs_bench(worker, iterations, worker_args);
  }
  if (!worker.empty()) {
    pipe_bench(worker, size, iterations, diagonal_dabs(2000, size));
    return 0;
  }
  Bench b(threads);
  b.kernel.persistence().set_device_flush(device_flush);
  run_info().threads = b.pool.threads();
  if (gate) {
    std::printf("editor-bench gate: %u threads\n", b.pool.threads());
    return gate_bench(b, iterations);
  }
  if (latency_only) {
    if (commit_sync == "device") {
      b.journal.set_commit_sync(Durability::Device);
    }
    return commit_latency_bench(b, size, iterations);
  }
  if (loop == "checkpoint") {
    return checkpoint_bench(b, size, iterations, seconds);
  }
  if (!commit_sync.empty()) {
    b.journal.set_commit_sync(commit_sync == "device" ? Durability::Device : Durability::Os);
  }
  if (fill_only || loop == "flood" || loop == "flood-unshared" || loop == "flood-noisy" ||
      loop.rfind("gradient", 0) == 0) {
    std::printf("editor-bench fill: %d x %d, %u threads\n", size, size, b.pool.threads());
    return fill_bench(b, size, iterations, loop, seconds);
  }
  if (resize_only || loop == "resize-down" || loop == "resize-up" || loop == "canvas") {
    std::printf("editor-bench resize: source %d x %d, %u threads\n", size, size, b.pool.threads());
    return resize_bench(b, size, iterations, loop, seconds);
  }
  if (selection_only || loop == "select-feather" || loop == "select-wand") {
    std::printf("editor-bench selection: %u threads\n", b.pool.threads());
    return selection_bench(b, iterations, loop, seconds);
  }
  if (quick_only || loop == "quick-disc" || loop == "quick-sky") {
    std::printf("editor-bench quick selection: %u threads\n", b.pool.threads());
    return quick_bench(b, iterations, loop, seconds);
  }
  if (!packbits_files.empty()) {
    return packbits_bench(b, packbits_files, iterations);
  }
  if (object_only || loop == "object-box" || loop == "subject") {
    std::printf("editor-bench object selection: %u threads\n", b.pool.threads());
    return object_bench(b, iterations, loop, seconds, object_image, object_box, dump);
  }
  if (scratch_only) {
    std::printf("editor-bench scratch: %d x %d, %u threads\n", size, size, b.pool.threads());
    return scratch_bench(b, size);
  }
  if (styles_only || loop == "style-all") {
    std::printf("editor-bench styles: %d x %d, %u threads\n", size, size, b.pool.threads());
    return style_bench(b, size, iterations, loop, seconds);
  }
  if (warp_only || loop.rfind("warp-", 0) == 0) {
    std::printf("editor-bench warp: %u threads\n", b.pool.threads());
    return warp_bench(b, iterations, loop);
  }
  if (remove_only || loop.rfind("remove", 0) == 0) {
    std::printf("editor-bench remove: %u threads\n", b.pool.threads());
    return remove_bench(b, iterations, loop, seconds, dump);
  }
  if (seam_only) {
    std::printf("editor-bench seam: 1920 x 1080 photo-like, %u threads\n", b.pool.threads());
    return seam_bench(b, iterations);
  }
  if (filter_only) {
    std::printf("editor-bench filter: %u threads\n", b.pool.threads());
    return filter_bench(b, iterations);
  }
  if (mask_only) {
    std::printf("editor-bench mask: %u threads\n", b.pool.threads());
    return mask_bench(b, iterations);
  }
  if (adjust_only || loop == "adjust-levels" || loop == "adjust-hsl") {
    std::printf("editor-bench adjust: %u threads\n", b.pool.threads());
    return adjust_bench(b, iterations, loop, seconds);
  }
  if (loop == "journal-growth-off") {
    b.kernel.persistence().set_compaction(~0ull, 1e18);
    std::printf("editor-bench journal (no compaction): %d x %d, %u threads\n", size, size, b.pool.threads());
    return journal_bench(b, size, iterations, history_budget, history_limit, hold);
  }
  if (loop == "journal-growth") {
    std::printf("editor-bench journal: %d x %d, %u threads\n", size, size, b.pool.threads());
    return journal_bench(b, size, iterations, history_budget, history_limit, hold);
  }
  if (export_deep) {
    std::printf("editor-bench export: %d x %d, %u threads\n", size, size, b.pool.threads());
    return export_deep_bench(b, size, iterations, loop, seconds);
  }
  if (transform_only || loop == "transform-rotate" || loop == "transform-scale") {
    std::printf("editor-bench transform: %d x %d, %u threads\n", size, size, b.pool.threads());
    return transform_bench(b, size, iterations, loop, seconds);
  }
  std::printf("editor-bench: %d x %d, %u threads, journal in %s\n", size, size, b.pool.threads(), b.dir.c_str());

  auto t_setup = Clock::now();
  FiveLayerDoc five = five_layer_document(b, size);
  const std::vector<std::uint8_t> &photo = five.photo;
  const std::string &doc = five.doc;
  const std::string &bg = five.bg;
  const std::string &paint = five.paint;
  std::uint64_t rev = five.rev;
  std::printf("setup %.0f ms (photo PNG %zu bytes)\n", ms_since(t_setup), five.png_bytes);

  std::vector<double> dabs = diagonal_dabs(2000, size);

  if (!loop.empty()) {
    auto end = Clock::now() + std::chrono::milliseconds(static_cast<long long>(seconds * 1000));
    int n = 0;
    Raster scratch(size, size);
    StrokeParams params;
    params.size = 100;
    params.hardness = 0.8f;
    params.color = {{200, 80, 100}};
    for (double d : dabs) {
      params.dabs.push_back(static_cast<float>(d));
    }
    while (Clock::now() < end) {
      if (loop == "stroke") {
        Raster r = scratch;
        apply_stroke(r, params, b.pool);
      } else if (loop == "smudge") {
        StrokeParams smudge = params;
        smudge.smudge = true;
        smudge.size = 225.0f;
        smudge.opacity = 0.87f;
        smudge.dabs.clear();
        for (float t = 0.0f; t < static_cast<float>(size) * 0.4f; t += 11.25f) {
          smudge.dabs.push_back(t);
          smudge.dabs.push_back(t);
        }
        Raster r = scratch;
        auto t0 = Clock::now();
        apply_stroke(r, smudge, b.pool);
        if (n == 0) {
          std::printf("smudge %zu dabs %.1f ms\n", smudge.dabs.size() / 2, ms_since(t0));
        }
      } else if (loop == "commit") {
        Bench::Result done =
            b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, {stroke_op(paint, dabs, n % 200)})}});
        ++rev;
        Bench::Result undone = b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
        ++rev;
        if (!done.response.value("ok", false) || !undone.response.value("ok", false)) {
          std::fprintf(stderr, "commit loop failed: %s %s\n", done.response.dump().c_str(),
                       undone.response.dump().c_str());
          return 1;
        }
      } else if (loop == "composite") {
        b.call("composite.read", {{"document_id", doc}, {"rect", {{"x", 0}, {"y", 0}, {"w", size}, {"h", size}}}});
      } else if (loop == "read") {
        b.call("layer.read",
               {{"document_id", doc}, {"layer_id", bg}, {"rect", {{"x", 0}, {"y", 0}, {"w", size}, {"h", size}}}});
      } else if (loop == "export") {
        b.call("document.export_png", {{"document_id", doc}});
      } else {
        std::fprintf(stderr, "unknown loop %s\n", loop.c_str());
        return 2;
      }
      ++n;
    }
    std::printf("loop %s: %d iterations\n", loop.c_str(), n);
    return 0;
  }

  {
    std::vector<double> wall;
    StrokeParams params;
    params.size = 100;
    params.hardness = 0.8f;
    params.color = {{200, 80, 100}};
    for (double d : dabs) {
      params.dabs.push_back(static_cast<float>(d));
    }
    Raster base(size, size);
    for (int i = 0; i < iterations; ++i) {
      Raster r = base;
      auto t0 = Clock::now();
      apply_stroke(r, params, b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator apply_stroke (empty layer)", wall, wall);
    StrokeParams dual = params;
    dual.has_dual = true;
    dual.dual.size = 15.0f;
    for (std::size_t i = 0; i + 1 < params.dabs.size(); i += 2) {
      for (int k = 0; k < 2; ++k) {
        const float j = static_cast<float>((i * 7 + static_cast<std::size_t>(k) * 13) % 61) - 30.0f;
        dual.dual.dabs.push_back(params.dabs[i] + j);
        dual.dual.dabs.push_back(params.dabs[i + 1] - j * 0.7f);
      }
    }
    wall.clear();
    for (int i = 0; i < iterations; ++i) {
      Raster r = base;
      auto t0 = Clock::now();
      apply_stroke(r, dual, b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator apply_stroke + dual brush 15 px x2 (empty layer)", wall, wall);
    Raster filled(size, size);
    fill_raw(filled, {{10, 20, 30, 255}});
    wall.clear();
    for (int i = 0; i < iterations; ++i) {
      Raster r = filled;
      auto t0 = Clock::now();
      apply_stroke(r, params, b.pool);
      wall.push_back(ms_since(t0));
    }
    print("operator apply_stroke (opaque layer, COW)", wall, wall);
  }
  {
    std::vector<double> wall;
    std::vector<double> worker;
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r = b.call(
          "edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, {stroke_op(paint, dabs, (i * 20) % 200)})}});
      ++rev;
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
    }
    print("edit.commit stroke.apply 2000 dabs", wall, worker);
  }
  {
    std::vector<double> wall;
    std::vector<double> worker;
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r = b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
      ++rev;
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
    }
    print("edit.undo of that stroke", wall, worker);
  }
  {
    std::vector<double> wall;
    std::vector<double> worker;
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r =
          b.call("composite.read", {{"document_id", doc}, {"rect", {{"x", 0}, {"y", 0}, {"w", size}, {"h", size}}}});
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
    }
    print("composite.read full, 5 layers", wall, worker);
  }
  {
    std::vector<double> wall;
    std::vector<double> worker;
    for (int i = 0; i < iterations; ++i) {
      Bench::Result r =
          b.call("layer.read",
                 {{"document_id", doc}, {"layer_id", bg}, {"rect", {{"x", 0}, {"y", 0}, {"w", size}, {"h", size}}}});
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
    }
    print("layer.read full layer", wall, worker);
  }
  {
    std::vector<double> wall;
    std::vector<double> worker;
    std::size_t bytes = 0;
    for (int i = 0; i < std::max(3, iterations / 3); ++i) {
      Bench::Result r = b.call("document.export_png", {{"document_id", doc}});
      wall.push_back(r.wall_ms);
      worker.push_back(r.response["worker_ms"].get<double>());
      bytes = r.binary.size;
      if (!dump.empty() && i == 0) {
        std::ofstream file(dump, std::ios::binary);
        file.write(reinterpret_cast<const char *>(r.binary.bytes()), static_cast<std::streamsize>(r.binary.size));
      }
    }
    print("document.export_png (5 layers, photo-like)", wall, worker);
    std::printf("  export size %zu bytes\n", bytes);
  }
  {
    std::vector<double> wall;
    for (int i = 0; i < 3; ++i) {
      auto t0 = Clock::now();
      std::vector<std::uint8_t> png =
          to_vector(encode_png_stb(photo.data(), size, size, static_cast<std::size_t>(size) * 4));
      wall.push_back(ms_since(t0));
    }
    print("reference: stb_image_write PNG of the photo layer", wall, wall);
  }
  for (int level : {1, 3, 6}) {
    std::vector<double> wall;
    PngTimings t;
    std::size_t bytes = 0;
    for (int i = 0; i < 3; ++i) {
      auto t0 = Clock::now();
      std::vector<std::uint8_t> png =
          to_vector(encode_png_level(photo.data(), size, size, static_cast<std::size_t>(size) * 4, &b.pool, level, &t));
      wall.push_back(ms_since(t0));
      bytes = png.size();
    }
    char name[96];
    std::snprintf(name, sizeof(name), "encode_png photo layer, zlib level %d", level);
    print(name, wall, wall);
    std::printf("  %zu bytes; last run: filter %.1f ms, deflate %.1f ms, assemble %.1f ms\n", bytes, t.filter_ms,
                t.deflate_ms, t.assemble_ms);
  }
  return 0;
}

namespace editor {
int photomerge_bench(int argc, char **argv);
}

int main(int argc, char **argv) {
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--photomerge") {
      return editor::photomerge_bench(argc, argv);
    }
  }
  const Json load_start = loadavg_json();
  run_info().next_load = load1();
  int code = 0;
  try {
    code = run(argc, argv);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "editor-bench: %s\n", e.what());
    return 1;
  }
  if (code == 0 && !run_info().json_path.empty()) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (!write_json(args, load_start)) {
      std::fprintf(stderr, "editor-bench: cannot write %s\n", run_info().json_path.c_str());
      return 1;
    }
  }
  return code;
}
