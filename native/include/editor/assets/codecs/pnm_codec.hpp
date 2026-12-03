#pragma once

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace editor {

enum class PnmKind : std::uint8_t { Pbm, Pgm, Ppm, Pam };

struct PnmOptions {
  PnmKind kind = PnmKind::Ppm;
  bool ascii = false;
  int depth = 8;
  bool gray = false;
};

bool pnm_signature(const std::uint8_t *data, std::size_t size);
bool pnm_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height);
ImageMode pnm_mode(const std::uint8_t *data, std::size_t size);
bool pnm_deep(const std::uint8_t *data, std::size_t size);
bool decode_pnm(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error,
                const RowSink *low = nullptr);
void encode_pnm(int width, int height, const PnmOptions &options, const BandSource &source, const ByteSink &sink);

}
