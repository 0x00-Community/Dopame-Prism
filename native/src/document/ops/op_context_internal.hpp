#pragma once

#include "editor/document/document.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/model/transform.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace editor {

class Mask;
class TextEngine;
class ThreadPool;
struct CompositeLayer;
struct LayerMask;
struct SelectionShape;
enum class Resample;
enum class Rotation : std::uint8_t;

namespace ops {

struct OpContext {
  const Document &doc;
  DocState &state;
  PixelRects &rects;
  PixelRects &mask_rects;
  TouchedSet &touched;
  std::vector<std::string> &warnings;
  const std::vector<BinarySlice> &binaries;
  std::uint64_t &next_layer_id;
  ThreadPool &pool;
  TextEngine &typeset;
  std::string prefix;
  std::map<std::string, std::shared_ptr<SmartObject>> smart_edits{};
};

using OpFn = void (*)(OpContext &c, const Json &op, const Json &args);

using KeyList = std::vector<const char *>;
using BinarySlots = std::size_t (*)(const Json &args);

struct OpSpec {
  const char *name;
  OpFn apply;
  KeyList keys;
  BinarySlots binary_slots;
};

std::size_t no_binary(const Json &args);
std::size_t one_binary(const Json &args);
KeyList with_keys(KeyList base, std::initializer_list<const char *> more);

template <void (*F)(OpContext &, const Json &)> OpFn adapt() {
  return [](OpContext &c, const Json &, const Json &args) { F(c, args); };
}

template <void (*F)(OpContext &)> OpFn adapt() {
  return [](OpContext &c, const Json &, const Json &) { F(c); };
}

template <void (*F)(OpContext &, const Json &)> OpFn adapt_op() {
  return [](OpContext &c, const Json &op, const Json &) { F(c, op); };
}

using OpTable = std::vector<OpSpec>;

IRect canvas_of(const DocState &state);
const Mask *selection_of(const DocState &state);
std::size_t target_index(OpContext &c, const Json &op);
void add_rect(OpContext &c, const std::string &id, const IRect &rect);
void add_mask_rect(OpContext &c, const std::string &id, const IRect &rect);
void add_channel_rect(OpContext &c, const std::string &channel_id, const IRect &rect);
AlphaChannel *alpha_target(OpContext &c, const Json &args);
Mask channel_grid(const LayerMask &channel, ThreadPool &pool);
std::string new_channel_id(const DocState &state);
std::string default_channel_name(const DocState &state);
bool mask_channel(const Json &args);
bool composite_sample(const Json &args, const char *fallback);
void pixels_only(const Json &args);
LayerMask &mask_for(OpContext &c, std::size_t idx);
LayerMask &mask_for(OpContext &c, std::size_t idx, const Json &args);
void require_raster(OpContext &c, std::size_t idx);
const BinarySlice &request_binary(const OpContext &c, const Json &obj, const char *label = "binary_index");
void require_paintable(OpContext &c, std::size_t idx);
bool layer_locked(const OpContext &c, std::size_t idx, std::uint8_t bit);
bool deep_layer(const OpContext &c, const Layer &layer);
void require_movable(OpContext &c, std::size_t idx);
void require_unlocked(OpContext &c, std::size_t idx);

class AlphaLock {
public:
  enum class Mode { Paint, Restore };
  AlphaLock(OpContext &c, std::size_t idx, Mode mode, bool deep = false);
  AlphaLock(const AlphaLock &) = delete;
  AlphaLock &operator=(const AlphaLock &) = delete;
  void finish();

private:
  void open_deep(Mode mode);
  void finish_deep();

