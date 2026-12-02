#pragma once

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/kernel/kernel.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

namespace editor {
namespace kernel_internal {

inline std::int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

inline std::string dump_line(const Json &record) { return record.dump(-1, ' ', false, Json::error_handler_t::replace); }

inline std::string journal_id(std::uint64_t revision) { return "j-" + std::to_string(revision); }

inline std::vector<std::uint8_t> opaque_pixels(const std::vector<std::uint8_t> &rgba, std::uint8_t min_alpha) {
  std::vector<std::uint8_t> out;
  for (std::size_t i = 0; i + 3 < rgba.size(); i += 4) {
    if (rgba[i + 3] >= min_alpha) {
      out.insert(out.end(), rgba.begin() + static_cast<std::ptrdiff_t>(i),
                 rgba.begin() + static_cast<std::ptrdiff_t>(i + 4));
    }
  }
  return out;
}

}
}
