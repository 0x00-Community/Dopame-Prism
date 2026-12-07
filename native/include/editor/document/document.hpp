#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/tile_store.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/document/duotone.hpp"
#include "editor/document/kernel/journal_layout.hpp"
#include "editor/document/path.hpp"
#include "editor/document/psd_kept.hpp"
#include "editor/document/vector_mask.hpp"
#include "editor/model/adjust.hpp"
#include "editor/model/blend_if.hpp"
#include "editor/model/blend_mode.hpp"
#include "editor/model/fill_layer.hpp"
#include "editor/model/layer_mask.hpp"
#include "editor/model/layer_style.hpp"
#include "editor/model/mask.hpp"
#include "editor/model/overflow.hpp"
#include "editor/model/palette.hpp"
#include "editor/model/shape.hpp"
#include "editor/model/smart_object.hpp"

#include "editor/base/json_types.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace editor {

enum class ArtboardBackground : std::uint8_t { White = 1, Black = 2, Transparent = 3, Custom = 4 };

struct Artboard {
  IRect rect;
  ArtboardBackground background = ArtboardBackground::White;
  std::array<std::uint8_t, 3> color{255, 255, 255};
  std::string preset;
};

inline bool operator==(const Artboard &a, const Artboard &b) {
  return a.rect == b.rect && a.background == b.background && a.color == b.color && a.preset == b.preset;
}
inline bool operator!=(const Artboard &a, const Artboard &b) { return !(a == b); }

std::array<std::uint8_t, 4> artboard_fill(const Artboard &a);

struct LayerEffects;

struct Layer {
  std::string id;
  std::string name;
  bool visible = true;
  double opacity = 1.0;
  BlendMode blend = BlendMode::Normal;
  std::uint64_t generation = 0;
  std::uint64_t content = 0;
  Raster raster;
  OverflowPtr outside;
  Raster low;
  OverflowPtr low_outside;
  std::optional<LayerMask> mask;
  std::optional<VectorMask> vmask;
  std::optional<Json> text;
  std::uint64_t text_version = 0;
  bool group = false;
  bool pass_through = true;
  std::string parent;
  std::optional<AdjustParams> adjust;
  std::uint64_t adjust_version = 0;
  double fill = 1.0;
  BlendIf blend_if;
  std::optional<LayerStyle> style;
  std::uint64_t style_version = 0;
  std::shared_ptr<const LayerEffects> effects;
  std::optional<ShapeSpec> shape;
  std::uint64_t shape_version = 0;
  std::optional<FillLayerSpec> fill_layer;
  std::uint64_t fill_layer_version = 0;
  std::uint8_t locks = 0;
  bool clipped = false;
  std::string link;
  bool fx_hidden = false;
  std::uint8_t color_label = 0;
  SmartPtr smart;
  std::uint64_t smart_version = 0;
  LayerKeptPtr psd_kept;
  std::optional<Artboard> artboard;
  // Blending Options › Knockout (PSD `knko`): 0 none, 1 shallow, 2 deep (native.md §6.118).
  std::uint8_t knockout = 0;
  // Photoshop's Background layer: the bottom top-level layer of a PSD that has no transparency channel. Deep
  // knockout at the top level knocks out to it (native.md §6.118).
  bool background = false;
};

constexpr std::uint8_t kKnockoutNone = 0;
constexpr std::uint8_t kKnockoutShallow = 1;
constexpr std::uint8_t kKnockoutDeep = 2;

constexpr std::uint8_t kLockTransparent = 1;
constexpr std::uint8_t kLockPixels = 2;
constexpr std::uint8_t kLockPosition = 4;
constexpr std::uint8_t kLockAll = 8;

inline bool locked(const Layer &layer, std::uint8_t bit) { return (layer.locks & (bit | kLockAll)) != 0; }

struct AlphaChannel {
  std::string id;
  std::string name;
  LayerMask mask;
  std::array<std::uint8_t, 3> color{255, 0, 0};
  double opacity = 0.5;
  bool selected_areas = false;
};

inline bool same_channel_options(const AlphaChannel &a, const AlphaChannel &b) {
  return a.color == b.color && a.opacity == b.opacity && a.selected_areas == b.selected_areas;
}

inline const char *const kQuickMaskId = "Q";

struct Guides {
  std::vector<double> h;
  std::vector<double> v;
};

inline bool operator==(const Guides &a, const Guides &b) { return a.h == b.h && a.v == b.v; }
inline bool operator!=(const Guides &a, const Guides &b) { return !(a == b); }

struct DocState {
  int width = 0;
  int height = 0;
  std::vector<Layer> layers;
  SelectionPtr selection;
  std::uint64_t selection_generation = 0;
  SelectionPtr last_selection;
  std::vector<AlphaChannel> channels;
  std::vector<PathItem> paths;
  ProfilePtr profile;
  Json comps = Json::array();
  Json annotations = Json::object();
  double light_angle = 120.0;
  double light_altitude = 30.0;
  Guides guides;
  Json info = Json::object();
  int depth = 8;
  bool gray = false;
  std::vector<PaletteColor> palette;
  PaletteLut palette_lut;
  std::vector<DuotoneInk> duotone;
  bool bitmap = false;
  std::shared_ptr<const AdjustParams> duotone_map;
  DocKeptPtr psd_kept;
};

inline std::string channel_key(const std::string &id) { return "#" + id; }

using PixelRects = std::map<std::string, IRect>;
using TouchedSet = std::set<std::string>;

struct PrecisionNote {
  std::string op;
  std::string when;
  std::string loss;
};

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
  std::vector<PrecisionNote> precision;
};

