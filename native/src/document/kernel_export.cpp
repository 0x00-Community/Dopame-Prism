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

namespace editor {

Reply Kernel::export_png(const Json &payload) {
  Document &doc = document_for(payload);
  IRect canvas{0, 0, doc.state.width, doc.state.height};
  Blob pixels = make_blob(static_cast<std::size_t>(doc.state.width) * static_cast<std::size_t>(doc.state.height) * 4);
  composite_region(visible_layers(doc), canvas, pixels.bytes(), static_cast<std::size_t>(doc.state.width) * 4, pool_);
  ByteBuffer png = encode_png(pixels.bytes(), doc.state.width, doc.state.height,
                              static_cast<std::size_t>(doc.state.width) * 4, &pool_);
  if (png.empty()) {
    fail(StatusCode::InternalError, "PNG encoding failed");
  }
  if (png.size() > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "encoded PNG exceeds max_bin");
  }
  Json result{{"width", doc.state.width}, {"height", doc.state.height}, {"bytes", png.size()}};
  return {std::move(result), blob_from(std::move(png))};
}

Reply Kernel::export_asset(const Json &payload) {
  Document &doc = document_for(payload);
  const std::string format = get_string_or(payload, "format", "png");
  if (format != "png" && format != "jpeg" && format != "psd") {
    fail(StatusCode::Unsupported, "export format must be png, jpeg or psd");
  }
  std::int64_t quality = get_int_or(payload, "quality", 90);
  if (quality < 1 || quality > 100) {
    fail(StatusCode::InvalidArgument, "quality must be between 1 and 100");
  }
  const int w = doc.state.width;
  const int h = doc.state.height;
  const std::vector<CompositeLayer> layers = visible_layers(doc);
  const std::string ext = format == "png" ? ".png" : format == "psd" ? ".psd" : ".jpg";
  const std::string name = get_string_or(payload, "name", doc.name + ext);
  AssetInfo info;
  Json report;
  if (format == "psd") {
    OutputAsset out(assets_, name, "image/vnd.adobe.photoshop");
    report = export_psd(
        doc.state, layers, [&](const std::uint8_t *data, std::size_t size) { out.append(data, size); }, pool_);
    info = out.close();
  } else if (format == "png") {
    OutputAsset out(assets_, name, "image/png");
    bool ok = encode_png_bands(
        w, h,
        [&](int y, int rows, std::uint8_t *rgba, std::size_t stride) {
          composite_region(layers, IRect{0, y, w, rows}, rgba, stride, pool_);
        },
        [&](const std::uint8_t *data, std::size_t size) { out.append(data, size); }, &pool_);
    if (!ok) {
      fail(StatusCode::InternalError, "png encoding failed");
    }
    info = out.close();
  } else {
    const std::size_t stride = static_cast<std::size_t>(w) * 4;
    constexpr int kBand = 256;
    ByteBuffer rgb(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3);
    ByteBuffer band(stride * kBand);
    for (int y = 0; y < h; y += kBand) {
      const int rows = std::min(kBand, h - y);
      composite_region(layers, IRect{0, y, w, rows}, band.data(), stride, pool_);
      pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        const std::uint8_t *src = band.data() + r * stride;
        std::uint8_t *dst = rgb.data() + (static_cast<std::size_t>(y) + r) * static_cast<std::size_t>(w) * 3;
        for (int x = 0; x < w; ++x) {
          const unsigned a = src[x * 4 + 3];
          for (int c = 0; c < 3; ++c) {
            dst[x * 3 + c] = static_cast<std::uint8_t>((src[x * 4 + c] * a + 255u * (255u - a) + 127u) / 255u);
          }
        }
      });
    }
    ByteBuffer encoded = encode_jpeg_rgb(rgb.data(), w, h, static_cast<int>(quality));
    if (encoded.empty()) {
      fail(StatusCode::InternalError, "jpeg encoding failed");
    }
    info = assets_.put(name, "image/jpeg", encoded.data(), encoded.size());
  }
  Json result = asset_json(info);
  result["width"] = w;
  result["height"] = h;
  result["format"] = format;
  if (!report.is_null()) {
    result["export_report"] = std::move(report);
  }
  return {std::move(result), {}};
}

}
