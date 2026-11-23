#pragma once

#include "editor/adjust.hpp"
#include "editor/blend.hpp"
#include "editor/fill_layer.hpp"
#include "editor/geometry.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_style.hpp"
#include "editor/path.hpp"
#include "editor/selection.hpp"
#include "editor/shape.hpp"
#include "editor/tile_store.hpp"

#include "json.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>

namespace editor {

using Json = nlohmann::json;

struct Layer {
  std::string id;
  std::string name;
  bool visible = true;
  double opacity = 1.0;
  BlendMode blend = BlendMode::Normal;
  std::uint64_t generation = 0;
  Raster raster;
  std::optional<LayerMask> mask;
  std::optional<Json> text;
  std::uint64_t text_version = 0;
  bool group = false;
  bool pass_through = true;
  std::string parent;
  std::optional<AdjustParams> adjust; // an adjustment layer: no pixels, adjusts what is below it
  std::uint64_t adjust_version = 0;
  double fill = 1.0;               // fill opacity: scales the pixels but not the effects
  std::optional<LayerStyle> style; // layer style (protocol §5.12)
  std::uint64_t style_version = 0;
  std::shared_ptr<const LayerEffects> effects; // derived from pixels + mask + style by refresh_effects
  std::optional<ShapeSpec> shape;              // a shape layer: pixels rendered from this geometry
  std::uint64_t shape_version = 0;
  std::optional<FillLayerSpec> fill_layer; // a fill layer: pixels rendered over the canvas from this spec
  std::uint64_t fill_layer_version = 0;
  std::uint8_t locks = 0; // kLock* bits (protocol §5.14)
  // Clipping mask: drawn only where the base below it (the nearest unclipped sibling)
  // has pixels (protocol §6.3).
  bool clipped = false;
};

// Layer locks, Photoshop's four: transparent pixels, image pixels, position, all.
constexpr std::uint8_t kLockTransparent = 1;
constexpr std::uint8_t kLockPixels = 2;
constexpr std::uint8_t kLockPosition = 4;
constexpr std::uint8_t kLockAll = 8;

inline bool locked(const Layer &layer, std::uint8_t bit) { return (layer.locks & (bit | kLockAll)) != 0; }

// An alpha channel (Channels panel; protocol §5.15): 8-bit coverage, white = selected,
// stored like a layer mask (tiles plus the value of tiles that are not stored).
// Quick Mask mode is the channel with id kQuickMaskId while it lasts.
struct AlphaChannel {
  std::string id;
  std::string name;
  LayerMask mask;
};

inline const char *const kQuickMaskId = "Q";

struct DocState {
  int width = 0;
  int height = 0;
  std::vector<Layer> layers;
  SelectionPtr selection;
  std::uint64_t selection_generation = 0;
  SelectionPtr last_selection; // the selection Deselect removed, for Select > Reselect
  std::vector<AlphaChannel> channels;
  std::vector<PathItem> paths; // Paths panel order
};

// Keys of alpha-channel entries in PixelRects / journal mask records ("#" + channel id),
// so they never collide with layer ids.
inline std::string channel_key(const std::string &id) { return "#" + id; }

using PixelRects = std::map<std::string, IRect>;
using TouchedSet = std::set<std::string>;

struct HistoryEntry {
  std::string transaction_id;
  std::string label;
  std::string origin;
  std::uint64_t revision = 0;
  DocState before;
  DocState after;
  PixelRects pixel_rects;
  PixelRects mask_rects;
  TouchedSet touched;
};

struct Document {
  std::string id;
  std::string name;
  std::uint64_t revision = 0;
  std::uint64_t generation_clock = 0;
  DocState state;
  std::vector<HistoryEntry> history;
  std::size_t cursor = 0;
  std::unordered_set<std::string> packed;
  std::uint64_t compact_checked = 0; // pack size at the last compaction check
};

struct Affected {
  std::vector<std::string> objects;
  std::vector<std::string> created;
  std::vector<std::string> deleted;
  bool structure = false;
  bool selection = false;
  bool channels = false; // the channel list, a name or channel pixels changed
  bool paths = false;    // a path was added, removed, renamed or reshaped
  std::vector<std::pair<std::string, IRect>> channel_rects;
  std::vector<std::pair<std::string, IRect>> rects;
  std::vector<std::pair<std::string, IRect>> mask_rects;
  // Derived effect rasters that changed: (layer id, "shadow" | "stroke" | "fill", rect).
  std::vector<std::tuple<std::string, std::string, IRect>> effect_rects;
};

struct MaskTileChange {
  int tx = 0;
  int ty = 0;
  const MaskTile *tile = nullptr;
};

struct TileChange {
  std::string layer_id;
  int tx = 0;
  int ty = 0;
  const Tile *tile = nullptr;
};

int find_layer(const DocState &state, const std::string &id);
bool canvas_changed(const DocState &from, const DocState &to);
// The document as it was at History step `step` (0 = the snapshot it opened as, n = after
// the n-th entry), for the History Brush; steps past the cursor -> INVALID_ARGUMENT.
const DocState &history_state(const Document &doc, std::int64_t step);
Affected diff_states(const DocState &from, const DocState &to, const PixelRects &pixel_rects,
                     const PixelRects &mask_rects, const TouchedSet &touched);
std::uint64_t assign_generations(DocState &to, const Affected &affected, std::uint64_t clock);
std::vector<TileChange> changed_tiles(const DocState &from, const DocState &to, const Affected &affected);
std::vector<MaskTileChange> changed_mask_tiles(const DocState &from, const DocState &to);
Json selection_json(const DocState &state);
Json channels_json(const DocState &state);
Json paths_json(const DocState &state);
int find_path(const DocState &state, const std::string &id);
int find_channel(const DocState &state, const std::string &id);
Json nodes_json(const DocState &state);
Json snapshot_json(const Document &doc);
Json affected_json(const Affected &affected);
Json rect_json(const IRect &rect);

}
