#include "editor/document/history_memory.hpp"

#include "editor/operators/style/layer_style.hpp"

#include <algorithm>
#include <numeric>
#include <unordered_set>

namespace editor {

namespace {

constexpr std::uint64_t kMaskTileBytes = sizeof(MaskTile);

class TileLedger {
public:
  std::uint64_t claim(const DocState &state, const DocState *prev) {
    bytes_ = 0;
    for (std::size_t i = 0; i < state.layers.size(); ++i) {
      layer(state.layers[i], match(prev, i, state.layers[i].id));
    }
    mask(state.selection.get(), prev ? prev->selection.get() : nullptr);
    mask(state.last_selection.get(), prev ? prev->last_selection.get() : nullptr);
    for (const AlphaChannel &c : state.channels) {
      layer_mask(c.mask, nullptr);
    }
    return bytes_;
  }

private:
  static const Layer *match(const DocState *prev, std::size_t i, const std::string &id) {
    if (!prev) {
      return nullptr;
    }
    if (i < prev->layers.size() && prev->layers[i].id == id) {
      return &prev->layers[i];
    }
    const int at = find_layer(*prev, id);
    return at < 0 ? nullptr : &prev->layers[static_cast<std::size_t>(at)];
  }

  bool first(const void *p) { return p && seen_.insert(p).second; }

  void raster(const Raster &r, const Raster *prev) {
    const bool aligned = prev && prev->tiles_x() == r.tiles_x() && prev->tiles_y() == r.tiles_y();
    for (int ty = 0; ty < r.tiles_y(); ++ty) {
      for (int tx = 0; tx < r.tiles_x(); ++tx) {
        const Tile *t = r.tile(tx, ty);
        if (!t || (aligned && prev->tile(tx, ty) == t)) {
          continue;
        }
        if (first(t)) {
          bytes_ += kTileBytes;
        }
      }
    }
  }

  void mask(const Mask *m, const Mask *prev) {
    if (!m || m == prev || !first(m)) {
      return;
    }
    const bool aligned = prev && prev->tiles_x() == m->tiles_x() && prev->tiles_y() == m->tiles_y();
    for (int ty = 0; ty < m->tiles_y(); ++ty) {
      for (int tx = 0; tx < m->tiles_x(); ++tx) {
        const MaskTile *t = m->tile(tx, ty);
        if (!t || (aligned && prev->tile(tx, ty) == t)) {
          continue;
        }
        if (first(t)) {
          bytes_ += kMaskTileBytes;
        }
      }
    }
  }

  void layer_mask(const LayerMask &m, const LayerMask *prev) {
    mask(m.grid.get(), prev ? prev->grid.get() : nullptr);
    mask(m.shown.get(), prev ? prev->shown.get() : nullptr);
    if (m.outside && first(m.outside.get())) {
      mask(&m.outside->pixels, nullptr);
    }
  }

  void off_canvas(const OverflowPtr &o) {
    if (o && first(o.get())) {
      raster(o->pixels, nullptr);
    }
  }

  void effects(const LayerEffects *fx) {
    if (!fx || !first(fx)) {
      return;
    }
    for (const Raster *r : {&fx->shadow, &fx->stroke, &fx->gradient_fill, &fx->color_fill, &fx->pattern_fill, &fx->glow,
                            &fx->inner, &fx->inner_glow, &fx->satin, &fx->bevel_highlight, &fx->bevel_shadow}) {
      raster(*r, nullptr);
    }
    for (const auto &m : fx->more) {
      effects(m.get());
    }
  }

  void layer(const Layer &l, const Layer *prev) {
    raster(l.raster, prev ? &prev->raster : nullptr);
    raster(l.low, prev ? &prev->low : nullptr);
    off_canvas(l.outside);
    off_canvas(l.low_outside);
    if (l.mask) {
      layer_mask(*l.mask, prev && prev->mask ? &*prev->mask : nullptr);
    }
    effects(l.effects.get());
    if (l.smart && first(l.smart.get())) {
      raster(l.smart->source, nullptr);
    }
  }

  std::unordered_set<const void *> seen_;
  std::uint64_t bytes_ = 0;
};

}

std::uint64_t HistoryBytes::history() const { return std::accumulate(entries.begin(), entries.end(), parked); }

std::uint64_t HistoryBytes::freed_by(std::size_t drop) const {
  const std::size_t n = std::min(drop, entries.size());
  return std::accumulate(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(n), std::uint64_t{0});
}

HistoryBytes measure_history(const Document &doc) {
  HistoryBytes out;
  TileLedger ledger;
  const DocState *prev = &doc.state;
  out.document = ledger.claim(doc.state, nullptr);
  for (const auto &snap : doc.snapshots) {
    out.snapshots += ledger.claim(snap.second, prev);
    prev = &snap.second;
  }
  for (const HistoryEntry &e : doc.preview_redo) {
    out.parked += ledger.claim(e.after, prev);
    out.parked += ledger.claim(e.before, &e.after);
    prev = &e.before;
  }
  out.entries.assign(doc.history.size(), 0);
  for (std::size_t i = doc.history.size(); i-- > 0;) {
    const HistoryEntry &e = doc.history[i];
    out.entries[i] = ledger.claim(e.after, prev);
    out.entries[i] += ledger.claim(e.before, &e.after);
    prev = &e.before;
  }
  return out;
}

std::size_t drop_for_budget(const HistoryBytes &bytes, std::uint64_t budget) {
  std::uint64_t held = bytes.history();
  std::size_t drop = 0;
  while (held > budget && drop < bytes.entries.size()) {
    held -= bytes.entries[drop];
    ++drop;
  }
  return drop;
}

std::uint64_t default_history_budget(std::uint64_t physical) {
  constexpr std::uint64_t kMin = std::uint64_t{256} << 20;
  constexpr std::uint64_t kMax = std::uint64_t{8} << 30;
  constexpr std::uint64_t kUnknown = std::uint64_t{1} << 30;
  return physical == 0 ? kUnknown : std::clamp(physical / 8, kMin, kMax);
}

}
