#pragma once

#include "editor/base/blob.hpp"
#include "editor/base/json_types.hpp"
#include "editor/color/proof_lut.hpp"
#include "editor/document/document.hpp"
#include "editor/document/kernel/read_cache.hpp"
#include "editor/model/found_photo.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace editor {

class ThreadPool;

enum class ThumbnailChannel : std::uint8_t { Pixels, Mask, FilterMask };

struct FoundPhotos {
  std::vector<FoundPhoto> photos;
  int step = 1;
};

enum class ProofDisplay : std::uint8_t { Srgb, DisplayP3 };

struct ProofResult {
  ProofLut lut;
  std::string name;
  bool reused = false;
};

class Readers {
public:
  explicit Readers(ThreadPool &pool) : pool_(pool) {}

  const Raster *mask_gray(const Document &doc, const LayerMask &mask);
  const Raster *fitted_outside(const Document &doc, const Layer &layer);
  OverflowPtr outside(const Layer &layer);
  Raster outside_ghost(const Document &doc, const Overflow &outside, const IRect &rect, int level, int dx, int dy);
  Blob composite(const Document &doc, const IRect &rect, int level);
  Blob composite_planes(const Document &doc, const IRect &rect);
  void composite_to_srgb(const Document &doc, const IRect &rect, Blob &pixels);
  Blob edges(const Document &doc, const IRect &rect);
  std::array<std::uint32_t, 1024> histogram(const Document &doc);
  FoundPhotos find_photos(const Document &doc, int threshold);
  std::vector<std::uint8_t> thumbnail(const Layer &layer, ThumbnailChannel channel, int max, int &width, int &height);
  Json trace_alpha(const std::uint8_t *rgba, int width, int height, double tolerance);
  ProofResult proof_lut(const Document &doc, ProofSettings settings, ProofDisplay display, int size,
                        const std::string &profile_path);

private:
  ThreadPool &pool_;
  ReadCache read_cache_;
  std::mutex gamut_mutex_;
  std::deque<std::pair<std::string, std::vector<std::uint8_t>>> gamut_cache_;
};

}