  OpContext &c_;
  std::size_t idx_;
  bool active_ = false;
  bool deep_ = false;
  Raster original_;
  Raster original_low_;
};

template <typename Fn> IRect with_alpha_lock(OpContext &c, std::size_t idx, AlphaLock::Mode mode, Fn &&fn) {
  AlphaLock lock(c, idx, mode);
  const IRect rect = fn();
  lock.finish();
  return rect;
}

template <typename Fn> IRect with_alpha_lock_deep(OpContext &c, std::size_t idx, AlphaLock::Mode mode, Fn &&fn) {
  AlphaLock lock(c, idx, mode, true);
  const IRect rect = fn();
  lock.finish();
  return rect;
}
void shift_anchor(Json &text, std::int64_t dx, std::int64_t dy);
void replace_text(OpContext &c, std::size_t idx, const Json &args);
std::string new_layer_id(OpContext &c);
std::size_t insert_index(OpContext &c, const Json &args);
std::string insert_parent(OpContext &c, const Json &args, std::size_t index);
void translate_layer(OpContext &c, std::size_t idx, std::int64_t dx, std::int64_t dy);
void resize_canvas_to(OpContext &c, int width, int height, int dx, int dy, const Rgba8 *fill);
void reveal_canvas(OpContext &c, const Json &args, const DocState &measure);
void trim_canvas(OpContext &c, const Json &args, const DocState &measure);
void fit_canvas_to_artboards(OpContext &c);
void require_top_level_artboards(const DocState &state);

struct LayerPlanes {
  Raster raster;
  OverflowPtr outside;
  MaskPtr mask;
  MaskOverflowPtr mask_outside;
};

bool pixels_are_source(const Layer &layer);
enum class MaskPart : std::uint8_t { Linked, Pixel, Vector };
bool shift_mask_plane(OpContext &c, Layer &layer, int dx, int dy, MaskPart part = MaskPart::Linked);
void map_vector_mask(OpContext &c, Layer &layer, const Projective &h, bool force = false);
bool shift_pixel_plane(OpContext &c, Layer &layer, int dx, int dy);
void transform_mask_plane(OpContext &c, Layer &layer, const Projective &h, bool affine, Resample mode);
void transform_pixel_plane(OpContext &c, Layer &layer, const Projective &h, bool affine, Resample mode);
using PlaneEdit = std::function<void(Raster &full, const IRect &frame)>;
using FrameRender = std::function<Raster(const IRect &frame)>;
void install_render(OpContext &c, Layer &layer, const IRect &content, const FrameRender &render);
void edit_layer_planes(OpContext &c, Layer &layer, const IRect &reach, const PlaneEdit &edit);
std::vector<LayerPlanes> capture_planes(const DocState &state);
void relayout_planes(OpContext &c, const std::vector<LayerPlanes> &before, int dx, int dy, bool keep);
void resample_outside(OpContext &c, double sx, double sy, Resample mode);
void rotate_outside(OpContext &c, Rotation r, int width, int height);
std::vector<CompositeLayer> composite_layers(const DocState &state);
SelectionShape parse_selection_shape(const Json &args);
std::size_t source_layer(OpContext &c, const Json &op);

void add_layer_ops(OpTable &table);
void add_layer_tree_ops(OpTable &table);
void add_layer_merge_ops(OpTable &table);
void add_paint_ops(OpTable &table);
void add_geometry_ops(OpTable &table);
void add_selection_ops(OpTable &table);
void add_mask_ops(OpTable &table);
void add_text_ops(OpTable &table);
void add_shape_ops(OpTable &table);
void add_channel_ops(OpTable &table);
void add_calc_ops(OpTable &table);
void add_path_ops(OpTable &table);
void add_color_ops(OpTable &table);
void add_smart_ops(OpTable &table);
void add_deep_ops(OpTable &table);
void add_object_ops(OpTable &table);

using LowTwin = std::unordered_map<std::string, std::pair<Raster, OverflowPtr>>;
bool low_twin_op(const Json &op);
LowTwin run_low_twin(OpContext &c, const Json &op, void (*apply)(OpContext &, const Json &));
void install_low_twin(DocState &state, LowTwin &twin);
std::size_t reconcile_low(const DocState &before, DocState &after, ThreadPool &pool);
void keep_gray(DocState &state, const PixelRects &rects, ThreadPool &pool);
void keep_indexed_layers(DocState &state, const PixelRects &rects, ThreadPool &pool);
void keep_bitmap(DocState &state, const PixelRects &rects, ThreadPool &pool);
void keep_components(const DocState &before, DocState &state, const PixelRects &rects, int channel, ThreadPool &pool);

void set_shape(OpContext &c, std::size_t idx, const ShapeSpec &shape);
void settle_shapes_in_pixels(OpContext &c, const DocState &before);
void set_smart(OpContext &c, std::size_t idx, const Projective &matrix, const Projective *mask_move = nullptr);
void render_smart_layer(OpContext &c, std::size_t idx, std::shared_ptr<SmartObject> next);
void add_smart_filter(OpContext &c, std::size_t idx, const Json &args, FilterParams params);
void remap_smart(OpContext &c, const Projective &h);
bool transform_smart(OpContext &c, std::size_t idx, const Json &args);
LayerMask &filter_mask_for(OpContext &c, std::size_t idx);
void finish_smart_edits(OpContext &c);

}

}