struct JournalCompaction;
struct DeviceFlush;

struct JournalChain {
  std::string journal;
  std::uint64_t generation = 0;
  std::uint64_t next_file = 1;
  std::vector<LogEntry> logs;
  std::vector<std::string> packs;
  std::vector<std::string> retained;
  std::vector<std::pair<std::string, std::string>> aliases;
  std::unordered_map<std::string, std::string> where;
  std::uint64_t rotations = 0;
  std::shared_ptr<JournalCompaction> running;
  std::shared_ptr<DeviceFlush> flush;
  bool open() const { return !logs.empty(); }
  const std::string &tail() const { return logs.back().name; }
  const std::string &tail_pack() const { return logs.back().pack; }
};

struct HistorySource {
  bool set = false;
  bool snapshot = false;
  std::size_t index = 0;
};

struct Document {
  std::string id;
  std::string name;
  std::uint64_t revision = 0;
  std::uint64_t generation_clock = 0;
  DocState state;
  std::vector<HistoryEntry> history;
  std::size_t cursor = 0;
  std::vector<std::pair<std::string, DocState>> snapshots;
  std::string preview_tx;
  std::vector<HistoryEntry> preview_redo;
  std::unordered_set<std::string> packed;
  std::uint64_t compact_checked = 0;
  JournalChain chain;
  std::uint64_t history_budget = 0;
  HistorySource source;
  std::vector<PrecisionNote> base_precision;
};

struct Affected {
  std::vector<std::string> objects;
  std::vector<std::string> created;
  std::vector<std::string> deleted;
  bool structure = false;
  bool selection = false;
  bool channels = false;
  bool paths = false;
  std::vector<std::pair<std::string, IRect>> channel_rects;
  std::vector<std::pair<std::string, IRect>> rects;
  std::vector<std::pair<std::string, IRect>> mask_rects;
  std::vector<std::tuple<std::string, std::string, IRect>> effect_rects;
};

struct MaskTileChange {
  int tx = 0;
  int ty = 0;
  const MaskTile *tile = nullptr;
};

struct MaskPlaneChange {
  std::string key;
  const LayerMask *mask = nullptr;
  std::vector<MaskTileChange> tiles;
};

struct TileChange {
  std::string layer_id;
  int tx = 0;
  int ty = 0;
  const Tile *tile = nullptr;
};

int find_layer(const DocState &state, const std::string &id);
Json palette_json(const DocState &state);
Json parse_doc_info(const Json &value);
std::string info_xmp(const Json &info);
Json info_from_xmp(const std::string &xmp);
const char *layer_color_name(std::uint8_t label);
bool parse_layer_color(const std::string &name, std::uint8_t &label);
const char *knockout_name(std::uint8_t knockout);
// "shallow" and "deep" name the two knockouts; anything else is none.
std::uint8_t knockout_from_name(const std::string &name);
std::string color_mode_name(const DocState &state);
Json duotone_json(const DocState &state);
bool canvas_changed(const DocState &from, const DocState &to);
bool profile_changed(const DocState &from, const DocState &to);
Json profile_json(const ColorProfile *profile);
Json profile_record(const DocState &state);
ProfilePtr profile_from_record(const Json &record);
std::string hex_encode(const std::vector<std::uint8_t> &bytes);
const DocState &history_state(const Document &doc, std::int64_t step);
const DocState &history_source(const Document &doc, const Json &args, const char *step_key);
Affected diff_states(const DocState &from, const DocState &to, const PixelRects &pixel_rects,
                     const PixelRects &mask_rects, const TouchedSet &touched);
std::uint64_t assign_generations(DocState &to, const Affected &affected, std::uint64_t clock);
void assign_content(DocState &to, const Affected &affected);
std::string smart_source_key(const std::string &id);
std::string filter_mask_key(const std::string &id);
std::string fill_pattern_key(const std::string &id);
std::string style_pattern_key(const std::string &id);
std::string stroke_pattern_key(const std::string &id);
std::string bevel_texture_key(const std::string &id);
std::string outside_key(const std::string &id);
std::vector<TileChange> changed_tiles(const DocState &from, const DocState &to, const Affected &affected);
std::string mask_outside_key(const std::string &id);
std::string low_key(const std::string &id);
void complete_low_planes(DocState &state);
std::string low_outside_key(const std::string &id);
std::vector<MaskTileChange> changed_mask_tiles(const DocState &from, const DocState &to);
std::vector<MaskPlaneChange> changed_mask_planes(const DocState &from, const DocState &to);
Json selection_json(const DocState &state);
Json channels_json(const DocState &state);
Json paths_json(const DocState &state);
Json guides_json(const Guides &guides);
Guides parse_guides(const Json &value);
int find_path(const DocState &state, const std::string &id);
Json snapshot_paths_json(const DocState &state);
int find_channel(const DocState &state, const std::string &id);
Json nodes_json(const DocState &state);
Json precision_json(const std::vector<PrecisionNote> &notes);
std::vector<PrecisionNote> precision_from_json(const Json &notes);
void merge_precision(std::vector<PrecisionNote> &into, const std::vector<PrecisionNote> &notes);
std::vector<PrecisionNote> precision_through(const Document &doc, std::size_t steps);
Json snapshot_json(const Document &doc);
Json affected_json(const Affected &affected);
Json rect_json(const IRect &rect);
Json artboard_json(const Artboard &a);
Artboard parse_artboard(const Json &value, const Artboard &base);
std::vector<IRect> artboard_rects(const DocState &state);

}
