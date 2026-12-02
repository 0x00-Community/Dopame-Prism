#include "editor/document/kernel.hpp"

#include "editor/assets/gif_codec.hpp"
#include "editor/assets/image_codec.hpp"
#include "editor/assets/png_codec.hpp"
#include "editor/assets/psd_codec.hpp"
#include "editor/assets/raster_formats.hpp"
#include "editor/base/color_profile.hpp"
#include "editor/base/limits.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/args.hpp"
#include "editor/document/asset_args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd_document.hpp"
#include "editor/operators/layer_mask.hpp"
#include "editor/operators/palette.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/operators/resize.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <optional>
#include <sys/stat.h>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#include "kernel_internal.hpp"

namespace editor {

using kernel_internal::opaque_pixels;

namespace {

enum class ExportFormat : std::uint8_t { Png, Jpeg, Gif, Tiff, Bmp, Psd };

constexpr NameEntry<ExportFormat> kExportFormats[] = {
    {"png", ExportFormat::Png}, {"jpeg", ExportFormat::Jpeg}, {"gif", ExportFormat::Gif},
    {"tiff", ExportFormat::Tiff}, {"bmp", ExportFormat::Bmp}, {"psd", ExportFormat::Psd}};

constexpr NameEntry<ExportFormat> kExportExtensions[] = {
    {".png", ExportFormat::Png}, {".jpg", ExportFormat::Jpeg}, {".gif", ExportFormat::Gif},
    {".tif", ExportFormat::Tiff}, {".bmp", ExportFormat::Bmp}, {".psd", ExportFormat::Psd}};

DocState solo_layer(const DocState &state, const std::string &id) {
  const int target = find_layer(state, id);
  if (target < 0) {
    fail(StatusCode::NotFound, "no layer " + id);
  }
  std::unordered_set<std::string> keep;
  for (std::string at = id; !at.empty();) {
    keep.insert(at);
    const int i = find_layer(state, at);
    at = i < 0 ? std::string() : state.layers[static_cast<std::size_t>(i)].parent;
  }
  DocState out = state;
  for (Layer &l : out.layers) {
    if (keep.count(l.id) != 0) {
      l.visible = true;
      continue;
    }
    std::string at = l.parent;
    bool inside = false;
    while (!at.empty() && !inside) {
      inside = at == id;
      const int i = find_layer(state, at);
      at = i < 0 ? std::string() : state.layers[static_cast<std::size_t>(i)].parent;
    }
    if (!inside) {
      l.visible = false;
    }
  }
  return out;
}

IRect alpha_bounds(const std::vector<CompositeLayer> &layers, int width, int height, ThreadPool &pool) {
  constexpr int kRows = 256;
  const std::size_t stride = static_cast<std::size_t>(width) * 4;
  std::vector<std::uint8_t> band(stride * kRows);
  int x0 = width;
  int y0 = height;
  int x1 = -1;
  int y1 = -1;
  for (int y = 0; y < height; y += kRows) {
    const int rows = std::min(kRows, height - y);
    composite_region(layers, IRect{0, y, width, rows}, band.data(), stride, pool);
    for (int r = 0; r < rows; ++r) {
      const std::uint8_t *p = band.data() + static_cast<std::size_t>(r) * stride;
      for (int x = 0; x < width; ++x) {
        if (p[x * 4 + 3] != 0) {
          x0 = std::min(x0, x);
          x1 = std::max(x1, x);
          y0 = std::min(y0, y + r);
          y1 = std::max(y1, y + r);
        }
      }
    }
  }
  return x1 < 0 ? IRect{0, 0, 0, 0} : IRect{x0, y0, x1 - x0 + 1, y1 - y0 + 1};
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
  ExportFormat format = ExportFormat::Png;
  if (!find_name(kExportFormats, get_string_or(payload, "format", "png"), format)) {
    fail(StatusCode::Unsupported, "export format must be " + name_list(kExportFormats, false));
  }
  std::int64_t quality = get_int_or(payload, "quality", 90);
  if (quality < 1 || quality > 100) {
    fail(StatusCode::InvalidArgument, "quality must be between 1 and 100");
  }
  const std::string solo = get_string_or(payload, "layer", "");
  const bool trim = get_bool_or(payload, "trim", false);
  if (format == ExportFormat::Psd && (!solo.empty() || trim)) {
    fail(StatusCode::InvalidArgument, "layer and trim do not apply to psd export");
  }
  const double factor = has_field(payload, "scale") ? get_number_in(payload, "scale", 0.01, 16.0) : 1.0;
  if (has_field(payload, "scale") && (has_field(payload, "width") || has_field(payload, "height"))) {
    fail(StatusCode::InvalidArgument, "scale cannot be combined with width or height");
  }
  const DocState solo_state = solo.empty() ? DocState{} : solo_layer(doc.state, solo);
  const DocState &source_state = solo.empty() ? doc.state : solo_state;
  const std::vector<CompositeLayer> layers = composite_program(source_state);
  const int solo_at = solo.empty() ? -1 : editor::find_layer(doc.state, solo);
  const Layer *board = solo_at >= 0 && doc.state.layers[static_cast<std::size_t>(solo_at)].artboard
                           ? &doc.state.layers[static_cast<std::size_t>(solo_at)]
                           : nullptr;
  const IRect canvas{0, 0, doc.state.width, doc.state.height};
  const IRect area = trim    ? alpha_bounds(layers, doc.state.width, doc.state.height, pool_)
                     : board ? intersect(board->artboard->rect, canvas)
                             : canvas;
  if (area.empty()) {
    return {Json{{"empty", true}, {"width", 0}, {"height", 0}, {"format", name_of(kExportFormats, format)}}, {}};
  }
  const int ox = area.x;
  const int oy = area.y;
  const int dw = area.w;
  const int dh = area.h;
  const int sw = std::max(1, static_cast<int>(std::lround(dw * factor)));
  const int sh = std::max(1, static_cast<int>(std::lround(dh * factor)));
  const int w = format == ExportFormat::Psd ? dw : static_cast<int>(get_int_or(payload, "width", sw));
  const int h = format == ExportFormat::Psd ? dh : static_cast<int>(get_int_or(payload, "height", sh));
  if (w < 1 || h < 1 || w > kMaxCanvas || h > kMaxCanvas) {
    fail(StatusCode::InvalidArgument, "export width and height must be 1.." + std::to_string(kMaxCanvas));
  }
  const bool scaled = w != dw || h != dh;
  std::optional<Rgba8> matte;
  if (has_field(payload, "matte")) {
    matte = parse_color(payload["matte"], 3, "matte");
  }
  Raster resized;
  if (scaled) {
    Raster full(dw, dh);
    constexpr int kRows = 256;
    std::vector<std::uint8_t> band(static_cast<std::size_t>(dw) * 4 * kRows);
    for (int y = 0; y < dh; y += kRows) {
      const int rows = std::min(kRows, dh - y);
      composite_region(layers, IRect{ox, oy + y, dw, rows}, band.data(), static_cast<std::size_t>(dw) * 4, pool_);
      write_pixels(full, 0, y, band.data(), dw, rows, static_cast<std::size_t>(dw) * 4, pool_);
    }
    resized = std::move(resample_layers({&full}, w, h, Resample::Bicubic, pool_).front());
  }
  const std::string name = get_string_or(payload, "name", doc.name + name_of(kExportExtensions, format));
  const bool to_srgb = get_bool_or(payload, "convert_srgb", false) && format != ExportFormat::Psd;
  const ColorProfile *profile = to_srgb ? srgb_profile().get() : doc.state.profile.get();
  const bool convert = to_srgb && !is_srgb(doc.state.profile.get());
  const ColorTransform transform(doc.state.profile ? *doc.state.profile : *srgb_profile(), *srgb_profile());
  const std::vector<std::uint8_t> icc =
      get_bool_or(payload, "embed_profile", true) && profile ? profile->icc : std::vector<std::uint8_t>{};
  const std::string xmp = doc.state.info.is_object() && !doc.state.info.empty() ? info_xmp(doc.state.info) : std::string();
  auto composite_rows = [&](int y, int rows, std::uint8_t *rgba, std::size_t stride) {
    if (scaled) {
      read_pixels(resized, IRect{0, y, w, rows}, rgba, stride, pool_);
    } else {
      composite_region(layers, IRect{ox, oy + y, w, rows}, rgba, stride, pool_);
    }
    if (matte) {
      const Rgba8 m = *matte;
      pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        std::uint8_t *p = rgba + r * stride;
        for (int x = 0; x < w; ++x, p += 4) {
          const unsigned a = p[3];
          for (int c = 0; c < 3; ++c) {
            p[c] = static_cast<std::uint8_t>((p[c] * a + m[static_cast<std::size_t>(c)] * (255u - a) + 127u) / 255u);
          }
          p[3] = 255;
        }
      });
    }
    if (convert) {
      pool_.parallel_for(static_cast<std::size_t>(rows),
                         [&](std::size_t r) { transform.apply_rgba(rgba + r * stride, static_cast<std::size_t>(w)); });
    }
  };
  AssetInfo info;
  Json report;
  if (format == ExportFormat::Psd) {
    OutputAsset out(assets_, name, "image/vnd.adobe.photoshop");
    report = export_psd(
        doc.state, layers, [&](const std::uint8_t *data, std::size_t size) { out.append(data, size); }, pool_,
        typeset_);
    info = out.close();
  } else if (format == ExportFormat::Png) {
    OutputAsset out(assets_, name, "image/png");
    const bool deep = doc.state.depth == 16 && !convert && !scaled && !matte;
    const std::size_t line = static_cast<std::size_t>(w) * 8;
    auto deep_rows = [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
      std::vector<std::uint8_t> split(line * static_cast<std::size_t>(rows));
      composite_region_deep(layers, IRect{ox, oy + y, w, rows}, split.data(), line, pool_);
      pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        const std::uint8_t *p = split.data() + r * line;
        std::uint8_t *o = dst + r * stride;
        for (int x = 0; x < w; ++x) {
          for (int c = 0; c < 4; ++c) {
            o[x * 8 + c * 2] = p[x * 8 + c];
            o[x * 8 + c * 2 + 1] = p[x * 8 + 4 + c];
          }
        }
      });
    };
    const BandSource source = deep ? BandSource(deep_rows) : BandSource(composite_rows);
    bool ok = encode_png_bands(w, h, source,
                               with_png_icc(with_png_xmp([&](const std::uint8_t *data, std::size_t size) { out.append(data, size); }, xmp),
                                            icc, profile ? profile->name : std::string()),
                               &pool_, kPngDefaultLevel, std::size_t{16} << 20, deep ? 16 : 8);
    if (deep) {
      report = Json{{"preserved", Json::array({"16 bits per channel"})}, {"degraded", Json::array()}, {"lost", Json::array()}};
    }
    if (!ok) {
      fail(StatusCode::InternalError, "png encoding failed");
    }
    info = out.close();
  } else if (format == ExportFormat::Tiff || format == ExportFormat::Bmp) {
    const std::size_t stride = static_cast<std::size_t>(w) * 4;
    std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(h));
    constexpr int kBand = 256;
    for (int y = 0; y < h; y += kBand) {
      composite_rows(y, std::min(kBand, h - y), rgba.data() + static_cast<std::size_t>(y) * stride, stride);
    }
    const std::vector<std::uint8_t> encoded = format == ExportFormat::Tiff ? encode_tiff_rgba(w, h, rgba.data(), icc, xmp)
                                                                           : encode_bmp_rgb(w, h, rgba.data());
    info = assets_.put(name, format == ExportFormat::Tiff ? "image/tiff" : "image/bmp", encoded.data(), encoded.size());
  } else if (format == ExportFormat::Gif) {
    const std::size_t stride = static_cast<std::size_t>(w) * 4;
    std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(h));
    constexpr int kBand = 256;
    for (int y = 0; y < h; y += kBand) {
      composite_rows(y, std::min(kBand, h - y), rgba.data() + static_cast<std::size_t>(y) * stride, stride);
    }
    const std::size_t n = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
    bool clear = false;
    for (std::size_t i = 0; i < n && !clear; ++i) {
      clear = rgba[i * 4 + 3] < 128;
    }
    std::vector<PaletteColor> palette;
    PaletteLut lut;
    bool dither = get_bool_or(payload, "dither", true);
    const std::int64_t colors = get_int_or(payload, "colors", 256);
    if (colors < 2 || colors > 256) {
      fail(StatusCode::InvalidArgument, "colors must be 2..256");
    }
    if (!doc.state.palette.empty() && !scaled && !clear && doc.state.palette.size() <= static_cast<std::size_t>(colors)) {
      palette = doc.state.palette;
      lut = doc.state.palette_lut ? doc.state.palette_lut : palette_lut(palette, pool_);
      dither = false;
    } else {
      const std::vector<std::uint8_t> opaque = opaque_pixels(rgba, 128);
      if (opaque.empty()) {
        palette.push_back({0, 0, 0});
      } else {
        std::string error;
        if (!build_palette(opaque.data(), opaque.size() / 4, "selective", static_cast<int>(clear ? colors - 1 : colors), palette, error)) {
          fail(StatusCode::InternalError, "gif palette failed: " + error);
        }
      }
      lut = palette_lut(palette, pool_);
    }
    const int transparent = clear ? static_cast<int>(palette.size()) : -1;
    std::vector<std::array<std::uint8_t, 3>> table(palette.begin(), palette.end());
    const std::vector<std::uint8_t> indices = index_pixels(rgba.data(), w, h, palette, lut, dither, transparent);
    const std::vector<std::uint8_t> encoded = encode_gif(w, h, table, indices.data(), transparent);
    info = assets_.put(name, "image/gif", encoded.data(), encoded.size());
    report = Json{{"preserved", Json::array({std::to_string(palette.size()) + " colors" + (clear ? " plus transparency" : "")})},
                  {"degraded", Json::array()},
                  {"lost", Json::array()}};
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
    ByteBuffer encoded = jpeg_with_xmp(jpeg_with_icc(encode_jpeg_rgb(rgb.data(), w, h, static_cast<int>(quality)), icc), xmp);
    if (encoded.empty()) {
      fail(StatusCode::InternalError, "jpeg encoding failed");
    }
    info = assets_.put(name, "image/jpeg", encoded.data(), encoded.size());
  }
  Json result = asset_json(info);
  result["width"] = w;
  result["height"] = h;
  result["x"] = ox;
  result["y"] = oy;
  result["format"] = name_of(kExportFormats, format);
  result["profile"] = icc.empty() ? Json(nullptr) : Json(profile->name);
  if (!report.is_null()) {
    result["export_report"] = std::move(report);
  }
  return {std::move(result), {}};
}

}
