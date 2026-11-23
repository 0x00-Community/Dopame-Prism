#pragma once

#include "editor/geometry.hpp"
#include "editor/name_table.hpp"
#include "editor/tile_store.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;
struct CompositeLayer;

constexpr std::size_t kMaskTilePixels = static_cast<std::size_t>(kTileSize) * kTileSize;

struct MaskTile {
  std::uint8_t px[kMaskTilePixels];
  IRect bounds;
  int uniform = -1;
  mutable std::array<std::uint8_t, 32> digest{};
  mutable bool digest_valid = false;
};

using MaskTilePtr = std::shared_ptr<const MaskTile>;

class Mask {
public:
  Mask() = default;
  Mask(int width, int height);

  int width() const { return width_; }
  int height() const { return height_; }
  int tiles_x() const { return tiles_x_; }
  int tiles_y() const { return tiles_y_; }
  std::size_t tile_count() const { return tiles_.size(); }
  IRect canvas() const { return {0, 0, width_, height_}; }
  IRect tile_rect(int tx, int ty) const;

  const MaskTile *tile(int tx, int ty) const { return tiles_[index(tx, ty)].get(); }
  const MaskTilePtr &tile_ptr(int tx, int ty) const { return tiles_[index(tx, ty)]; }
  void set_tile(int tx, int ty, MaskTilePtr tile) { tiles_[index(tx, ty)] = std::move(tile); }
  bool full(int tx, int ty) const {
    const MaskTile *t = tile(tx, ty);
    return t && t->uniform == 255;
  }

  bool empty() const;
  IRect bounds() const;
  std::uint8_t at(int x, int y) const;

private:
  std::size_t index(int tx, int ty) const {
    return static_cast<std::size_t>(ty) * static_cast<std::size_t>(tiles_x_) + static_cast<std::size_t>(tx);
  }

  int width_ = 0;
  int height_ = 0;
  int tiles_x_ = 0;
  int tiles_y_ = 0;
  std::vector<MaskTilePtr> tiles_;
};

using SelectionPtr = std::shared_ptr<const Mask>;
using MaskPtr = std::shared_ptr<const Mask>;

enum class SelectMode : std::uint8_t { Replace, Add, Subtract, Intersect };
enum class ShapeKind : std::uint8_t { Rect, Ellipse, Polygon, All };

struct SelectionShape {
  ShapeKind kind = ShapeKind::All;
  double x = 0.0;
  double y = 0.0;
  double w = 0.0;
  double h = 0.0;
  std::vector<double> points;
};

struct Coverage {
  Mask grid;
  int scale = 255;
};

constexpr double kMaxFeather = 250.0;

extern const NameEntry<SelectMode> kSelectModeNames[4];

bool parse_select_mode(const std::string &name, SelectMode &mode);
MaskTilePtr full_mask_tile();
MaskTilePtr uniform_mask_tile(std::uint8_t value);
MaskTilePtr finish_mask_tile(std::shared_ptr<MaskTile> tile, const IRect &local, std::uint8_t null_value = 0);
bool same_selection(const Mask *a, const Mask *b);
double round_half_up(double v);
IRect rect_shape_pixels(const SelectionShape &shape, const IRect &canvas);
std::vector<float> gaussian_weights(double radius);

Coverage rasterize_shape(const SelectionShape &shape, bool antialias, int width, int height, ThreadPool &pool);
Coverage alpha_coverage(const Raster &raster, ThreadPool &pool);

// Select > Color Range (protocol §5.6.2): soft coverage of pixels near the sampled
// colours, or in a tonal range, of `raster` (or of the composite when given).
struct ColorRangeSpec {
  std::vector<std::array<int, 3>> colors; // sampled colours (range == Sampled)
  int fuzziness = 40;                     // 0..200
  enum class Range : std::uint8_t { Sampled, Highlights, Midtones, Shadows } range = Range::Sampled;
};
Coverage color_range_coverage(const Raster &raster, const std::vector<CompositeLayer> *composite,
                              const ColorRangeSpec &spec, ThreadPool &pool);
SelectionPtr apply_coverage(const Mask *existing, const Coverage &coverage, double feather, SelectMode mode,
                            ThreadPool &pool);
SelectionPtr feather_selection(const Mask &existing, double radius, ThreadPool &pool);
SelectionPtr invert_selection(const Mask *existing, int width, int height, ThreadPool &pool);
SelectionPtr translate_selection(const Mask &existing, int dx, int dy, ThreadPool &pool);
void read_selection(const Mask &mask, const IRect &rect, std::uint8_t *dst, std::size_t stride, ThreadPool &pool,
                    std::uint8_t null_value = 0);

inline const std::uint8_t *mask_row(const MaskTile &tile, int local_x, int local_y) {
  return tile.px + static_cast<std::size_t>(local_y) * kTileSize + static_cast<std::size_t>(local_x);
}

inline IRect mask_tile_bounds(const MaskTile &tile, int tx, int ty) {
  IRect b = tile.bounds;
  b.x += tx * kTileSize;
  b.y += ty * kTileSize;
  return b;
}

}
