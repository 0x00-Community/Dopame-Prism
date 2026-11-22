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
bool mask_channel(const Json &args);
void pixels_only(const Json &args);
LayerMask &mask_for(OpContext &c, std::size_t idx);
void require_raster(OpContext &c, std::size_t idx);
void shift_anchor(Json &text, std::int64_t dx, std::int64_t dy);
std::string new_layer_id(OpContext &c);
std::size_t insert_index(OpContext &c, const Json &args);
void translate_layer(OpContext &c, std::size_t idx, std::int64_t dx, std::int64_t dy);
std::vector<CompositeLayer> composite_layers(const DocState &state);
double finite_coordinate(const Json &value, const char *key);

void add_layer_ops(OpTable &table);
void add_paint_ops(OpTable &table);
void add_geometry_ops(OpTable &table);
void add_selection_ops(OpTable &table);
void add_mask_ops(OpTable &table);
void add_text_ops(OpTable &table);
void add_shape_ops(OpTable &table);

// Replaces a shape layer's geometry and renders its pixels again (shape_ops.cpp).
void set_shape(OpContext &c, std::size_t idx, const ShapeSpec &shape);

}

}
