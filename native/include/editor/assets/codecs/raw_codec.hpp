#pragma once

#include "editor/assets/codecs/png_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace editor {

constexpr int kRawMaxChannels = 56;
constexpr int kRawMaxSide = 1 << 20;
constexpr std::uint64_t kRawMaxHeader = std::uint64_t{1} << 30;

struct RawLayout {
  int width = 0;
  int height = 0;
  int channels = 1;
  int depth = 8;
  bool interleaved = true;
  bool little_endian = false;
  std::uint64_t header = 0;
};

using RawPlaneSink = std::function<void(int y, int rows, const std::uint8_t *planes)>;
using RawPlaneSource = std::function<void(int y, int rows, std::uint8_t *planes)>;
using RawWriter = std::function<void(std::uint64_t offset, const std::uint8_t *data, std::size_t size)>;

std::uint64_t raw_data_bytes(const RawLayout &layout);
int raw_band_rows(const RawLayout &layout);
bool check_raw_layout(const RawLayout &layout, std::uint64_t file_size, std::string &error);
bool decode_raw(const std::uint8_t *data, std::size_t size, const RawLayout &layout, const RawPlaneSink &sink,
                std::string &error);
void encode_raw(const RawLayout &layout, const RawPlaneSource &source, const RawWriter &write);

}
