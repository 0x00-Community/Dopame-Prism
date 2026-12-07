#include "editor/document/kernel/kernel.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/fault.hpp"
#include "editor/base/sha256.hpp"
#include "editor/color/color_convert.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/palette.hpp"
#include "editor/operators/geometry/rotate.hpp"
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
        if (layer.low.width() > 0) {
          layer.low = layer.raster;
        }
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
    : pool_(pool), assets_(assets), history_(memory_), persistence_(pool, journal), readers_(pool), exporters_(pool, assets, typeset_) {
  persistence_.load_receipts();
  persistence_.reserve_ids(documents_);
}

Document &Kernel::install_document(std::unique_ptr<Document> doc, const std::string &kind) {
  // Everything the install needs is allocated before the reservation and the first record; once the record is on
  // disk the document and its receipt are published without anything that can fail.
  DocumentTable::Slot slot = documents_.stage(doc->id);
  StagedReceipt staged = persistence_.stage_receipt(doc->id, request_, "");
  persistence_.reserve(request_, doc->id);
  const std::int64_t time = persistence_.journal_document(*doc, kind, request_);
  persistence_.publish_receipt(staged, doc->revision, time);
  Document &installed = documents_.install(std::move(slot), std::move(doc));
  (void)EDITOR_FAULT("install.published");
  return installed;
}

std::string asset_lease(AssetStore &assets, const Json &args) {
  const bool by_lease = has_field(args, "asset_id");
  const bool by_content = has_field(args, "asset_sha256") || has_field(args, "asset_size");
  if (by_lease == by_content) {
    fail(StatusCode::InvalidArgument, "name the asset either by asset_id or by asset_sha256 and asset_size");
  }
  if (by_lease) {
    return get_string(args, "asset_id");
  }
  const std::string sha = get_string(args, "asset_sha256");
  if (sha.size() != 64 || sha.find_first_not_of("0123456789abcdef") != std::string::npos) {
    fail(StatusCode::InvalidArgument, "asset_sha256 must be 64 lowercase hex digits");
  }
  const std::int64_t size = get_int_in(args, "asset_size", 0, static_cast<std::int64_t>(kMaxAssetBytes));
  return assets.find_content(sha, static_cast<std::uint64_t>(size));
}

std::uint64_t Kernel::prepare_open(StagedOpen &staged) {
  const std::uint64_t number = documents_.reserve_number();
  const std::string id = "D" + std::to_string(number);
  staged.slot = documents_.stage(id);
  staged.receipt = persistence_.stage_receipt(id, staged.request, "");
  persistence_.reserve(staged.request, id);
  return number;
}

void Kernel::journal_open(StagedOpen &staged) {
  staged.time_ms = persistence_.journal_document(*staged.doc, staged.kind, staged.request);
}

const Document &Kernel::adopt(StagedOpen &staged) noexcept {
  persistence_.publish_receipt(staged.receipt, staged.doc->revision, staged.time_ms);
  return documents_.install(std::move(staged.slot), std::move(staged.doc));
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
  layer.id = documents_.next_layer_id();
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
  auto doc = new_document(options, w, h);
  Layer layer;
  layer.id = documents_.next_layer_id();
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
  const ImageMode mode = image_mode(data, size);
  doc->state.gray = mode != ImageMode::Rgb;
  doc->state.bitmap = mode == ImageMode::Bitmap;
  Json report = adopt_profile(doc->state, embedded_icc(data, size), options.policy.get(), pool_);
  import_xmp(doc->state, embedded_xmp(data, size));
  std::optional<Json> import;
  if (doc->state.depth == 16 && report.value("action", "") == "converted") {
    import = Json{{"preserved", Json::array({"16 bits per channel"})},
                  {"degraded", Json::array({"colors converted to sRGB at 8 bits per channel"})},
                  {"lost", Json::array()}};
  }
  return StagedOpen{std::move(doc), std::move(import), std::move(report), kind};
}

std::unique_ptr<Document> Kernel::new_document(const OpenOptions &options, int width, int height) {
  auto doc = std::make_unique<Document>();
  const std::string &name = options.name.get();
  const std::uint64_t number = options.number != 0 ? options.number : documents_.reserve_number();
  doc->id = "D" + std::to_string(number);
  doc->name = name.empty() ? "Untitled-" + std::to_string(number) : name;
  doc->state.width = width;
  doc->state.height = height;
  return doc;
}

