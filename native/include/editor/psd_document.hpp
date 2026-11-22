#pragma once

#include "editor/document.hpp"
#include "editor/psd_codec.hpp"
#include "editor/raster_ops.hpp"

#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;

Json import_psd(const PsdDocument &psd, DocState &state, std::uint64_t &next_layer_id, std::uint64_t &generation_clock,
                ThreadPool &pool);
Json export_psd(const DocState &state, const std::vector<CompositeLayer> &visible, const PsdSink &sink,
                ThreadPool &pool);

}
