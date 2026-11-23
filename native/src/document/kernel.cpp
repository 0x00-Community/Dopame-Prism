#include "editor/kernel.hpp"

#include "editor/args.hpp"
#include "editor/frame.hpp"
#include "editor/image_codec.hpp"
#include "editor/layer_mask.hpp"
#include "editor/layer_tree.hpp"
#include "editor/png_codec.hpp"
#include "editor/psd_codec.hpp"
#include "editor/psd_document.hpp"
#include "editor/raster_ops.hpp"
#include "editor/sha256.hpp"
#include "editor/thread_pool.hpp"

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

void check_canvas(std::int64_t width, std::int64_t height) {
  if (width <= 0 || height <= 0) {
    fail(StatusCode::InvalidArgument, "width and height must be >= 1");
  }
  if (width > kMaxCanvas || height > kMaxCanvas) {
    fail(StatusCode::OutOfBudget, "canvas larger than max_canvas " + std::to_string(kMaxCanvas));
  }
}

}

Kernel::Kernel(ThreadPool &pool, Journal &journal, AssetStore &assets)
    : pool_(pool), journal_(journal), assets_(assets) {
  reserve_journal_ids();
}

const Document *Kernel::document(const std::string &id) const {
  auto it = docs_.find(id);
  return it == docs_.end() ? nullptr : it->second.get();
}

Document &Kernel::document_for(const Json &payload) {
  std::string id = get_string(payload, "document_id");
  auto it = docs_.find(id);
  if (it == docs_.end()) {
    fail(StatusCode::NotFound, "document " + id + " not found");
  }
  return *it->second;
}

Document &Kernel::install_document(std::unique_ptr<Document> doc, const std::string &kind) {
  Affected all;
  for (const Layer &l : doc->state.layers) {
    all.created.push_back(l.id);
  }
  Json record{{"kind", kind},
              {"document_id", doc->id},
              {"journal_id", journal_id(doc->revision)},
              {"revision", doc->revision},
              {"time_ms", now_ms()},
              {"tile_size", kTileSize},
              {"snapshot", snapshot_json(*doc)},
              {"tiles", hash_tiles(changed_tiles(DocState{}, doc->state, all))}};
  Json masks = mask_records(DocState{}, doc->state);
  if (!masks.empty()) {
    record["masks"] = std::move(masks);
  }
  persist(*doc, DocState{}, doc->state, all);
  journal_.append(doc->id, dump_line(record));
  Document &ref = *doc;
  docs_[doc->id] = std::move(doc);
  return ref;
}

Reply Kernel::create_document(const Json &payload) {
  std::int64_t width = get_int(payload, "width");
  std::int64_t height = get_int(payload, "height");
  check_canvas(width, height);
  Rgba8 background{{255, 255, 255, 255}};
  if (has_field(payload, "background")) {
    const Json &bg = payload["background"];
    if (bg.is_string()) {
      std::string s = bg.get<std::string>();
      if (s == "transparent") {
        background = {{0, 0, 0, 0}};
      } else if (s != "white") {
        fail(StatusCode::InvalidArgument, "background must be \"white\", \"transparent\" or [r,g,b,a]");
      }
    } else {
      background = parse_color(bg, 4, "background");
    }
  }
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(++next_document_id_);
  doc->name = get_string_or(payload, "name", "Untitled-" + std::to_string(next_document_id_));
  doc->state.width = static_cast<int>(width);
  doc->state.height = static_cast<int>(height);
  Layer layer;
  layer.id = "L" + std::to_string(++next_layer_id_);
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(doc->state.width, doc->state.height);
  fill_raw(layer.raster, background);
  doc->state.layers.push_back(std::move(layer));
  Document &ref = install_document(std::move(doc), "create");
  return {snapshot_json(ref), {}};
}

// Image > Duplicate (protocol §4): a new document with the source's current state
// (layers, masks, styles, channels, paths and selection; tiles shared copy-on-write)
// and a history of its own.
Reply Kernel::duplicate_document(const Json &payload) {
  Document &src = document_for(payload);
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(++next_document_id_);
  doc->name = get_string_or(payload, "name", src.name + " copy");
  doc->state = src.state;
  doc->generation_clock = src.generation_clock;
  Document &ref = install_document(std::move(doc), "duplicate");
  return {snapshot_json(ref), {}};
}

