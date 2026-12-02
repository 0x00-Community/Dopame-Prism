#include "editor/document/kernel.hpp"

#include "editor/assets/image_codec.hpp"
#include "editor/assets/png_codec.hpp"
#include "editor/assets/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd_document.hpp"
#include "editor/operators/color_convert.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/palette.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/rotate.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#include "kernel_internal.hpp"

namespace editor {

using namespace kernel_internal;

namespace {

void import_xmp(DocState &state, const std::string &xmp) {
  if (!xmp.empty()) {
    state.info = info_from_xmp(xmp);
  }
}

std::vector<std::uint8_t> asset_icc(const std::uint8_t *data, std::size_t size) {
  return psd_signature(data, size) ? psd_icc(data, size) : embedded_icc(data, size);
}

std::string human_bytes(std::uint64_t bytes) {
  char text[32];
  const double gib = static_cast<double>(bytes) / static_cast<double>(std::uint64_t{1} << 30);
  if (gib >= 1.0) {
    std::snprintf(text, sizeof(text), "%.1f GiB", gib);
  } else {
    std::snprintf(text, sizeof(text), "%.0f MiB", static_cast<double>(bytes) / static_cast<double>(1u << 20));
  }
  return text;
}

std::string open_label(const OpenOptions &options) {
  const std::string &name = options.name.get();
  return name.empty() ? "open the image" : "open \"" + name + "\"";
}

void decode_background(const std::uint8_t *data, std::size_t size, Layer &layer, DocState &state, ThreadPool &pool) {
  const int w = state.width;
  Raster low(state.width, state.height);
  bool deep = false;
  const RowSink low_rows = [&](int y, int rows, const std::uint8_t *bytes, std::size_t stride) {
    deep = true;
    write_plane(low, 0, y, bytes, w, rows, stride, pool);
  };
  std::string error;
  const bool ok = decode_image(
      data, size,
      [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
        write_pixels(layer.raster, 0, y, rgba, w, rows, stride, pool);
      },
      error, nullptr, &low_rows);
  if (!ok) {
    fail(StatusCode::InvalidArgument, error);
  }
  if (deep) {
    layer.low = std::move(low);
    state.depth = 16;
  }
}

Json adopt_profile(DocState &state, const std::vector<std::uint8_t> &icc, ProfilePolicy policy, ThreadPool &pool) {
  Json report{{"embedded", nullptr}, {"action", "none"}, {"policy", name_of(kProfilePolicies, policy)}};
  if (icc.empty()) {
    return report;
  }
  std::string reason;
  ProfilePtr embedded = profile_from_icc(icc.data(), icc.size(), reason);
  if (!embedded) {
    report["action"] = "ignored";
    report["reason"] = reason;
    return report;
  }
  report["embedded"] = embedded->name;
  if (policy == ProfilePolicy::Discard) {
    report["action"] = "discarded";
    return report;
  }
  if (policy == ProfilePolicy::Convert && !is_srgb(embedded.get())) {
    const ColorTransform t(*embedded, *srgb_profile());
    for (Layer &layer : state.layers) {
      if (!layer.group && !layer.adjust) {
        convert_raster(layer.raster, t, pool);
      }
    }
    state.profile = srgb_profile();
    report["action"] = "converted";
    report["to"] = srgb_profile()->name;
    return report;
  }
  state.profile = embedded;
  report["action"] = "kept";
  return report;
}

}

Kernel::Kernel(ThreadPool &pool, Journal &journal, AssetStore &assets)
    : pool_(pool), journal_(journal), assets_(assets), readers_(pool), exporters_(pool, assets, typeset_) {
  reserve_journal_ids();
}

const Document *Kernel::document(const std::string &id) const {
  auto it = docs_.find(id);
  return it == docs_.end() ? nullptr : it->second.get();
}

Document &Kernel::find_document(const std::string &id) {
  auto it = docs_.find(id);
  if (it == docs_.end()) {
    fail(StatusCode::NotFound, "document " + id + " not found");
  }
  return *it->second;
}

const Layer &Kernel::find_layer(const Document &doc, const std::string &layer_id) const {
  int idx = editor::find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  return doc.state.layers[static_cast<std::size_t>(idx)];
}

std::uint64_t Kernel::reserve_document_number() { return ++next_document_id_; }

Document &Kernel::install_document(std::unique_ptr<Document> doc, const std::string &kind) {
  journal_document(*doc, kind);
  Document &ref = *doc;
  docs_[doc->id] = std::move(doc);
  return ref;
}

void Kernel::journal_document(Document &doc, const std::string &kind) {
  Affected all;
  for (const Layer &l : doc.state.layers) {
    all.created.push_back(l.id);
  }
  Json record{{"kind", kind},
              {"document_id", doc.id},
              {"journal_id", journal_id(doc.revision)},
              {"revision", doc.revision},
              {"time_ms", now_ms()},
              {"tile_size", kTileSize},
              {"snapshot", snapshot_json(doc)},
              {"tiles", hash_tiles(changed_tiles(DocState{}, doc.state, all))}};
  Json masks = mask_records(DocState{}, doc.state);
  if (!masks.empty()) {
    record["masks"] = std::move(masks);
  }
  record["profile"] = profile_record(doc.state);
  persist(doc, DocState{}, doc.state, all);
  journal_.append(doc.id, dump_line(record));
}

const Document &Kernel::adopt(StagedOpen &staged) {
  const std::string id = staged.doc->id;
  Document &ref = *staged.doc;
  docs_[id] = std::move(staged.doc);
  return ref;
}

const Document &Kernel::create_document(const NewDocument &spec) {
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(spec.number);
  doc->name = spec.name;
  doc->state.width = spec.width;
  doc->state.height = spec.height;
  if (spec.profile != "none") {
    doc->state.profile = builtin_profile(spec.profile);
    if (!doc->state.profile) {
      fail(StatusCode::InvalidArgument, "unknown profile " + spec.profile);
    }
  }
  Layer layer;
  layer.id = "L" + std::to_string(++next_layer_id_);
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(doc->state.width, doc->state.height);
  fill_raw(layer.raster, spec.background);
  doc->state.layers.push_back(std::move(layer));
  return install_document(std::move(doc), "create");
}

const Document &Kernel::duplicate_document(const Document &source, std::uint64_t number, const std::string &name) {
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(number);
  doc->name = name;
  doc->state = source.state;
  doc->generation_clock = source.generation_clock;
  return install_document(std::move(doc), "duplicate");
}

StagedOpen Kernel::stage_open_png(const std::vector<std::uint8_t> &binary, const OpenOptions &options) {
  int w = 0;
  int h = 0;
  if (!png_dimensions(binary.data(), binary.size(), w, h)) {
    fail(StatusCode::InvalidArgument, "request binary is not a readable PNG");
  }
  return open_flat(options, binary.data(), binary.size(), w, h, "open_png");
}

StagedOpen Kernel::open_flat(const OpenOptions &options, const std::uint8_t *data, std::size_t size, int w, int h,
                             const char *kind) {
  check_canvas(w, h);
  ImportEstimate estimate;
  if (estimate_image(data, size, estimate)) {
    admit(estimate.bytes, estimate.partial, open_label(options));
  }
  auto doc = new_document(options.name.get(), w, h);
  Layer layer;
  layer.id = "L" + std::to_string(++next_layer_id_);
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(w, h);
  decode_background(data, size, layer, doc->state, pool_);
  const int orientation = image_orientation(data, size);
  if (orientation != 1) {
    layer.raster = orient_raster(std::move(layer.raster), orientation, pool_);
    if (layer.low.width() > 0) {
      layer.low = orient_raster(std::move(layer.low), orientation, pool_);
    }
    doc->state.width = layer.raster.width();
    doc->state.height = layer.raster.height();
  }
  if (sniff_image(data, size) == ImageFormat::Gif) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    read_pixels(layer.raster, IRect{0, 0, w, h}, rgba.data(), static_cast<std::size_t>(w) * 4, pool_);
    const std::vector<std::uint8_t> opaque = opaque_pixels(rgba, 1);
    std::vector<PaletteColor> palette;
    std::string error;
    if (!opaque.empty() && build_palette(opaque.data(), opaque.size() / 4, "exact", 256, palette, error)) {
      doc->state.palette = std::move(palette);
      doc->state.palette_lut = palette_lut(doc->state.palette, pool_);
    }
  }
  doc->state.layers.push_back(std::move(layer));
  Json report = adopt_profile(doc->state, embedded_icc(data, size), options.policy.get(), pool_);
  import_xmp(doc->state, embedded_xmp(data, size));
  return StagedOpen{std::move(doc), std::nullopt, std::move(report), kind};
}

