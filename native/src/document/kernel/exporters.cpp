#include "editor/document/kernel/exporters.hpp"
#include "editor/document/precision.hpp"

#include "editor/assets/codecs/gif_codec.hpp"
#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/codecs/pnm_codec.hpp"
#include "editor/assets/codecs/raw_codec.hpp"
#include "editor/assets/codecs/raster_formats.hpp"
#include "editor/assets/codecs/tga_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/limits.hpp"
#include "editor/base/sha256.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/filter/palette.hpp"
#include "editor/operators/geometry/resample_rows.hpp"
#include "editor/operators/geometry/resize.hpp"
#include "editor/operators/selection/layer_mask.hpp"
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

int format_channel_bits(const ExportOptions &options) {
  switch (options.format) {
  case ExportFormat::Png:
  case ExportFormat::Tiff:
  case ExportFormat::Psd:
  case ExportFormat::Psb:
  case ExportFormat::Pgm:
  case ExportFormat::Ppm:
  case ExportFormat::Pam:
  case ExportFormat::Raw:
    return 16;
  case ExportFormat::Pbm:
    return 1;
  case ExportFormat::Tga:
    return options.tga_bits == 16 ? 5 : 8;
  case ExportFormat::Jpeg:
  case ExportFormat::Gif:
  case ExportFormat::Bmp:
    break;
  }
  return 8;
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

ByteBuffer Exporters::export_png(const Document &doc) {
  IRect canvas{0, 0, doc.state.width, doc.state.height};
  Blob pixels = make_blob(static_cast<std::size_t>(doc.state.width) * static_cast<std::size_t>(doc.state.height) * 4);
  composite_region(composite_program(doc.state), canvas, pixels.bytes(), static_cast<std::size_t>(doc.state.width) * 4, pool_);
  ByteBuffer png = encode_png(pixels.bytes(), doc.state.width, doc.state.height,
                              static_cast<std::size_t>(doc.state.width) * 4, &pool_);
  if (png.empty()) {
    fail(StatusCode::InternalError, "PNG encoding failed");
  }
  return png;
}

void Exporters::plan_export(const Document &doc, const std::string &solo, bool trim, ExportPlan &plan) {
  if (!solo.empty()) {
    plan.solo_state = solo_layer(doc.state, solo);
  }
  const DocState &source_state = solo.empty() ? doc.state : plan.solo_state;
  plan.layers = composite_program(source_state);
  const int solo_at = solo.empty() ? -1 : editor::find_layer(doc.state, solo);
  const Layer *board = solo_at >= 0 && doc.state.layers[static_cast<std::size_t>(solo_at)].artboard
                           ? &doc.state.layers[static_cast<std::size_t>(solo_at)]
                           : nullptr;
  const IRect canvas{0, 0, doc.state.width, doc.state.height};
  plan.area = trim    ? alpha_bounds(plan.layers, doc.state.width, doc.state.height, pool_)
              : board ? intersect(board->artboard->rect, canvas)
                      : canvas;
}

ExportResult Exporters::export_asset(const Document &doc, const ExportPlan &plan, const ExportOptions &options) {
  const ExportFormat format = options.format;
  const std::vector<CompositeLayer> &layers = plan.layers;
  const int ox = plan.area.x;
  const int oy = plan.area.y;
  const int dw = plan.area.w;
  const int dh = plan.area.h;
  const int w = options.width;
  const int h = options.height;
  const bool flattens = format == ExportFormat::Pbm || format == ExportFormat::Pgm || format == ExportFormat::Ppm ||
                        format == ExportFormat::Raw;
  const std::optional<Rgba8> matte =
      options.matte ? options.matte : flattens ? std::optional<Rgba8>(Rgba8{{255, 255, 255, 255}}) : std::nullopt;
  const bool scaled = w != dw || h != dh;
  const bool layered = format == ExportFormat::Psd || format == ExportFormat::Psb;
  const bool to_srgb = options.convert_srgb && !layered;
  const bool convert = to_srgb && !is_exact_srgb(doc.state.profile.get());
  const int format_bits = format_channel_bits(options);
  const ExportRoute route = route_export(doc.state.depth, format_bits, scaled, matte.has_value(), convert);
  const bool deep = route.deep && !layered;
  Raster resized;
  if (scaled && !deep) {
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
  const std::string &name = options.name;
  const ColorProfile *profile = to_srgb ? srgb_profile().get() : doc.state.profile.get();
  const ColorProfile &doc_profile = doc.state.profile ? *doc.state.profile : *srgb_profile();
  const ColorTransform transform(doc_profile, *srgb_profile(), ColorMatch::Exact);
  const std::vector<std::uint8_t> icc =
      options.embed_profile && profile ? profile->icc : std::vector<std::uint8_t>{};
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
  auto composite16 = [&](const IRect &rect, std::uint16_t *px) {
    const std::size_t line = static_cast<std::size_t>(rect.w) * 8;
    std::vector<std::uint8_t> split(line * static_cast<std::size_t>(rect.h));
    composite_region_deep(layers, rect, split.data(), line, pool_);
    pool_.parallel_for(static_cast<std::size_t>(rect.h), [&](std::size_t r) {
      const std::uint8_t *p = split.data() + r * line;
      std::uint16_t *o = px + r * static_cast<std::size_t>(rect.w) * 4;
      for (int x = 0; x < rect.w; ++x) {
        for (int c = 0; c < 4; ++c) {
          o[x * 4 + c] = static_cast<std::uint16_t>((p[x * 8 + c] << 8) | p[x * 8 + 4 + c]);
        }
      }
    });
  };
  std::optional<RowResamplerF32> resampler;
  if (deep && scaled) {
    resampler.emplace(dw, dh, w, h, Resample::Bicubic,
                      [&](int y, int rows, std::uint16_t *px) { composite16(IRect{ox, oy + y, dw, rows}, px); }, pool_);
  }
  std::optional<ColorTransform16> transform16;
  if (deep && convert) {
    transform16.emplace(doc_profile, *srgb_profile());
  }
  const bool gray_out = deep && (format == ExportFormat::Pgm || (format == ExportFormat::Raw && doc.state.gray));
  const bool staged = scaled || matte || convert || gray_out;
  std::vector<std::uint16_t> wide;
  std::vector<float> unit;
  auto deep_step = [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
    const std::size_t line = static_cast<std::size_t>(w) * 4;
    const std::size_t n = line * static_cast<std::size_t>(rows);
    wide.resize(n);
    if (resampler) {
      unit.resize(n);
      resampler->read(y, rows, unit.data(),
                      matte ? RowResamplerF32::Output::Premultiplied : RowResamplerF32::Output::Straight);
    } else {
      composite16(IRect{ox, oy + y, w, rows}, wide.data());
      if (staged) {
        unit.resize(n);
        pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
          for (std::size_t i = r * line; i < (r + 1) * line; ++i) {
            unit[i] = static_cast<float>(wide[i]) / 65535.0f;
          }
        });
      }
    }
    pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      std::uint16_t *p = wide.data() + r * line;
      if (staged) {
        float *f = unit.data() + r * line;
        if (matte) {
          const Rgba8 m = *matte;
          const bool premultiplied = resampler.has_value();
          for (int x = 0; x < w; ++x) {
            float *q = f + x * 4;
            const float a = q[3];
            for (int c = 0; c < 3; ++c) {
              q[c] = (premultiplied ? q[c] : q[c] * a) + static_cast<float>(m[static_cast<std::size_t>(c)]) / 255.0f * (1.0f - a);
            }
            q[3] = 1.0f;
          }
        }
        if (transform16) {
          transform16->apply_unit(f, static_cast<std::size_t>(w), gray_out);
        }
        if (gray_out) {
          for (int x = 0; x < w; ++x) {
            float *q = f + x * 4;
            q[0] = q[1] = q[2] = 0.30f * q[0] + 0.59f * q[1] + 0.11f * q[2];
          }
        }
        for (std::size_t i = 0; i < line; ++i) {
          const float v = f[i] < 0.0f ? 0.0f : (f[i] > 1.0f ? 1.0f : f[i]);
          p[i] = static_cast<std::uint16_t>(v * 65535.0f + 0.5f);
        }
      }
      std::uint8_t *o = dst + r * stride;
      for (std::size_t i = 0; i < line; ++i) {
        o[i * 2] = static_cast<std::uint8_t>(p[i] >> 8);
        o[i * 2 + 1] = static_cast<std::uint8_t>(p[i] & 255u);
      }
    });
  };
  auto deep_rows = [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
    constexpr int kStep = 64;
    for (int at = 0; at < rows; at += kStep) {
      deep_step(y + at, std::min(kStep, rows - at), dst + static_cast<std::size_t>(at) * stride, stride);
    }
  };
  const std::string narrowed = "16 bits per channel saved as 8 (" + route.narrowed_by + ")";
  AssetInfo info;
  Json report;
  int raw_extras = 0;
  bool wrote_icc = false;
  const bool white = !options.matte || ((*options.matte)[0] == 255 && (*options.matte)[1] == 255 && (*options.matte)[2] == 255);
  const std::string flattened = white ? "transparency flattened over white" : "transparency flattened over the matte color";
  if (layered) {
    OutputAsset out(assets_, name, "image/vnd.adobe.photoshop");
    report = export_psd(
        doc.state, layers, [&](const std::uint8_t *data, std::size_t size) { out.append(data, size); }, pool_,
        typeset_, format == ExportFormat::Psb ? PsdVersion::Psb : PsdVersion::Psd, options.embed_profile, &wrote_icc);
    info = out.close();
  } else if (format == ExportFormat::Png) {
    OutputAsset out(assets_, name, "image/png");
    const BandSource source = deep ? BandSource(deep_rows) : BandSource(composite_rows);
    bool ok = encode_png_bands(w, h, source,
                               with_png_icc(with_png_xmp([&](const std::uint8_t *data, std::size_t size) { out.append(data, size); }, xmp),
                                            icc, profile ? profile->name : std::string()),
                               &pool_, kPngDefaultLevel, std::size_t{16} << 20, deep ? 16 : 8);
    wrote_icc = !icc.empty();
    if (deep) {
      report = Json{{"preserved", Json::array({"16 bits per channel"})}, {"degraded", Json::array()}, {"lost", Json::array()}};
    } else if (doc.state.depth == 16) {
      report = Json{{"preserved", Json::array()}, {"degraded", Json::array({narrowed})}, {"lost", Json::array()}};
    }
    if (!ok) {
      fail(StatusCode::InternalError, "png encoding failed");
    }
    info = out.close();
  } else if (format == ExportFormat::Tiff || format == ExportFormat::Bmp) {
    const std::size_t stride = static_cast<std::size_t>(w) * (deep ? 8 : 4);
    std::vector<std::uint8_t> rgba(stride * static_cast<std::size_t>(h));
    constexpr int kBand = 256;
    for (int y = 0; y < h; y += kBand) {
      std::uint8_t *band = rgba.data() + static_cast<std::size_t>(y) * stride;
      const int rows = std::min(kBand, h - y);
      if (!deep) {
        composite_rows(y, rows, band, stride);
        continue;
      }
      deep_rows(y, rows, band, stride);
      pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
        std::uint8_t *p = band + r * stride;
        for (std::size_t i = 0; i < static_cast<std::size_t>(w) * 4; ++i) {
          std::swap(p[i * 2], p[i * 2 + 1]);
        }
      });
    }
    const std::vector<std::uint8_t> encoded = format == ExportFormat::Tiff
                                                  ? encode_tiff_rgba(w, h, rgba.data(), icc, xmp, deep ? 16 : 8)
                                                  : encode_bmp_rgb(w, h, rgba.data());
    info = assets_.put(name, format == ExportFormat::Tiff ? "image/tiff" : "image/bmp", encoded.data(), encoded.size());
    wrote_icc = format == ExportFormat::Tiff && !icc.empty();
    if (format == ExportFormat::Tiff && doc.state.depth == 16) {
      report = deep ? Json{{"preserved", Json::array({"16 bits per channel"})}, {"degraded", Json::array()}, {"lost", Json::array()}}
                    : Json{{"preserved", Json::array()}, {"degraded", Json::array({narrowed})}, {"lost", Json::array()}};
    }
  } else if (format == ExportFormat::Tga) {
    OutputAsset out(assets_, name, "image/x-tga");
    TgaOptions tga;
    tga.bits = options.tga_bits;
    tga.rle = options.rle;
    tga.gray = doc.state.gray;
    encode_tga(w, h, tga, composite_rows, [&](const std::uint8_t *data, std::size_t size) { out.append(data, size); });
    info = out.close();
    Json preserved = Json::array({tga.gray ? std::string("8-bit Grayscale") : std::to_string(tga.bits) + " bits per pixel"});
    Json degraded = Json::array();
    if (doc.state.depth == 16) {
      degraded.push_back("16 bits per channel saved as 8");
    }
    if (!doc.state.palette.empty()) {
      degraded.push_back("Indexed Color saved as RGB");
    }
    report = Json{{"preserved", preserved}, {"degraded", degraded}, {"lost", Json::array()}};
  } else if (format == ExportFormat::Pbm || format == ExportFormat::Pgm || format == ExportFormat::Ppm ||
             format == ExportFormat::Pam) {
    PnmOptions pnm;
    pnm.kind = format == ExportFormat::Pbm   ? PnmKind::Pbm
               : format == ExportFormat::Pgm ? PnmKind::Pgm
               : format == ExportFormat::Ppm ? PnmKind::Ppm
                                             : PnmKind::Pam;
    pnm.ascii = options.ascii;
    pnm.gray = doc.state.gray;
    pnm.depth = deep ? 16 : 8;
    static const char *const kMime[] = {"image/x-portable-bitmap", "image/x-portable-graymap", "image/x-portable-pixmap",
                                        "image/x-portable-arbitrarymap"};
    OutputAsset out(assets_, name, kMime[static_cast<int>(pnm.kind)]);
    encode_pnm(w, h, pnm, deep ? BandSource(deep_rows) : BandSource(composite_rows),
               [&](const std::uint8_t *data, std::size_t size) { out.append(data, size); });
    info = out.close();
    const bool bitmap = pnm.kind == PnmKind::Pbm;
    Json preserved = Json::array({bitmap ? std::string("1 bit per pixel") : std::to_string(pnm.depth) + " bits per channel"});
    Json degraded = Json::array();
    if (pnm.kind == PnmKind::Pam && !options.matte) {
      preserved.push_back("transparency");
    } else {
      degraded.push_back(flattened);
    }
    if (doc.state.depth == 16 && !deep) {
      degraded.push_back("16 bits per channel saved as 8");
    }
    if (bitmap && !doc.state.bitmap) {
      degraded.push_back("tones thresholded to black and white at 50%");
    } else if (pnm.kind == PnmKind::Pgm && !doc.state.gray) {
      degraded.push_back("color converted to grayscale");
    } else if (!doc.state.palette.empty()) {
      degraded.push_back("Indexed Color saved as RGB");
    }
    report = Json{{"preserved", preserved}, {"degraded", degraded}, {"lost", Json::array()}};
  } else if (format == ExportFormat::Raw) {
    const int color = doc.state.gray ? 1 : 3;
    std::vector<const AlphaChannel *> extras;
    for (const AlphaChannel &ch : doc.state.channels) {
      if (options.alpha_channels && !scaled && ch.id != kQuickMaskId &&
          color + static_cast<int>(extras.size()) < kRawMaxChannels) {
        extras.push_back(&ch);
      }
    }
    RawLayout raw;
    raw.width = w;
    raw.height = h;
    raw.channels = color + static_cast<int>(extras.size());
    raw.depth = deep ? 16 : 8;
    raw.interleaved = options.interleaved;
    raw.little_endian = options.little_endian;
    raw.header = options.raw_header;
    const std::size_t b = deep ? 2 : 1;
    const unsigned top = deep ? 65535u : 255u;
    std::vector<std::uint8_t> pixels;
    std::vector<std::uint8_t> mask;
    OutputAsset out(assets_, name, "application/octet-stream");
    encode_raw(
        raw,
        [&](int y, int rows, std::uint8_t *planes) {
          const std::size_t n = static_cast<std::size_t>(rows) * static_cast<std::size_t>(w);
          const std::size_t slice = n * b;
          pixels.resize(n * 4 * b);
          if (deep) {
            deep_rows(y, rows, pixels.data(), static_cast<std::size_t>(w) * 8);
          } else {
            composite_rows(y, rows, pixels.data(), static_cast<std::size_t>(w) * 4);
          }
          pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
            for (std::size_t i = r * static_cast<std::size_t>(w); i < (r + 1) * static_cast<std::size_t>(w); ++i) {
              unsigned v[4];
              for (std::size_t c = 0; c < 4; ++c) {
                const std::uint8_t *p = pixels.data() + (i * 4 + c) * b;
                v[c] = deep ? (static_cast<unsigned>(p[0]) << 8) | p[1] : p[0];
              }
              for (std::size_t c = 0; c < 3; ++c) {
                v[c] = static_cast<unsigned>((static_cast<std::uint64_t>(v[c]) * v[3] +
                                              static_cast<std::uint64_t>(top) * (top - v[3]) + top / 2) /
                                             top);
              }
              if (color == 1) {
                v[0] = static_cast<unsigned>((30ull * v[0] + 59ull * v[1] + 11ull * v[2] + 50ull) / 100ull);
              }
              for (int c = 0; c < color; ++c) {
                std::uint8_t *o = planes + static_cast<std::size_t>(c) * slice + i * b;
                o[0] = static_cast<std::uint8_t>(deep ? v[c] >> 8 : v[c]);
                if (deep) {
                  o[1] = static_cast<std::uint8_t>(v[c] & 255u);
                }
              }
            }
          });
          mask.resize(n);
          for (std::size_t e = 0; e < extras.size(); ++e) {
            read_layer_mask(extras[e]->mask, IRect{ox, oy + y, w, rows}, mask.data(), static_cast<std::size_t>(w), pool_);
            std::uint8_t *o = planes + (static_cast<std::size_t>(color) + e) * slice;
            for (std::size_t i = 0; i < n; ++i) {
              o[i * b] = mask[i];
              if (deep) {
                o[i * b + 1] = mask[i];
              }
            }
          }
        },
        [&](std::uint64_t at, const std::uint8_t *data, std::size_t size) { out.write_at(at, data, size); });
    info = out.close();
    raw_extras = static_cast<int>(extras.size());
    Json preserved = Json::array({std::string(color == 3 ? "RGB" : "Grayscale") + " at " + std::to_string(raw.depth) +
                                  " bits per channel"});
    if (!extras.empty()) {
      preserved.push_back(std::to_string(extras.size()) + " alpha channels");
    }
    Json degraded = Json::array({flattened});
    if (deep && !extras.empty()) {
      degraded.push_back("alpha channels written from 8-bit values (the editor keeps alpha channels at 8 bits)");
    }
    if (doc.state.depth == 16 && !deep) {
      degraded.push_back("16 bits per channel saved as 8");
    }
    if (!doc.state.palette.empty()) {
      degraded.push_back("Indexed Color saved as RGB");
    }
    Json lost = Json::array();
    if (scaled && options.alpha_channels && !doc.state.channels.empty()) {
      lost.push_back("alpha channels (the export is resized)");
    }
    report = Json{{"preserved", preserved}, {"degraded", degraded}, {"lost", lost}};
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
    bool dither = options.dither.get();
    const std::int64_t colors = options.colors.get();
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
    ByteBuffer encoded = jpeg_with_xmp(jpeg_with_icc(encode_jpeg_rgb(rgb.data(), w, h, options.quality), icc, &wrote_icc), xmp);
    if (encoded.empty()) {
      fail(StatusCode::InternalError, "jpeg encoding failed");
    }
    info = assets_.put(name, "image/jpeg", encoded.data(), encoded.size());
    if (!icc.empty() && !wrote_icc) {
      report = Json{{"preserved", Json::array()},
                    {"degraded", Json::array()},
                    {"lost", Json::array({"color profile (larger than the 255 segments JPEG allows)"})}};
    }
  }
  if (doc.state.depth == 16 && report.is_null()) {
    report = Json{{"preserved", Json::array()},
                  {"degraded", Json::array({"16 bits per channel saved as 8 (the format holds 8)"})},
                  {"lost", Json::array()}};
  } else if (doc.state.depth == 16 && (format == ExportFormat::Gif || format == ExportFormat::Jpeg)) {
    report["degraded"].push_back("16 bits per channel saved as 8 (the format holds 8)");
  }
  ExportResult out;
  out.info = std::move(info);
  if (wrote_icc) {
    out.profile = layered ? doc_profile.name : profile->name;
  }
  out.written.bits = layered ? (doc.state.bitmap ? 1 : doc.state.depth)
                     : format == ExportFormat::Pbm ? 1
                     : format == ExportFormat::Tga && !doc.state.gray && options.tga_bits == 16 ? 5
                     : deep ? 16
                            : 8;
  const bool gray = doc.state.gray;
  switch (format) {
  case ExportFormat::Png:
  case ExportFormat::Tiff:
    out.written.channels = "RGBA";
    break;
  case ExportFormat::Jpeg:
  case ExportFormat::Bmp:
  case ExportFormat::Ppm:
    out.written.channels = "RGB";
    break;
  case ExportFormat::Gif:
    out.written.channels = "Indexed";
    break;
  case ExportFormat::Tga:
    out.written.channels = gray ? "Gray" : options.tga_bits == 32 ? "RGBA" : "RGB";
    break;
  case ExportFormat::Pbm:
    out.written.channels = "Bitmap";
    break;
  case ExportFormat::Pgm:
    out.written.channels = "Gray";
    break;
  case ExportFormat::Pam:
    out.written.channels = gray ? "GrayA" : "RGBA";
    break;
  case ExportFormat::Raw:
    out.written.channels = std::string(gray ? "Gray" : "RGB") +
                           (raw_extras > 0 ? " + " + std::to_string(raw_extras) + " alpha" : std::string());
    break;
  case ExportFormat::Psd:
  case ExportFormat::Psb:
    out.written.channels = doc.state.bitmap ? "Bitmap" : !doc.state.palette.empty() ? "Indexed" : gray ? "Gray" : "RGB";
    break;
  }
  if (convert) {
    out.written.converted_from = doc_profile.name;
  }
  if (!report.is_null()) {
    out.report = std::move(report);
  }
  return out;
}

}
