#pragma once

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/base/geometry.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

bool psd_signature(const std::uint8_t *data, std::size_t size);
bool psd_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);
bool estimate_psd(const std::uint8_t *data, std::size_t size, ImportEstimate &out);

enum class PsdSection : std::uint8_t { None, GroupOpen, GroupClosed, GroupEnd };

struct PsdMask {
  IRect rect;
  std::uint8_t default_color = 255;
  bool disabled = false;
  bool from_render = false;
  std::vector<std::uint8_t> bytes;
  bool deferred = false;
  std::size_t offset = 0;
  std::uint64_t length = 0;
};

struct PsdMaskParams {
  std::uint8_t user_density = 255;
  double user_feather = 0.0;
  std::uint8_t vector_density = 255;
  double vector_feather = 0.0;
};

bool psd_mask_params_set(const PsdMaskParams &p);
std::vector<std::uint8_t> psd_mask_record(const IRect &rect, std::uint8_t default_color, bool disabled, bool from_render,
                                          const PsdMaskParams &params, bool real);

struct PsdBlock {
  std::string key;
  std::vector<std::uint8_t> data;
};

bool psd_record_block(const std::string &key);
bool psd_kept_resource(std::uint16_t id);
bool psd_kept_global(const std::string &key);

struct PsdChannelData {
  int id = 0;
  std::size_t offset = 0;
  std::uint64_t length = 0;
};

struct PsdLayer {
  std::string name;
  IRect rect;
  IRect pixels;
  std::vector<std::uint8_t> rgba;
  std::vector<std::uint8_t> rgba_low;
  bool visible = true;
  bool irrelevant = false;
  std::uint8_t opacity = 255;
  std::uint8_t fill = 255;
  std::uint32_t protect = 0;
  bool clipping = false;
  std::vector<std::uint8_t> blend_ranges;
  std::string blend_key = "norm";
  PsdSection section = PsdSection::None;
  bool has_mask = false;
  PsdMask mask;
  bool has_real_mask = false;
  PsdMask real_mask;
  PsdMaskParams mask_params;
  std::vector<std::string> blocks;
  std::vector<PsdBlock> kept;
  std::vector<PsdChannelData> channels;
  // False when the record has no transparency channel (-1), which marks Photoshop's Background layer.
  bool transparency = true;
};

struct PsdComposite {
  bool present = false;
  int compression = 0;
  int width = 0;
  int depth = 8;
  int mode = 3;
  int lanes = 3;
  int used = 0;
  bool low = false;
  std::size_t counts = 0;
  std::vector<std::size_t> starts;
  std::vector<std::size_t> lengths;
};

enum class PsdPixels : std::uint8_t { Buffers, Streamed };

struct PsdResource {
  std::uint16_t id = 0;
  std::string name;
  std::vector<std::uint8_t> data;
};

struct PsdAlphaSource {
  int compression = 0;
  std::size_t start = 0;
  std::size_t length = 0;
  std::size_t counts = 0;
};

struct PsdDocument {
  int version = 1;
  int width = 0;
  int height = 0;
  int depth = 8;
  int color_mode = 3;
  bool has_layer_section = false;
  std::vector<PsdLayer> layers;
  std::vector<std::uint8_t> merged;
  std::vector<std::uint8_t> merged_low;
  std::vector<std::string> alpha_names;
  std::vector<std::vector<std::uint8_t>> alpha_planes;
  std::vector<PsdAlphaSource> alpha_sources;
  std::vector<PsdResource> paths;
  std::vector<std::uint8_t> icc;
  std::vector<std::uint8_t> guides;
  std::vector<std::uint8_t> xmp;
  std::vector<PsdResource> resources;
  std::vector<PsdBlock> globals;
  std::vector<std::array<std::uint8_t, 3>> palette;
  int palette_count = 0;
  int transparent_index = -1;
  PsdPixels pixels = PsdPixels::Buffers;
  const std::uint8_t *source = nullptr;
  std::size_t source_size = 0;
  std::function<bool(std::size_t offset, std::size_t size, std::uint8_t *dst)> fetch;
  PsdComposite composite;
};

std::vector<std::uint8_t> psd_icc(const std::uint8_t *data, std::size_t size);
bool read_psd(const std::uint8_t *data, std::size_t size, PsdDocument &out, std::string &error, ThreadPool &pool,
              PsdPixels pixels = PsdPixels::Buffers);
bool psd_layer_rows(const PsdDocument &psd, const PsdLayer &layer, const RowSink &rgba, const RowSink *low,
                    std::string &error, ThreadPool &pool);
bool psd_mask_bytes(const PsdDocument &psd, const PsdMask &mask, std::vector<std::uint8_t> &out, std::string &error);
bool psd_alpha_bytes(const PsdDocument &psd, std::size_t index, std::vector<std::uint8_t> &out, std::string &error);
bool psd_composite_rows(const PsdDocument &psd, const RowSink &rgba, const RowSink *low, std::string &error,
                        ThreadPool &pool);

using PsdRows = std::function<void(int y, int rows, std::uint8_t *dst, std::size_t stride)>;

struct PsdOutLayer {
  PsdSection section = PsdSection::None;
  std::string name;
  IRect rect;
  bool visible = true;
  bool irrelevant = false;
  std::uint8_t opacity = 255;
  std::uint8_t fill = 255;
  std::uint32_t protect = 0;
  std::string blend_key = "norm";
  bool clipping = false;
  std::vector<std::uint8_t> blend_ranges;
  PsdRows rgba;
  bool has_mask = false;
  IRect mask_rect;
  std::uint8_t mask_default = 255;
  bool mask_disabled = false;
  PsdMaskParams mask_params;
  PsdRows mask;
  std::vector<PsdBlock> blocks;
  std::vector<PsdBlock> kept;
  // Writes no transparency channel (-1): Photoshop then reads the layer as the Background.
  bool background = false;
};

using PsdSink = std::function<void(const std::uint8_t *data, std::size_t size)>;

struct PsdOutChannel {
  std::string name;
  PsdRows rows;
};

enum class PsdVersion : std::uint16_t { Psd = 1, Psb = 2 };

constexpr int kPsdMaxSide = 30000;
constexpr int kPsbMaxSide = 300000;

void write_psd_flat(int width, int height, int mode, const std::vector<std::array<std::uint8_t, 3>> &palette,
                    const PsdRows &rgba, const PsdSink &sink, ThreadPool &pool,
                    const std::vector<PsdResource> &resources = {}, PsdVersion version = PsdVersion::Psd);

void write_psd(int width, int height, const std::vector<PsdOutLayer> &layers, const PsdRows &merged,
               const PsdSink &sink, ThreadPool &pool, const std::vector<PsdOutChannel> &channels = {},
               const std::vector<PsdResource> &resources = {}, int depth = 8, bool gray = false,
               const std::vector<PsdBlock> &globals = {}, PsdVersion version = PsdVersion::Psd);

}