std::unique_ptr<Document> Kernel::new_document(const std::string &name, int width, int height) {
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(++next_document_id_);
  doc->name = name.empty() ? "Untitled-" + std::to_string(next_document_id_) : name;
  doc->state.width = width;
  doc->state.height = height;
  return doc;
}

StagedOpen Kernel::stage_open_asset(const std::string &asset_id, const OpenOptions &options) {
  MappedFile file = assets_.map(asset_id);
  if (psd_signature(file.data(), file.size())) {
    int pw = 0;
    int ph = 0;
    if (!psd_dimensions(file.data(), file.size(), pw, ph)) {
      fail(StatusCode::InvalidArgument, "asset " + asset_id + " is not a readable PSD");
    }
    check_canvas(pw, ph);
    ImportEstimate estimate;
    if (estimate_psd(file.data(), file.size(), estimate)) {
      admit(estimate.bytes, estimate.partial, open_label(options));
    }
    PsdDocument psd;
    std::string error;
    if (!read_psd(file.data(), file.size(), psd, error, pool_, PsdPixels::Streamed)) {
      fail(StatusCode::InvalidArgument, error);
    }
    psd.fetch = [&file](std::size_t offset, std::size_t size, std::uint8_t *dst) {
      return file.read(offset, size, dst);
    };
    auto doc = new_document(options.name.get(), psd.width, psd.height);
    const ProfilePolicy policy = options.policy.get();
    Json report = import_psd(psd, doc->state, next_layer_id_, doc->generation_clock, pool_, typeset_);
    if (psd.depth == 16) {
      complete_low_planes(doc->state);
    }
    doc->state.gray = psd.color_mode == 1 || psd.color_mode == 0;
    doc->state.bitmap = psd.color_mode == 0;
    if (psd.color_mode == 2) {
      doc->state.palette.assign(psd.palette.begin(), psd.palette.end());
      doc->state.palette_lut = palette_lut(doc->state.palette, pool_);
    }
    Json profile_report = adopt_profile(doc->state, psd.icc, policy, pool_);
    return StagedOpen{std::move(doc), std::move(report), std::move(profile_report), "open_asset"};
  }
  int w = 0;
  int h = 0;
  if (!image_dimensions(file.data(), file.size(), w, h)) {
    fail(StatusCode::InvalidArgument, "asset " + asset_id + " is not a readable PNG, JPEG, GIF, BMP or TIFF");
  }
  return open_flat(options, file.data(), file.size(), w, h, "open_asset");
}

