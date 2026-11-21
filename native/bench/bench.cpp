#include "editor/brush.hpp"
#include "editor/journal.hpp"
#include "editor/kernel.hpp"
#include "editor/png_codec.hpp"
#include "editor/raster_ops.hpp"
#include "editor/service.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char **environ;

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

std::string temp_dir() {
  const char *tmp = std::getenv("TMPDIR");
  std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/editor-bench-XXXXXX";
  std::vector<char> buf(pattern.begin(), pattern.end());
  buf.push_back('\0');
  if (!mkdtemp(buf.data())) {
    std::perror("mkdtemp");
    std::exit(1);
  }
  return std::string(buf.data());
}

void remove_dir(const std::string &dir) {
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

struct Bench {
  ThreadPool pool;
  std::string dir = temp_dir();
  Journal journal{dir};
  Kernel kernel{pool, journal};
  Service service{kernel};
  int counter = 0;

  explicit Bench(unsigned threads) : pool(threads) {}
  ~Bench() {
    journal.close_all();
    remove_dir(dir);
  }

  struct Result {
    Json response;
    Blob binary;
    double wall_ms = 0;
  };

  Result call(const std::string &method, const Json &payload, const std::vector<std::uint8_t> &bin = {}) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "b" + std::to_string(++counter)},
             {"method", method},
             {"payload", payload}};
    InFrame in;
    in.json = req.dump();
    in.binary = bin;
    in.received = Clock::now();
    auto t0 = Clock::now();
    OutFrame out = service.handle(in);
    double wall = ms_since(t0);
    Result r{Json::parse(out.json), out.binary, wall};
    if (!r.response["ok"].get<bool>()) {
      std::fprintf(stderr, "bench call %s failed: %s\n", method.c_str(), out.json.c_str());
      std::exit(1);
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
}

struct PipeWorker {
  pid_t pid = -1;
  int to = -1;
  int from = -1;
  int counter = 0;

  bool start(const std::string &path, const std::string &data_dir) {
    int in_pipe[2];
    int out_pipe[2];
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0) {
      return false;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in_pipe[0], 0);
    posix_spawn_file_actions_adddup2(&actions, out_pipe[1], 1);
    posix_spawn_file_actions_addclose(&actions, in_pipe[1]);
    posix_spawn_file_actions_addclose(&actions, out_pipe[0]);
    std::vector<std::string> args = {path, "--data-dir", data_dir};
    std::vector<char *> argv;
    for (auto &a : args) {
      argv.push_back(&a[0]);
    }
    argv.push_back(nullptr);
    int rc = posix_spawn(&pid, path.c_str(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(in_pipe[0]);
    close(out_pipe[1]);
    to = in_pipe[1];
    from = out_pipe[0];
    return rc == 0;
  }

  Json call(const std::string &method, const Json &payload, const std::vector<std::uint8_t> &bin, double &round_ms,
            double &worker_ms, std::size_t &bin_size) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "p" + std::to_string(++counter)},
             {"method", method},
             {"payload", payload}};
    auto t0 = Clock::now();
    write_frame(to, req.dump(), bin.data(), bin.size());
    InFrame in;
    if (read_frame(from, in, kMaxJsonBytes, kMaxBinBytes) != ReadStatus::Ok) {
      std::fprintf(stderr, "pipe read failed\n");
      std::exit(1);
    }
    round_ms = ms_since(t0);
    Json r = Json::parse(in.json);
    worker_ms = r.value("worker_ms", 0.0);
    bin_size = in.binary.size();
    if (!r["ok"].get<bool>()) {
      std::fprintf(stderr, "pipe call %s failed: %s\n", method.c_str(), in.json.c_str());
      std::exit(1);
    }
    return r["result"];
  }

  int stop() {
    close(to);
    close(from);
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  }
};

void pipe_bench(const std::string &worker, int size, int iterations, const std::vector<double> &dabs) {
  PipeWorker w;
  std::string dir = temp_dir();
  if (!w.start(worker, dir)) {
    std::fprintf(stderr, "cannot start %s\n", worker.c_str());
    std::exit(1);
  }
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
  remove_dir(dir);
}

}

