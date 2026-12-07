#pragma once

#include "editor/assets/store/asset_store.hpp"
#include "editor/base/json_types.hpp"
#include "editor/base/parsed.hpp"
#include "editor/document/document.hpp"
#include "editor/operators/composite/composite.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace editor {

class TextEngine;
class ThreadPool;

enum class ExportFormat : std::uint8_t { Png, Jpeg, Gif, Tiff, Bmp, Psd, Psb, Tga, Pbm, Pgm, Ppm, Pam, Raw };

struct ExportPlan {
  DocState solo_state;
  std::vector<CompositeLayer> layers;
  IRect area;
};

struct ExportOptions {
  ExportFormat format = ExportFormat::Png;
  int quality = 90;
  int width = 0;
  int height = 0;
  std::optional<Rgba8> matte;
  std::string name;
  bool convert_srgb = false;
  bool embed_profile = true;
  Parsed<bool> dither;
  Parsed<std::int64_t> colors;
  int tga_bits = 24;
  bool rle = false;
  bool ascii = false;
  std::uint64_t raw_header = 0;
  bool interleaved = true;
  bool little_endian = false;
  bool alpha_channels = true;
};

struct WrittenFormat {
  int bits = 8;
  std::string channels;
  std::optional<std::string> converted_from;
};

struct ExportResult {
  AssetInfo info;
  WrittenFormat written;
  std::optional<std::string> profile;
  std::optional<Json> report;
};

class Exporters {
public:
  Exporters(ThreadPool &pool, AssetStore &assets, TextEngine &typeset) : pool_(pool), assets_(assets), typeset_(typeset) {}

  ByteBuffer export_png(const Document &doc);
  void plan_export(const Document &doc, const std::string &solo, bool trim, ExportPlan &plan);
  ExportResult export_asset(const Document &doc, const ExportPlan &plan, const ExportOptions &options);

private:
  ThreadPool &pool_;
  AssetStore &assets_;
  TextEngine &typeset_;
};

}
