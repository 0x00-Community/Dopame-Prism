#include "editor/kernel.hpp"

#include "editor/args.hpp"
#include "editor/asset_args.hpp"
#include "editor/color_profile.hpp"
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

namespace {

const Layer *plain_layer(const DocState &state) {
  const Layer *only = nullptr;
  for (const Layer &l : state.layers) {
    if (l.group) {
      return nullptr;
    }
    if (!l.visible) {
      continue;
    }
    if (only) {
      return nullptr;
    }
    only = &l;
  }
  if (!only || only->adjust || only->clipped || only->opacity < 1.0 || only->fill < 1.0 ||
      only->blend != BlendMode::Normal || (only->mask && only->mask->enabled) ||
      (only->style && only->style->any_enabled()) || only->low.width() != only->raster.width()) {
    return nullptr;
  }
  return only;
}

}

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
  const bool to_srgb = get_bool_or(payload, "convert_srgb", false) && format != "psd";
  const ColorProfile *profile = to_srgb ? srgb_profile().get() : doc.state.profile.get();
  const bool convert = to_srgb && !is_srgb(doc.state.profile.get());
  const ColorTransform transform(doc.state.profile ? *doc.state.profile : *srgb_profile(), *srgb_profile());
  const std::vector<std::uint8_t> icc =
      get_bool_or(payload, "embed_profile", true) && profile ? profile->icc : std::vector<std::uint8_t>{};
  auto composite_rows = [&](int y, int rows, std::uint8_t *rgba, std::size_t stride) {
    composite_region(layers, IRect{0, y, w, rows}, rgba, stride, pool_);
    if (convert) {
      pool_.parallel_for(static_cast<std::size_t>(rows),
                         [&](std::size_t r) { transform.apply_rgba(rgba + r * stride, static_cast<std::size_t>(w)); });
    }
  };
  AssetInfo info;
  Json report;
  if (format == "psd") {
    OutputAsset out(assets_, name, "image/vnd.adobe.photoshop");
    report = export_psd(
        doc.state, layers, [&](const std::uint8_t *data, std::size_t size) { out.append(data, size); }, pool_);
    info = out.close();
  } else if (format == "png") {
    OutputAsset out(assets_, name, "image/png");
    const bool deep = doc.state.depth == 16 && !convert;
    const Layer *plain = deep ? plain_layer(doc.state) : nullptr;
    const std::size_t line = static_cast<std::size_t>(w) * 4;
    auto deep_rows = [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
      std::vector<std::uint8_t> hi(line * static_cast<std::size_t>(rows));
      std::vector<std::uint8_t> lo(plain ? hi.size() : 0);
      if (plain) {
        read_pixels(plain->raster, IRect{0, y, w, rows}, hi.data(), line, pool_);
        read_pixels(plain->low, IRect{0, y, w, rows}, lo.data(), line, pool_);
      } else {
        composite_rows(y, rows, hi.data(), line);
      }
      pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        const std::uint8_t *h8 = hi.data() + r * line;
        const std::uint8_t *l8 = plain ? lo.data() + r * line : h8;
        std::uint8_t *o = dst + r * stride;
        for (std::size_t i = 0; i < line; ++i) {
          o[i * 2] = h8[i];
          o[i * 2 + 1] = l8[i];
        }
      });
    };
    const BandSource source = deep ? BandSource(deep_rows) : BandSource(composite_rows);
    bool ok = encode_png_bands(w, h, source,
                               with_png_icc([&](const std::uint8_t *data, std::size_t size) { out.append(data, size); },
                                            icc, profile ? profile->name : std::string()),
                               &pool_, kPngDefaultLevel, std::size_t{16} << 20, deep ? 16 : 8);
    if (deep) {
      report = Json{{"preserved", Json::array({plain ? "16 bits per channel" : "16-bit PNG"})},
                    {"degraded", plain ? Json::array()
                                       : Json::array({"layers composited at 8-bit precision (several layers, a "
                                                      "mask, a style or a blend mode)"})},
                    {"lost", Json::array()}};
    }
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
      composite_rows(y, rows, band.data(), stride);
      pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        const std::uint8_t *src = band.data() + r * stride;
        std::uint8_t *dst = rgb.data() + (static_cast<std::size_t>(y) + r) * static_cast<std::size_t>(w) * 3;
        flatten_over_white(src, dst, w);
      });
    }
    ByteBuffer encoded = jpeg_with_icc(encode_jpeg_rgb(rgb.data(), w, h, static_cast<int>(quality)), icc);
    if (encoded.empty()) {
      fail(StatusCode::InternalError, "jpeg encoding failed");
    }
    info = assets_.put(name, "image/jpeg", encoded.data(), encoded.size());
  }
  Json result = asset_json(info);
  result["width"] = w;
  result["height"] = h;
  result["format"] = format;
  result["profile"] = icc.empty() ? Json(nullptr) : Json(profile->name);
  if (!report.is_null()) {
    result["export_report"] = std::move(report);
  }
  return {std::move(result), {}};
}

}
