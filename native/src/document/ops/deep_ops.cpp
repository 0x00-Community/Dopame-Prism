#include "op_context.hpp"

#include "editor/args.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace editor {

namespace ops {

namespace {

bool same_frame(const OverflowPtr &a, const OverflowPtr &b) {
  if (!a || !b) {
    return !a && !b;
  }
  const IRect &x = a->frame;
  const IRect &y = b->frame;
  return x.x == y.x && x.y == y.y && x.w == y.w && x.h == y.h;
}

TilePtr rounded_tile(const Tile &hi, const Tile &lo) {
  TilePtr out = clone_tile(hi);
  for (std::size_t i = 0; i < kTileBytes; ++i) {
    const unsigned v = (static_cast<unsigned>(hi.px[i]) << 8) | lo.px[i];
    out->px[i] = static_cast<std::uint8_t>((v + 128u) / 257u);
  }
  update_tile_bounds(*out);
  return out;
}

IRect round_raster(Raster &hi, const Raster &lo, ThreadPool &pool) {
  std::vector<std::pair<int, int>> todo;
  for (int ty = 0; ty < hi.tiles_y(); ++ty) {
    for (int tx = 0; tx < hi.tiles_x(); ++tx) {
      if (hi.tile(tx, ty) && lo.tile(tx, ty) && !hi.shares_tile(lo, tx, ty)) {
        todo.emplace_back(tx, ty);
      }
    }
  }
  std::vector<TilePtr> out(todo.size());
  pool.parallel_for(todo.size(), [&](std::size_t i) {
    out[i] = rounded_tile(*hi.tile(todo[i].first, todo[i].second), *lo.tile(todo[i].first, todo[i].second));
  });
  IRect changed;
  for (std::size_t i = 0; i < todo.size(); ++i) {
    hi.set_tile(todo[i].first, todo[i].second, out[i]);
    changed = unite(changed, hi.tile_rect(todo[i].first, todo[i].second));
  }
  return changed;
}

void op_image_mode(OpContext &c, const Json &, const Json &args) {
  const std::int64_t depth = get_int(args, "depth");
  if (depth != 8 && depth != 16) {
    fail(StatusCode::Unsupported, "depth must be 8 or 16 bits per channel");
  }
  if (depth == c.state.depth) {
    c.warnings.push_back(c.prefix + "the document is already " + std::to_string(depth) + " bits per channel");
    return;
  }
  for (Layer &l : c.state.layers) {
    if (depth == 16) {
      l.low = l.raster;
      l.low_outside = l.outside;
      continue;
    }
    if (l.low.width() == l.raster.width() && l.low.height() == l.raster.height()) {
      const IRect changed = round_raster(l.raster, l.low, c.pool);
      if (!changed.empty()) {
        add_rect(c, l.id, changed);
      }
      if (l.outside && l.low_outside && same_frame(l.outside, l.low_outside)) {
        auto rounded = std::make_shared<Overflow>(*l.outside);
        round_raster(rounded->pixels, l.low_outside->pixels, c.pool);
        l.outside = std::move(rounded);
      }
    }
    l.low = Raster();
    l.low_outside = nullptr;
  }
  c.state.depth = static_cast<int>(depth);
}

}

bool low_twin_op(const Json &op) {
  const std::string name = op.value("op", "");
  if (name == "layer.translate" || name == "canvas.resize" || name == "canvas.crop") {
    return true;
  }
  if (name == "image.rotate") {
    const Json &args = op.contains("args") ? op.at("args") : Json::object();
    return args.is_object() && args.value("rotation", "") != "arbitrary";
  }
  return false;
}

LowTwin run_low_twin(OpContext &c, const Json &op, void (*apply)(OpContext &, const Json &)) {
  DocState shadow = c.state;
  for (Layer &l : shadow.layers) {
    l.raster = l.low;
    l.outside = l.low_outside;
  }
  PixelRects rects;
  PixelRects mask_rects;
  TouchedSet touched;
  std::vector<std::string> warnings;
  std::uint64_t ids = c.next_layer_id;
  OpContext s{c.doc, shadow, rects, mask_rects, touched, warnings, c.binaries, ids, c.pool, c.prefix};
  apply(s, op);
  LowTwin out;
  for (Layer &l : shadow.layers) {
    out.emplace(l.id, std::make_pair(std::move(l.raster), std::move(l.outside)));
  }
  return out;
}

void install_low_twin(DocState &state, LowTwin &twin) {
  for (Layer &l : state.layers) {
    auto it = twin.find(l.id);
    if (it == twin.end()) {
      continue;
    }
    l.low = std::move(it->second.first);
    l.low_outside = std::move(it->second.second);
  }
}

std::size_t reconcile_low(const DocState &before, DocState &after) {
  std::unordered_map<std::string, const Layer *> old;
  for (const Layer &l : before.layers) {
    old.emplace(l.id, &l);
  }
  std::size_t rederived = 0;
  for (Layer &l : after.layers) {
    auto it = old.find(l.id);
    const Layer *prev = it == old.end() ? nullptr : it->second;
    const bool sized = l.low.width() == l.raster.width() && l.low.height() == l.raster.height();
    const bool comparable = sized && prev && prev->raster.width() == l.raster.width() &&
                            prev->raster.height() == l.raster.height() && prev->low.width() == l.low.width() &&
                            prev->low.height() == l.low.height();
    if (!comparable) {
      if (!sized) {
        l.low = l.raster;
      }
    } else {
      for (int ty = 0; ty < l.raster.tiles_y(); ++ty) {
        for (int tx = 0; tx < l.raster.tiles_x(); ++tx) {
          if (!l.raster.shares_tile(prev->raster, tx, ty) && l.low.shares_tile(prev->low, tx, ty)) {
            l.low.set_tile(tx, ty, l.raster.tile_ptr(tx, ty));
            rederived += l.raster.tile(tx, ty) ? 1 : 0;
          }
        }
      }
    }
    const bool outside_moved = !prev || l.outside != prev->outside;
    const bool low_outside_kept = prev && l.low_outside == prev->low_outside;
    if (!same_frame(l.outside, l.low_outside) || (outside_moved && low_outside_kept)) {
      l.low_outside = l.outside;
    }
  }
  return rederived;
}

void add_deep_ops(OpTable &table) {
  table.insert(table.end(), {
                                {"image.mode", op_image_mode, false},
                            });
}

}

}
