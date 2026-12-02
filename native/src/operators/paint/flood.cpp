#include "editor/operators/paint/flood.hpp"
#include "editor/operators/selection/selection.hpp"

#include "editor/base/scratch.hpp"
#include "editor/base/tile_grid.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <tuple>

namespace editor {

namespace {

enum class Kind : std::uint8_t { Unknown, Empty, AllMatch, AllFilled, Mixed };

constexpr std::uint8_t kMatch = 1;
constexpr std::uint8_t kFilled = 2;
constexpr int kLast = kTileSize - 1;
constexpr std::size_t kTilePixels = static_cast<std::size_t>(kTileSize) * kTileSize;

struct Seed {
  bool vertical = false;
  int pos = 0;
  int lo = 0;
  int hi = 0;
};

struct Outgoing {
  std::size_t tile = 0;
  Seed seed;
};

struct FloodTile {
  Kind kind = Kind::Unknown;
  bool any = false;
  bool queued = false;
  IRect sub;
  std::unique_ptr<std::uint8_t[]> state;
  std::vector<Seed> inbox;
};

struct Flood {
  const Raster *raster = nullptr;
  const std::vector<CompositeLayer> *composite = nullptr;
  IRect region;
  Rgba8 ref{{0, 0, 0, 0}};
  int tolerance = 0;
  std::uint8_t hit = kMatch;
  std::vector<FloodTile> tiles;

  int tiles_x() const { return raster->tiles_x(); }
  int tiles_y() const { return raster->tiles_y(); }
  std::size_t index(int tx, int ty) const {
    return static_cast<std::size_t>(ty) * static_cast<std::size_t>(tiles_x()) + static_cast<std::size_t>(tx);
  }
};

constexpr double kAntialiasFeather = 0.6;

class OverMemo {
public:
  explicit OverMemo(const Rgba8 &color, BlendMode blend = BlendMode::Normal)
      : src_{unorm8(color[0]), unorm8(color[1]), unorm8(color[2])}, as_(unorm8(color[3])),
        opaque_(color[3] == 255 && blend == BlendMode::Normal), blend_(blend) {
    std::memcpy(&color_, color.data(), 4);
  }

  void apply_masked(std::uint8_t *d, std::uint8_t m, int x, int y) {
    if (m == 255) {
      apply(d, x, y);
      return;
    }
    put(d, as_ * unorm8(m), x, y);
  }

  void apply(std::uint8_t *d, int x, int y) {
    if (opaque_) {
      std::memcpy(d, &color_, 4);
      return;
    }
    if (blend_ == BlendMode::Dissolve) {
      put(d, as_, x, y);
      return;
    }
    std::uint32_t in;
    std::memcpy(&in, d, 4);
    if (valid_ && in == last_in_) {
      std::memcpy(d, &last_out_, 4);
      return;
    }
    put(d, as_, x, y);
    std::memcpy(&last_out_, d, 4);
    last_in_ = in;
    valid_ = true;
  }