int main(int argc, char **argv) {
  std::string loop;
  int iterations = 9;
  double seconds = 15;
  unsigned threads = 0;
  int size = 4096;
  std::string dump;
  std::string worker;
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
    } else if (a == "--worker" && i + 1 < argc) {
      worker = argv[++i];
    } else if (a == "--dump" && i + 1 < argc) {
      dump = argv[++i];
    } else {
      std::fprintf(stderr, "usage: editor-bench [--iterations N] [--threads N] [--size S] [--loop stroke|composite|"
                           "read|export|commit --seconds S] [--dump export.png] [--worker path]\n");
      return 2;
    }
  }
  if (!worker.empty()) {
    pipe_bench(worker, size, iterations, diagonal_dabs(2000, size));
    return 0;
  }
  Bench b(threads);
  std::printf("editor-bench: %d x %d, %u threads, journal in %s\n", size, size, b.pool.threads(), b.dir.c_str());

  auto t_setup = Clock::now();
  std::vector<std::uint8_t> photo = photo_like(size, size);
  std::vector<std::uint8_t> photo_png =
      encode_png(photo.data(), size, size, static_cast<std::size_t>(size) * 4, &b.pool);
  Json snap = b.call("document.open_png", {{"name", "bench"}}, photo_png).response["result"];
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  Json made =
      b.call("edit.commit",
             {{"document_id", doc},
              {"transaction",
               b.tx(rev, {{{"op", "layer.create"}, {"args", {{"name", "Paint"}}}},
                          {{"op", "layer.create"}, {"args", {{"name", "Multiply"}, {"fill", {250, 200, 120, 160}}}}},
                          {{"op", "layer.create"}, {"args", {{"name", "Screen"}, {"fill", {20, 60, 140, 200}}}}},
                          {{"op", "layer.create"}, {"args", {{"name", "Overlay"}, {"fill", {128, 30, 220, 255}}}}}})}})
          .response["result"];
  rev = made["revision"];
  std::vector<std::string> ids;
  for (const Json &n : made["snapshot"]["nodes"]) {
    ids.push_back(n["id"]);
  }
  std::string paint = ids[1];
  b.call("edit.commit",
         {{"document_id", doc},
          {"transaction",
           b.tx(rev, {{{"op", "layer.blend.set"}, {"target_id", ids[2]}, {"args", {{"mode", "multiply"}}}},
                      {{"op", "layer.blend.set"}, {"target_id", ids[3]}, {"args", {{"mode", "screen"}}}},
                      {{"op", "layer.opacity.set"}, {"target_id", ids[3]}, {"args", {{"opacity", 0.7}}}},
                      {{"op", "layer.blend.set"}, {"target_id", ids[4]}, {"args", {{"mode", "overlay"}}}},
                      {{"op", "layer.opacity.set"}, {"target_id", ids[4]}, {"args", {{"opacity", 0.35}}}}})}});
  ++rev;
  std::printf("setup %.0f ms (photo PNG %zu bytes)\n", ms_since(t_setup), photo_png.size());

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
      } else if (loop == "commit") {
        b.call("edit.commit", {{"document_id", doc}, {"transaction", b.tx(rev, {stroke_op(paint, dabs, n % 200)})}});
        ++rev;
        b.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
        ++rev;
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
        FILE *f = std::fopen(dump.c_str(), "wb");
        if (f) {
          std::fwrite(r.binary.bytes(), 1, r.binary.size, f);
          std::fclose(f);
        }
      }
    }
    print("document.export_png (5 layers, photo-like)", wall, worker);
    std::printf("  export size %zu bytes\n", bytes);
  }
  {
    std::vector<double> wall;
    for (int i = 0; i < 3; ++i) {
      auto t0 = Clock::now();
      std::vector<std::uint8_t> png = encode_png_stb(photo.data(), size, size, static_cast<std::size_t>(size) * 4);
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
          encode_png_level(photo.data(), size, size, static_cast<std::size_t>(size) * 4, &b.pool, level, &t);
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