StagedOpen Kernel::open_raw(const OpenOptions &options, const std::uint8_t *data, std::size_t size,
                            const RawLayout &l) {
  std::string error;
  if (!check_raw_layout(l, size, error)) {
    fail(StatusCode::InvalidArgument, error);
  }
  check_canvas(l.width, l.height);
  const int w = l.width;
  const int h = l.height;
  const int color = l.channels >= 3 ? 3 : 1;
  const int extras = l.channels - color;
  const bool deep = l.depth == 16;
  const std::size_t pixels = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  admit(tile_grid_bytes(w, h) * (deep ? 2 : 1) + static_cast<std::uint64_t>(extras) * pixels * 2, false,
        open_label(options));
  auto doc = new_document(options, w, h);
  Layer layer;
  layer.id = documents_.next_layer_id();
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(w, h);
  Raster low = deep ? Raster(w, h) : Raster();
  std::vector<std::vector<std::uint8_t>> alphas(static_cast<std::size_t>(extras), std::vector<std::uint8_t>(pixels));
  const std::size_t b = deep ? 2 : 1;
  const std::size_t band_pixels = static_cast<std::size_t>(w) * static_cast<std::size_t>(std::min(raw_band_rows(l), h));
  std::vector<std::uint8_t> hi(band_pixels * 4);
  std::vector<std::uint8_t> lo(deep ? hi.size() : 0);
  const bool ok = decode_raw(
      data, size, l,
      [&](int y, int rows, const std::uint8_t *planes) {
        const std::size_t n = static_cast<std::size_t>(rows) * static_cast<std::size_t>(w);
        const std::size_t slice = n * b;
        pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
          for (std::size_t i = r * static_cast<std::size_t>(w); i < (r + 1) * static_cast<std::size_t>(w); ++i) {
            for (std::size_t k = 0; k < 3; ++k) {
              const std::uint8_t *s = planes + (color == 3 ? k : 0) * slice + i * b;
              hi[i * 4 + k] = s[0];
              if (deep) {
                lo[i * 4 + k] = s[1];
              }
            }
            hi[i * 4 + 3] = 255;
            if (deep) {
              lo[i * 4 + 3] = 255;
            }
          }
        });
        write_pixels(layer.raster, 0, y, hi.data(), w, rows, static_cast<std::size_t>(w) * 4, pool_);
        if (deep) {
          write_plane(low, 0, y, lo.data(), w, rows, static_cast<std::size_t>(w) * 4, pool_);
        }
        for (int e = 0; e < extras; ++e) {
          const std::uint8_t *s = planes + static_cast<std::size_t>(color + e) * slice;
          std::uint8_t *dst = alphas[static_cast<std::size_t>(e)].data() + static_cast<std::size_t>(y) * w;
          for (std::size_t i = 0; i < n; ++i) {
            dst[i] = s[i * b];
          }
        }
      },
      error);
  if (!ok) {
    fail(StatusCode::InvalidArgument, error);
  }
  if (deep) {
    layer.low = std::move(low);
    doc->state.depth = 16;
  }
  doc->state.layers.push_back(std::move(layer));
  doc->state.gray = color == 1;
  for (int e = 0; e < extras; ++e) {
    AlphaChannel ch;
    ch.id = "C" + std::to_string(e + 1);
    ch.name = "Alpha " + std::to_string(e + 1);
    ch.mask.value = 0;
    ch.mask.grid = mask_from_bytes(w, h, 0, IRect{0, 0, w, h}, alphas[static_cast<std::size_t>(e)].data(),
                                   static_cast<std::size_t>(w), pool_);
    doc->state.channels.push_back(std::move(ch));
    alphas[static_cast<std::size_t>(e)] = {};
  }
  Json preserved = Json::array({std::string(color == 3 ? "RGB" : "Grayscale") + " at " + std::to_string(l.depth) +
                                " bits per channel"});
  Json degraded = Json::array();
  if (extras > 0) {
    preserved.push_back(std::to_string(extras) + " alpha channels");
    if (deep) {
      degraded.push_back("alpha channels kept at 8 bits");
    }
  }
  Json report{{"preserved", preserved}, {"degraded", degraded}, {"lost", Json::array()}};
  Json profile_report = adopt_profile(doc->state, {}, options.policy.get(), pool_);
  return StagedOpen{std::move(doc), std::move(report), std::move(profile_report), "open_raw"};
}

StagedOpen Kernel::stage_open_asset(const std::string &asset_id, const OpenOptions &options) {
  MappedFile file = assets_.map(asset_id);
  if (const std::optional<RawLayout> &raw = options.raw.get()) {
    return open_raw(options, file.data(), file.size(), *raw);
  }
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
    auto doc = new_document(options, psd.width, psd.height);
    const ProfilePolicy policy = options.policy.get();
    Json report = import_psd(psd, doc->state, documents_.layer_counter(), doc->generation_clock, pool_, typeset_);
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
    fail(StatusCode::InvalidArgument, "asset " + asset_id + " is not a readable PNG, JPEG, GIF, BMP, TIFF, Portable Bit Map or Targa image");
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
      if (has_field(op, "args") && op["args"].is_object() &&
          (has_field(op["args"], "asset_id") || has_field(op["args"], "asset_sha256"))) {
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
  mapped = assets_.map(asset_lease(assets_, *with_asset));
  return {BinarySlice{mapped.data(), mapped.size()}};
}

void Kernel::close_document(const std::string &document_id) {
  Document &doc = documents_.find(document_id);
  std::string id = doc.id;
  persistence_.remove(doc);
  documents_.erase(id);
}

std::uint64_t Kernel::process_budget() const {
  constexpr std::uint64_t kAssumedPhysical = std::uint64_t{4} << 30;
  return (memory_.physical > 0 ? memory_.physical : kAssumedPhysical) / 10 * 7;
}

void Kernel::admit(std::uint64_t estimate, bool partial, const std::string &what) const {
  const std::uint64_t budget = process_budget();
  const std::uint64_t used = memory_.footprint ? memory_.footprint() : 0;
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