  void put(std::uint8_t *d, float as, int x, int y) {
    if (blend_ == BlendMode::Normal) {
      over_pixel(d, src_, as);
      return;
    }
    float rgb[3] = {unorm8(d[0]), unorm8(d[1]), unorm8(d[2])};
    float a = unorm8(d[3]);
    composite_pixel(blend_, rgb, a, src_, as, 1.0f, x, y);
    d[0] = quantize8(rgb[0]);
    d[1] = quantize8(rgb[1]);
    d[2] = quantize8(rgb[2]);
    d[3] = quantize8(a);
  }

private:
  float src_[3];
  float as_;
  bool opaque_;
  std::uint32_t color_ = 0;
  std::uint32_t last_in_ = 0;
  std::uint32_t last_out_ = 0;
  bool valid_ = false;
  BlendMode blend_ = BlendMode::Normal;
};

inline std::uint8_t absdiff(std::uint8_t a, std::uint8_t b) { return static_cast<std::uint8_t>(a > b ? a - b : b - a); }

int match_row(const std::uint8_t *__restrict px, int n, const Rgba8 &ref, std::uint8_t tolerance, std::uint8_t hit,
              std::uint8_t *__restrict out) {
  const std::uint8_t r0 = ref[0];
  const std::uint8_t r1 = ref[1];
  const std::uint8_t r2 = ref[2];
  const std::uint8_t r3 = ref[3];
  int count = 0;
  for (int i = 0; i < n; ++i) {
    const std::uint8_t *p = px + static_cast<std::size_t>(i) * 4;
    std::uint8_t m =
        std::max(std::max(absdiff(p[0], r0), absdiff(p[1], r1)), std::max(absdiff(p[2], r2), absdiff(p[3], r3)));
    std::uint8_t ok = m <= tolerance ? 1 : 0;
    out[i] = static_cast<std::uint8_t>(ok * hit);
    count += ok;
  }
  return count;
}

void compute_tile(Flood &f, std::size_t index) {
  FloodTile &t = f.tiles[index];
  const Raster &raster = *f.raster;
  int tx = static_cast<int>(index % static_cast<std::size_t>(f.tiles_x()));
  int ty = static_cast<int>(index / static_cast<std::size_t>(f.tiles_x()));
  t.sub = intersect(raster.tile_rect(tx, ty), f.region);
  if (t.sub.empty()) {
    t.kind = Kind::Empty;
    return;
  }
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  const std::size_t local =
      static_cast<std::size_t>(t.sub.y - oy) * kTileStride + static_cast<std::size_t>(t.sub.x - ox) * 4;
  const std::uint8_t *src = nullptr;
  thread_local ScratchBuffer<std::uint8_t> composed_buffer;
  ScratchLease<std::uint8_t> composed(composed_buffer);
  if (f.composite) {
    composed.resize(kTileBytes);
    composite_tile(*f.composite, tx, ty, t.sub, composed.data() + local, kTileStride);
    src = composed.data();
  } else if (const Tile *tile = raster.tile(tx, ty)) {
    src = tile->px;
  }
  const Kind all = f.hit == kFilled ? Kind::AllFilled : Kind::AllMatch;
  if (!src) {
    bool match = std::max(std::max(f.ref[0], f.ref[1]), std::max(f.ref[2], f.ref[3])) <= f.tolerance;
    t.kind = match ? all : Kind::Empty;
    return;
  }
  thread_local ScratchBuffer<std::uint8_t> scratch_buffer;
  ScratchLease<std::uint8_t> scratch(scratch_buffer);
  scratch.resize(kTilePixels);
  const std::uint8_t tol = static_cast<std::uint8_t>(f.tolerance);
  std::int64_t count = 0;
  for (int y = t.sub.y; y < t.sub.bottom(); ++y) {
    std::size_t row = static_cast<std::size_t>(y - oy);
    count += match_row(src + row * kTileStride + static_cast<std::size_t>(t.sub.x - ox) * 4, t.sub.w, f.ref, tol, f.hit,
                       scratch.data() + row * kTileSize + static_cast<std::size_t>(t.sub.x - ox));
  }
  if (count == 0) {
    t.kind = Kind::Empty;
    return;
  }
  if (count == static_cast<std::int64_t>(t.sub.w) * t.sub.h) {
    t.kind = all;
    return;
  }
  t.kind = Kind::Mixed;
  t.any = f.hit == kFilled;
  t.state = std::make_unique<std::uint8_t[]>(kTilePixels);
  for (int y = t.sub.y; y < t.sub.bottom(); ++y) {
    std::size_t off = static_cast<std::size_t>(y - oy) * kTileSize + static_cast<std::size_t>(t.sub.x - ox);
    std::memcpy(t.state.get() + off, scratch.data() + off, static_cast<std::size_t>(t.sub.w));
  }
}

bool seed_hits(const Seed &s, const IRect &l) {
  if (s.vertical) {
    return s.pos >= l.x && s.pos < l.right() && std::max(s.lo, l.y) <= std::min(s.hi, l.bottom() - 1);
  }
  return s.pos >= l.y && s.pos < l.bottom() && std::max(s.lo, l.x) <= std::min(s.hi, l.right() - 1);
}

void emit_full(const Flood &f, int tx, int ty, const IRect &l, std::vector<Outgoing> &out) {
  if (l.x == 0 && tx > 0) {
    out.push_back({f.index(tx - 1, ty), Seed{true, kLast, l.y, l.bottom() - 1}});
  }
  if (l.right() == kTileSize && tx + 1 < f.tiles_x()) {
    out.push_back({f.index(tx + 1, ty), Seed{true, 0, l.y, l.bottom() - 1}});
  }
  if (l.y == 0 && ty > 0) {
    out.push_back({f.index(tx, ty - 1), Seed{false, kLast, l.x, l.right() - 1}});
  }
  if (l.bottom() == kTileSize && ty + 1 < f.tiles_y()) {
    out.push_back({f.index(tx, ty + 1), Seed{false, 0, l.x, l.right() - 1}});
  }
}

void scan_mixed(Flood &f, std::size_t index, const std::vector<Seed> &seeds, std::vector<Outgoing> &out) {
  FloodTile &t = f.tiles[index];
  int tx = static_cast<int>(index % static_cast<std::size_t>(f.tiles_x()));
  int ty = static_cast<int>(index / static_cast<std::size_t>(f.tiles_x()));
  std::uint8_t *s = t.state.get();
  thread_local ScratchBuffer<std::uint32_t> stack_buffer;
  ScratchLease<std::uint32_t> stack(stack_buffer);
  stack.clear();
  auto push = [&](int x, int y) {
    stack.push_back((static_cast<std::uint32_t>(y) << 16) | static_cast<std::uint32_t>(x));
  };
  auto push_runs = [&](int y, int lo, int hi) {
    const std::uint8_t *row = s + static_cast<std::size_t>(y) * kTileSize;
    int x = lo;
    while (x <= hi) {
      if (row[x] == kMatch) {
        push(x, y);
        while (x <= hi && row[x] == kMatch) {
          ++x;
        }
      } else {
        ++x;
      }
    }
  };
  for (const Seed &sd : seeds) {
    if (sd.vertical) {
      for (int y = sd.lo; y <= sd.hi; ++y) {
        if (s[static_cast<std::size_t>(y) * kTileSize + static_cast<std::size_t>(sd.pos)] == kMatch) {
          push(sd.pos, y);
        }
      }
    } else {
      push_runs(sd.pos, sd.lo, sd.hi);
    }
  }
  const bool has_left = tx > 0;
  const bool has_right = tx + 1 < f.tiles_x();
  const bool has_up = ty > 0;
  const bool has_down = ty + 1 < f.tiles_y();
  while (!stack.empty()) {
    std::uint32_t v = stack.back();
    stack.pop_back();
    int y = static_cast<int>(v >> 16);
    int x = static_cast<int>(v & 0xffffu);
    std::uint8_t *row = s + static_cast<std::size_t>(y) * kTileSize;
    if (row[x] != kMatch) {
      continue;
    }
    int xl = x;
    while (xl > 0 && row[xl - 1] == kMatch) {
      --xl;
    }
    int xr = x;
    while (xr < kLast && row[xr + 1] == kMatch) {
      ++xr;
    }
    std::memset(row + xl, kFilled, static_cast<std::size_t>(xr - xl + 1));
    t.any = true;
    if (xl == 0 && has_left) {
      out.push_back({f.index(tx - 1, ty), Seed{true, kLast, y, y}});
    }
    if (xr == kLast && has_right) {
      out.push_back({f.index(tx + 1, ty), Seed{true, 0, y, y}});
    }
    if (y > 0) {
      push_runs(y - 1, xl, xr);
    } else if (has_up) {
      out.push_back({f.index(tx, ty - 1), Seed{false, kLast, xl, xr}});
    }
    if (y < kLast) {
      push_runs(y + 1, xl, xr);
    } else if (has_down) {
      out.push_back({f.index(tx, ty + 1), Seed{false, 0, xl, xr}});
    }
  }
}

void process_tile(Flood &f, std::size_t index, std::vector<Outgoing> &out) {
  FloodTile &t = f.tiles[index];
  if (t.kind == Kind::Unknown) {
    compute_tile(f, index);
  }
  std::vector<Seed> seeds = std::move(t.inbox);
  t.inbox.clear();
  int tx = static_cast<int>(index % static_cast<std::size_t>(f.tiles_x()));
  int ty = static_cast<int>(index / static_cast<std::size_t>(f.tiles_x()));
  if (t.kind == Kind::AllMatch) {
    IRect l = local_of(t.sub, tx, ty);
    for (const Seed &sd : seeds) {
      if (seed_hits(sd, l)) {
        t.kind = Kind::AllFilled;
        emit_full(f, tx, ty, l, out);
        break;
      }
    }
  } else if (t.kind == Kind::Mixed) {
    scan_mixed(f, index, seeds, out);
  }
}

void run_contiguous(Flood &f, int x, int y, ThreadPool &pool) {
  std::size_t start = f.index(x / kTileSize, y / kTileSize);
  int lx = x % kTileSize;
  f.tiles[start].inbox.push_back(Seed{false, y % kTileSize, lx, lx});
  std::vector<std::size_t> active{start};
  std::vector<std::vector<Outgoing>> outs;
  while (!active.empty()) {
    outs.resize(active.size());
    for (auto &o : outs) {
      o.clear();
    }
    if (active.size() == 1) {
      process_tile(f, active[0], outs[0]);
    } else {
      pool.parallel_for(active.size(), [&](std::size_t i) { process_tile(f, active[i], outs[i]); });
    }
    for (std::size_t i : active) {
      f.tiles[i].queued = false;
    }
    std::vector<std::size_t> next;
    for (std::size_t i = 0; i < active.size(); ++i) {
      for (const Outgoing &o : outs[i]) {
        FloodTile &t = f.tiles[o.tile];
        if (t.kind == Kind::Empty || t.kind == Kind::AllFilled) {
          continue;
        }
        t.inbox.push_back(o.seed);
        if (!t.queued) {
          t.queued = true;
          next.push_back(o.tile);
        }
      }
    }
    active.swap(next);
  }
}

void run_global(Flood &f, ThreadPool &pool) {
  parallel_tiles(pool, tile_range(f.region), [&](int tx, int ty, std::size_t) { compute_tile(f, f.index(tx, ty)); });
}

struct Group {
  TilePtr source;
  IRect local;
  TilePtr result;
};

struct FillJob {
  std::size_t tile = 0;
  int group = -1;
  const MaskTile *mask = nullptr;
};

void select_row(std::uint8_t *__restrict px, const std::uint8_t *__restrict mask, int x0, int x1, const Rgba8 &color) {
  const std::uint8_t c0 = color[0];
  const std::uint8_t c1 = color[1];
  const std::uint8_t c2 = color[2];
  const std::uint8_t c3 = color[3];
  for (int x = x0; x < x1; ++x) {
    bool hit = mask[x] == kFilled;
    std::uint8_t *p = px + static_cast<std::size_t>(x) * 4;
    p[0] = hit ? c0 : p[0];
    p[1] = hit ? c1 : p[1];
    p[2] = hit ? c2 : p[2];
    p[3] = hit ? c3 : p[3];
  }
}

IRect masked_fill(const FloodTile &t, Tile &tile, const MaskTile &mask, int tx, int ty, const Rgba8 &color,
                  BlendMode blend) {
  const int ox = tx * kTileSize;
  const int oy = ty * kTileSize;
  OverMemo over(color, blend);
  const IRect local = {t.sub.x - ox, t.sub.y - oy, t.sub.w, t.sub.h};
  const std::uint8_t *state = t.kind == Kind::Mixed ? t.state.get() : nullptr;
  int x0 = kTileSize;
  int x1 = -1;
  int y0 = kTileSize;
  int y1 = -1;
  for (int y = local.y; y < local.bottom(); ++y) {
    const std::uint8_t *m = mask_row(mask, 0, y);
    const std::uint8_t *s = state ? state + static_cast<std::size_t>(y) * kTileSize : nullptr;
    std::uint8_t *prow = tile.px + static_cast<std::size_t>(y) * kTileStride;
    int first = -1;
    int last = -1;
    for (int x = local.x; x < local.right(); ++x) {
      if (m[x] == 0 || (s && s[x] != kFilled)) {
        continue;
      }
      over.apply_masked(prow + static_cast<std::size_t>(x) * 4, m[x], ox + x, oy + y);
      if (first < 0) {
        first = x;
      }
      last = x;
    }
    if (first >= 0) {
      x0 = std::min(x0, first);
      x1 = std::max(x1, last);
      y0 = std::min(y0, y);
      y1 = y;
    }
  }
  return x1 < 0 ? IRect{} : IRect{ox + x0, oy + y0, x1 - x0 + 1, y1 - y0 + 1};
}

bool masked_hits(const FloodTile &t, const MaskTile &mask, int tx, int ty) {
  const IRect local = intersect({t.sub.x - tx * kTileSize, t.sub.y - ty * kTileSize, t.sub.w, t.sub.h}, mask.bounds);
  const std::uint8_t *state = t.kind == Kind::Mixed ? t.state.get() : nullptr;
  for (int y = local.y; y < local.bottom(); ++y) {
    const std::uint8_t *m = mask_row(mask, 0, y);
    const std::uint8_t *s = state ? state + static_cast<std::size_t>(y) * kTileSize : nullptr;
    for (int x = local.x; x < local.right(); ++x) {
      if (m[x] != 0 && (!s || s[x] == kFilled)) {
        return true;
      }
    }
  }
  return false;
}

IRect apply_fill(Flood &f, Raster &raster, const Rgba8 &color, const Mask *mask, ThreadPool &pool, BlendMode blend) {
  const bool opaque = color[3] == 255 && blend == BlendMode::Normal;
  std::vector<FillJob> jobs;
  std::vector<Group> groups;
  std::map<std::tuple<const Tile *, int, int>, int> group_of;
  for (std::size_t i = 0; i < f.tiles.size(); ++i) {
    const FloodTile &t = f.tiles[i];
    bool filled = (t.kind == Kind::Mixed && t.any) || t.kind == Kind::AllFilled;
    if (!filled) {
      continue;
    }
    int tx = static_cast<int>(i % static_cast<std::size_t>(f.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(f.tiles_x()));
    const MaskTile *mt = nullptr;
    if (mask) {
      mt = mask->tile(tx, ty);
      if (!mt) {
        continue;
      }
      if (mt->uniform == 255) {
        mt = nullptr;
      }
    }
    if (t.kind == Kind::Mixed || mt) {
      jobs.push_back({i, -1, mt});
      continue;
    }
    IRect trect = raster.tile_rect(tx, ty);
    FillJob job{i, -1, nullptr};
    if (t.sub == trect && blend != BlendMode::Dissolve) {
      const TilePtr &src = raster.tile_ptr(tx, ty);
      auto key = std::make_tuple(src.get(), trect.w, trect.h);
      auto it = group_of.find(key);
      if (it == group_of.end()) {
        it = group_of.emplace(key, static_cast<int>(groups.size())).first;
        groups.push_back({src, {0, 0, trect.w, trect.h}, nullptr});
      }
      job.group = it->second;
    }
    jobs.push_back(job);
  }
  pool.parallel_for(groups.size(), [&](std::size_t g) {
    Group &group = groups[g];
    TilePtr tile = group.source ? clone_tile(*group.source) : make_zero_tile();
    OverMemo over(color, blend);
    for (int y = group.local.y; y < group.local.bottom(); ++y) {
      std::uint8_t *d =
          tile->px + static_cast<std::size_t>(y) * kTileStride + static_cast<std::size_t>(group.local.x) * 4;
      for (int x = 0; x < group.local.w; ++x, d += 4) {
        over.apply(d, x, y);
      }
    }
    if (!update_tile_bounds(*tile)) {
      group.result = std::move(tile);
    }
  });
  std::vector<IRect> boxes(jobs.size());
  pool.parallel_for(jobs.size(), [&](std::size_t k) {
    const FillJob &job = jobs[k];
    const FloodTile &t = f.tiles[job.tile];
    int tx = static_cast<int>(job.tile % static_cast<std::size_t>(f.tiles_x()));
    int ty = static_cast<int>(job.tile / static_cast<std::size_t>(f.tiles_x()));
    if (job.group >= 0) {
      raster.set_tile(tx, ty, groups[static_cast<std::size_t>(job.group)].result);
      boxes[k] = t.sub;
      return;
    }
    if (job.mask) {
      if (!masked_hits(t, *job.mask, tx, ty)) {
        return;
      }
      Tile &tile = raster.writable(tx, ty);
      boxes[k] = masked_fill(t, tile, *job.mask, tx, ty, color, blend);
      raster.finish(tx, ty);
      return;
    }
    const int ox = tx * kTileSize;
    const int oy = ty * kTileSize;
    Tile &tile = raster.writable(tx, ty);
    OverMemo over(color, blend);
    if (t.kind == Kind::AllFilled) {
      for (int y = t.sub.y; y < t.sub.bottom(); ++y) {
        std::uint8_t *d =
            tile.px + static_cast<std::size_t>(y - oy) * kTileStride + static_cast<std::size_t>(t.sub.x - ox) * 4;
        for (int x = 0; x < t.sub.w; ++x, d += 4) {
          over.apply(d, t.sub.x + x, y);
        }
      }
      boxes[k] = t.sub;
    } else {
      int x0 = kTileSize;
      int x1 = -1;
      int y0 = kTileSize;
      int y1 = -1;
      const std::uint8_t *s = t.state.get();
      for (int y = 0; y < kTileSize; ++y) {
        const std::uint8_t *mrow = s + static_cast<std::size_t>(y) * kTileSize;
        std::uint8_t *prow = tile.px + static_cast<std::size_t>(y) * kTileStride;
        int first = 0;
        while (first < kTileSize && mrow[first] != kFilled) {
          ++first;
        }
        if (first == kTileSize) {
          continue;
        }
        int last = kLast;
        while (mrow[last] != kFilled) {
          --last;
        }
        if (opaque) {
          select_row(prow, mrow, first, last + 1, color);
        } else {
          for (int x = first; x <= last; ++x) {
            if (mrow[x] == kFilled) {
              over.apply(prow + static_cast<std::size_t>(x) * 4, ox + x, oy + y);
            }
          }
        }
        x0 = std::min(x0, first);
        x1 = std::max(x1, last);
        y0 = std::min(y0, y);
        y1 = y;
      }
      if (x1 >= 0) {
        boxes[k] = {ox + x0, oy + y0, x1 - x0 + 1, y1 - y0 + 1};
      }
    }
    raster.finish(tx, ty);
  });
  groups.clear();
  IRect out;
  for (const IRect &b : boxes) {
    out = unite(out, b);
  }
  return out;
}

bool run_flood(Flood &f, const Raster &raster, const FloodParams &params, const std::vector<CompositeLayer> *composite,
               ThreadPool &pool) {
  const IRect canvas = raster.canvas();
  if (params.x < 0 || params.y < 0 || params.x >= canvas.w || params.y >= canvas.h) {
    return false;
  }
  f.raster = &raster;
  f.composite = composite;
  f.region = params.has_clip ? intersect(canvas, params.clip) : canvas;
  if (f.region.empty()) {
    return false;
  }
  f.ref = flood_reference(raster, composite, params.x, params.y, pool);
  f.tolerance = std::clamp(params.tolerance, 0, 255);
  f.hit = params.contiguous ? kMatch : kFilled;
  f.tiles.resize(raster.tile_count());
  if (params.contiguous) {
    if (params.x < f.region.x || params.x >= f.region.right() || params.y < f.region.y ||
        params.y >= f.region.bottom()) {
      return false;
    }
    run_contiguous(f, params.x, params.y, pool);
  } else {
    run_global(f, pool);
  }
  return true;
}

}

Rgba8 flood_reference(const Raster &raster, const std::vector<CompositeLayer> *composite, int x, int y,
                      ThreadPool &pool) {
  Rgba8 ref{{0, 0, 0, 0}};
  if (composite) {
    composite_region(*composite, {x, y, 1, 1}, ref.data(), 4, pool);
  } else if (const std::uint8_t *p = raster.pixel(x, y)) {
    std::memcpy(ref.data(), p, 4);
  }
  return ref;
}

IRect flood_fill(Raster &raster, const FloodParams &params, const std::vector<CompositeLayer> *composite,
                 ThreadPool &pool, const Mask *mask) {
  if (params.antialias) {
    FloodParams plain = params;
    plain.antialias = false;
    Coverage coverage;
    coverage.grid = flood_select(raster, plain, composite, pool);
    const SelectionPtr soft =
        apply_coverage(mask, coverage, kAntialiasFeather, mask ? SelectMode::Intersect : SelectMode::Replace, pool);
    FloodParams everywhere = plain;
    everywhere.tolerance = 255;
    everywhere.contiguous = false;
    return flood_fill(raster, everywhere, nullptr, pool, soft.get());
  }
  if (params.color[3] == 0) {
    return {};
  }
  Flood f;
  if (!run_flood(f, raster, params, composite, pool)) {
    return {};
  }
  return apply_fill(f, raster, params.color, mask, pool, params.blend);
}

Mask flood_select(const Raster &raster, const FloodParams &params, const std::vector<CompositeLayer> *composite,
                  ThreadPool &pool) {
  Mask out(raster.width(), raster.height());
  Flood f;
  if (!run_flood(f, raster, params, composite, pool)) {
    return out;
  }
  pool.parallel_for(f.tiles.size(), [&](std::size_t i) {
    const FloodTile &t = f.tiles[i];
    bool filled = (t.kind == Kind::Mixed && t.any) || t.kind == Kind::AllFilled;
    if (!filled) {
      return;
    }
    int tx = static_cast<int>(i % static_cast<std::size_t>(f.tiles_x()));
    int ty = static_cast<int>(i / static_cast<std::size_t>(f.tiles_x()));
    const IRect trect = raster.tile_rect(tx, ty);
    const IRect local{0, 0, trect.w, trect.h};
    if (t.kind == Kind::AllFilled && t.sub == trect && trect.w == kTileSize && trect.h == kTileSize) {
      out.set_tile(tx, ty, full_mask_tile());
      return;
    }
    auto tile = std::make_shared<MaskTile>();
    std::memset(tile->px, 0, kMaskTilePixels);
    const std::uint8_t *s = t.kind == Kind::Mixed ? t.state.get() : nullptr;
    const IRect sub{t.sub.x - tx * kTileSize, t.sub.y - ty * kTileSize, t.sub.w, t.sub.h};
    for (int y = sub.y; y < sub.bottom(); ++y) {
      std::uint8_t *d = tile->px + static_cast<std::size_t>(y) * kTileSize;
      const std::uint8_t *sr = s ? s + static_cast<std::size_t>(y) * kTileSize : nullptr;
      for (int x = sub.x; x < sub.right(); ++x) {
        d[x] = !sr || sr[x] == kFilled ? 255 : 0;
      }
    }
    out.set_tile(tx, ty, finish_mask_tile(std::move(tile), local));
  });
  return out;
}

}