Reply Kernel::open_png(const Json &payload, const std::vector<std::uint8_t> &binary) {
  int w = 0;
  int h = 0;
  if (!png_dimensions(binary.data(), binary.size(), w, h)) {
    fail(StatusCode::InvalidArgument, "request binary is not a readable PNG");
  }
  check_canvas(w, h);
  auto doc = new_document(get_string_or(payload, "name", ""), w, h);
  Layer layer;
  layer.id = "L" + std::to_string(++next_layer_id_);
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(w, h);
  std::string error;
  bool ok = decode_image(
      binary.data(), binary.size(),
      [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
        write_pixels(layer.raster, 0, y, rgba, w, rows, stride, pool_);
      },
      error);
  if (!ok) {
    fail(StatusCode::InvalidArgument, error);
  }
  doc->state.layers.push_back(std::move(layer));
  Document &ref = install_document(std::move(doc), "open_png");
  return {snapshot_json(ref), {}};
}

Reply Kernel::snapshot(const Json &payload) { return {snapshot_json(document_for(payload)), {}}; }

std::unique_ptr<Document> Kernel::new_document(const std::string &name, int width, int height) {
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(++next_document_id_);
  doc->name = name.empty() ? "Untitled-" + std::to_string(next_document_id_) : name;
  doc->state.width = width;
  doc->state.height = height;
  return doc;
}

Reply Kernel::open_asset(const Json &payload) {
  const std::string asset_id = get_string(payload, "asset_id");
  MappedFile file = assets_.map(asset_id);
  if (psd_signature(file.data(), file.size())) {
    PsdDocument psd;
    std::string error;
    if (!read_psd(file.data(), file.size(), psd, error, pool_)) {
      fail(StatusCode::InvalidArgument, error);
    }
    check_canvas(psd.width, psd.height);
    auto doc = new_document(get_string_or(payload, "name", ""), psd.width, psd.height);
    Json report = import_psd(psd, doc->state, next_layer_id_, doc->generation_clock, pool_);
    Document &ref = install_document(std::move(doc), "open_asset");
    Json result = snapshot_json(ref);
    result["import_report"] = std::move(report);
    return {std::move(result), {}};
  }
  int w = 0;
  int h = 0;
  if (!image_dimensions(file.data(), file.size(), w, h)) {
    fail(StatusCode::InvalidArgument, "asset " + asset_id + " is not a readable PNG or JPEG");
  }
  check_canvas(w, h);
  auto doc = new_document(get_string_or(payload, "name", ""), w, h);
  Layer layer;
  layer.id = "L" + std::to_string(++next_layer_id_);
  layer.name = "Background";
  layer.generation = ++doc->generation_clock;
  layer.raster = Raster(w, h);
  std::string error;
  bool ok = decode_image(
      file.data(), file.size(),
      [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
        write_pixels(layer.raster, 0, y, rgba, w, rows, stride, pool_);
      },
      error);
  if (!ok) {
    fail(StatusCode::InvalidArgument, error);
  }
  doc->state.layers.push_back(std::move(layer));
  Document &ref = install_document(std::move(doc), "open_asset");
  return {snapshot_json(ref), {}};
}

std::vector<BinarySlice> Kernel::binaries_for(const Json &ops, const std::vector<std::uint8_t> &binary,
                                              MappedFile &mapped) {
  const Json *with_asset = nullptr;
  std::size_t binary_ops = 0;
  for (const Json &op : ops) {
    if (!op.is_object() || !has_field(op, "op") || !op["op"].is_string()) {
      continue;
    }
    const std::string name = op["op"].get<std::string>();
    if (is_binary_op(name)) {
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

Reply Kernel::close_document(const Json &payload) {
  Document &doc = document_for(payload);
  std::string id = doc.id;
  journal_.remove(id);
  docs_.erase(id);
  return {Json::object(), {}};
}

std::vector<CompositeLayer> Kernel::visible_layers(const Document &doc) const { return composite_program(doc.state); }

}