AssetProfile Kernel::asset_profile(const std::string &asset_id) {
  MappedFile file = assets_.map(asset_id);
  const std::vector<std::uint8_t> icc = asset_icc(file.data(), file.size());
  AssetProfile out;
  out.embedded = !icc.empty();
  if (icc.empty()) {
    return out;
  }
  ProfilePtr p = profile_from_icc(icc.data(), icc.size(), out.reason);
  out.supported = p != nullptr;
  if (!p) {
    return out;
  }
  out.name = p->name;
  out.hash = p->hash;
  out.srgb = is_srgb(p.get());
  return out;
}

std::vector<BinarySlice> Kernel::binaries_for(const Json &ops, const std::vector<std::uint8_t> &binary,
                                              MappedFile &mapped) {
  const Json *with_asset = nullptr;
  std::size_t binary_ops = 0;
  for (const Json &op : ops) {
    if (!op.is_object() || !has_field(op, "op") || !op["op"].is_string()) {
      continue;
    }
    if (op_takes_binary(op)) {
      ++binary_ops;
      if (has_field(op, "args") && op["args"].is_object() && has_field(op["args"], "asset_id")) {
        with_asset = &op["args"];
      }
    }
  }
  if (!with_asset) {
    return split_binaries(ops, binary);
  }
  if (binary_ops != 1 || !binary.empty()) {
    fail(StatusCode::InvalidArgument, "an image.place with asset_id must be the only binary op and carry no binary");
  }
  mapped = assets_.map(get_string(*with_asset, "asset_id"));
  return {BinarySlice{mapped.data(), mapped.size()}};
}

void Kernel::close_document(const std::string &document_id) {
  Document &doc = find_document(document_id);
  std::string id = doc.id;
  journal_.remove(id);
  docs_.erase(id);
}

std::vector<CompositeLayer> Kernel::visible_layers(const Document &doc) const { return composite_program(doc.state); }

std::uint64_t Kernel::process_budget() const {
  constexpr std::uint64_t kAssumedPhysical = std::uint64_t{4} << 30;
  return (physical_ > 0 ? physical_ : kAssumedPhysical) / 10 * 7;
}

void Kernel::admit(std::uint64_t estimate, bool partial, const std::string &what) const {
  const std::uint64_t budget = process_budget();
  const std::uint64_t used = footprint_ ? footprint_() : 0;
  const std::uint64_t available = budget > used ? budget - used : 0;
  if (estimate <= available) {
    return;
  }
  std::string message = "Could not " + what + ": it needs about " + human_bytes(estimate) +
                        " of memory once decoded, but only " + human_bytes(available) + " of the editor's " +
                        human_bytes(budget) + " memory budget is free";
  if (partial) {
    message += " (the estimate counts the canvas only because the layer records could not be read)";
  }
  throw MemoryRefusal(message + ".", estimate, available, budget, partial);
}

void Kernel::admit_places(const Json &ops, const std::vector<BinarySlice> &binaries) const {
  std::uint64_t total = 0;
  for (const Json &op : ops) {
    if (!op.is_object() || !has_field(op, "op") || !op["op"].is_string() ||
        op["op"].get<std::string>() != "image.place") {
      continue;
    }
    static const Json kNoArgs = Json::object();
    const Json &args = has_field(op, "args") && op["args"].is_object() ? op["args"] : kNoArgs;
    const std::int64_t at = has_field(args, "binary_index") && args["binary_index"].is_number_integer()
                                ? args["binary_index"].get<std::int64_t>()
                                : 0;
    if (at < 0 || static_cast<std::size_t>(at) >= binaries.size()) {
      continue;
    }
    ImportEstimate estimate;
    const BinarySlice &slice = binaries[static_cast<std::size_t>(at)];
    if (estimate_image(slice.data, slice.size, estimate)) {
      total += estimate.bytes;
    }
  }
  if (total > 0) {
    admit(total, false, "place the image");
  }
}

}
