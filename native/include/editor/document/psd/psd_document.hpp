#pragma once

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/status.hpp"
#include "editor/document/document.hpp"
#include "editor/operators/composite/composite.hpp"

#include <cstdint>
#include <vector>

namespace editor {

class TextEngine;
class ThreadPool;

class PsdDecodeError : public Error {
public:
  using Error::Error;
};

Json import_psd(const PsdDocument &psd, DocState &state, std::uint64_t &next_layer_id, std::uint64_t &generation_clock,
                ThreadPool &pool, TextEngine &engine);
Json export_psd(const DocState &state, const std::vector<CompositeLayer> &visible, const PsdSink &sink,
                ThreadPool &pool, TextEngine &engine, PsdVersion version = PsdVersion::Psd, bool embed_profile = true,
                bool *profile_written = nullptr);

}
