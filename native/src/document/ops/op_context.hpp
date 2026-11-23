#pragma once

#include "editor/document.hpp"
#include "editor/raster_ops.hpp"
#include "editor/transaction.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class Mask;
class ThreadPool;
struct LayerMask;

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
  std::string prefix;
};

using OpFn = void (*)(OpContext &c, const Json &op, const Json &args);

struct OpSpec {
  const char *name;
  OpFn apply;
  bool binary;
};

using OpTable = std::vector<OpSpec>;

IRect canvas_of(const DocState &state);
const Mask *selection_of(const DocState &state);
std::size_t target_index(OpContext &c, const Json &op);
void add_rect(OpContext &c, const std::string &id, const IRect &rect);
void add_mask_rect(OpContext &c, const std::string &id, const IRect &rect);
void add_channel_rect(OpContext &c, const std::string &channel_id, const IRect &rect);
// The alpha channel a paint op targets with `channel: "alpha", channel_id` (null for
// other channels; unknown id -> NOT_FOUND).
AlphaChannel *alpha_target(OpContext &c, const Json &args);
// A channel's coverage as selection tiles (tiles it does not store take its default).
Mask channel_grid(const LayerMask &channel, ThreadPool &pool);
bool mask_channel(const Json &args);
void pixels_only(const Json &args);
LayerMask &mask_for(OpContext &c, std::size_t idx);
void require_raster(OpContext &c, std::size_t idx);
// require_raster plus the image-pixels lock: for ops that paint or change pixels.
void require_paintable(OpContext &c, std::size_t idx);
// The layer's own lock bits or a containing group's (a locked group locks its contents).
bool layer_locked(const OpContext &c, std::size_t idx, std::uint8_t bit);
// The position lock (of the layer, or of any layer inside a group): translate, transform.
void require_movable(OpContext &c, std::size_t idx);
// The all lock: opacity, blend mode, fill, style and mask edits.
void require_unlocked(OpContext &c, std::size_t idx);

// Lock transparent pixels while a paint op runs (protocol §5.14). Paint mode: the
// layer's partly transparent tiles are made opaque first, so the op's source-over
// gives exactly the source-atop colour; finish() puts the original alpha back (and
// whole original pixels where alpha was 0). Restore mode (filters): the op runs on
// the real pixels and finish() only puts the alpha back. No-op without the lock.
class AlphaLock {
public:
  enum class Mode { Paint, Restore };
  AlphaLock(OpContext &c, std::size_t idx, Mode mode);
  AlphaLock(const AlphaLock &) = delete;
  AlphaLock &operator=(const AlphaLock &) = delete;
  void finish();

private:
  OpContext &c_;
  std::size_t idx_;
  bool active_ = false;
  Raster original_;
};

template <typename Fn> IRect with_alpha_lock(OpContext &c, std::size_t idx, AlphaLock::Mode mode, Fn &&fn) {
  AlphaLock lock(c, idx, mode);
  const IRect rect = fn();
  lock.finish();
  return rect;
}
void shift_anchor(Json &text, std::int64_t dx, std::int64_t dy);
std::string new_layer_id(OpContext &c);
std::size_t insert_index(OpContext &c, const Json &args);
void translate_layer(OpContext &c, std::size_t idx, std::int64_t dx, std::int64_t dy);
std::vector<CompositeLayer> composite_layers(const DocState &state);
double finite_coordinate(const Json &value, const char *key);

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
void add_path_ops(OpTable &table);

// Replaces a shape layer's geometry and renders its pixels again (shape_ops.cpp).
void set_shape(OpContext &c, std::size_t idx, const ShapeSpec &shape);

}

}
