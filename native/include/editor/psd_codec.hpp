#pragma once

#include "editor/geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

bool psd_signature(const std::uint8_t *data, std::size_t size);
bool psd_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);

enum class PsdSection : std::uint8_t { None, GroupOpen, GroupClosed, GroupEnd };

struct PsdMask {
  IRect rect;
  std::uint8_t default_color = 255;
  bool disabled = false;
  std::vector<std::uint8_t> bytes;
};

struct PsdLayer {
  std::string name;
  IRect rect;
  IRect pixels;
  std::vector<std::uint8_t> rgba;
  bool visible = true;
  std::uint8_t opacity = 255;
  std::uint8_t fill = 255;
  std::uint32_t protect = 0; // lspf: bit 0 transparency, 1 pixels, 2 position, 31 all
  bool clipping = false;
  std::string blend_key = "norm";
  PsdSection section = PsdSection::None;
  bool has_mask = false;
  PsdMask mask;
  std::vector<std::string> blocks;
};

// An image resource block ('8BIM', id, Pascal name, data); paths are ids 2000..2997.
struct PsdResource {
  std::uint16_t id = 0;
  std::string name;
  std::vector<std::uint8_t> data;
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
  // Alpha channels: names from resources 1045 (Unicode) or 1006, planes (w * h bytes)
  // from the last channels of the image data.
  std::vector<std::string> alpha_names;
  std::vector<std::vector<std::uint8_t>> alpha_planes;
  std::vector<PsdResource> paths;
};

bool read_psd(const std::uint8_t *data, std::size_t size, PsdDocument &out, std::string &error, ThreadPool &pool);

using PsdRows = std::function<void(int y, int rows, std::uint8_t *dst, std::size_t stride)>;

struct PsdOutLayer {
  PsdSection section = PsdSection::None;
  std::string name;
  IRect rect;
  bool visible = true;
  std::uint8_t opacity = 255;
  std::uint8_t fill = 255;   // written as an iOpa block when below 255
  std::uint32_t protect = 0; // written as an lspf block when not 0
  std::string blend_key = "norm";
  bool clipping = false;
  PsdRows rgba;
  bool has_mask = false;
  IRect mask_rect;
  std::uint8_t mask_default = 255;
  bool mask_disabled = false;
  PsdRows mask;
};

using PsdSink = std::function<void(const std::uint8_t *data, std::size_t size)>;

// An alpha channel to write after the composite's channels; `rows` gives 1 byte per pixel.
struct PsdOutChannel {
  std::string name;
  PsdRows rows;
};

void write_psd(int width, int height, const std::vector<PsdOutLayer> &layers, const PsdRows &merged,
               const PsdSink &sink, ThreadPool &pool, const std::vector<PsdOutChannel> &channels = {},
               const std::vector<PsdResource> &resources = {});

}
