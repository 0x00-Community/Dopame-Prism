#include "editor/worker/methods.hpp"

#include "editor/base/limits.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/asset_args.hpp"
#include "editor/scheduler/interrupt.hpp"

#include <memory>
#include <optional>

namespace editor {
namespace methods {

namespace {

constexpr NameEntry<ExportFormat> kExportFormats[] = {
    {"png", ExportFormat::Png}, {"jpeg", ExportFormat::Jpeg}, {"gif", ExportFormat::Gif},
    {"tiff", ExportFormat::Tiff}, {"bmp", ExportFormat::Bmp}, {"psd", ExportFormat::Psd},
    {"psb", ExportFormat::Psb}, {"tga", ExportFormat::Tga}, {"pbm", ExportFormat::Pbm},
    {"pgm", ExportFormat::Pgm}, {"ppm", ExportFormat::Ppm}, {"pam", ExportFormat::Pam}, {"raw", ExportFormat::Raw}};

constexpr NameEntry<ExportFormat> kExportExtensions[] = {
    {".png", ExportFormat::Png}, {".jpg", ExportFormat::Jpeg}, {".gif", ExportFormat::Gif},
    {".tif", ExportFormat::Tiff}, {".bmp", ExportFormat::Bmp}, {".psd", ExportFormat::Psd},
    {".psb", ExportFormat::Psb}, {".tga", ExportFormat::Tga}, {".pbm", ExportFormat::Pbm},
    {".pgm", ExportFormat::Pgm}, {".ppm", ExportFormat::Ppm}, {".pam", ExportFormat::Pam}, {".raw", ExportFormat::Raw}};

constexpr NameEntry<bool> kByteOrders[] = {{"mac", false}, {"ibm", true}};

Reply export_asset(Kernel &k, const Json &payload) {
  Document &doc = k.documents().find(get_string(payload, "document_id"));
  ExportOptions options;
  if (!find_name(kExportFormats, get_string_or(payload, "format", "png"), options.format)) {
    fail(StatusCode::Unsupported, "export format must be " + name_list(kExportFormats, false));
  }
  const ExportFormat format = options.format;
  std::int64_t quality = get_int_or(payload, "quality", 90);
  if (quality < 1 || quality > 100) {
    fail(StatusCode::InvalidArgument, "quality must be between 1 and 100");
  }
  options.quality = static_cast<int>(quality);
  const std::string solo = get_string_or(payload, "layer", "");
  const bool trim = get_bool_or(payload, "trim", false);
  const bool layered = format == ExportFormat::Psd || format == ExportFormat::Psb;
  if (layered && (!solo.empty() || trim)) {
    fail(StatusCode::InvalidArgument, "layer and trim do not apply to psd or psb export");
  }
  const double factor = has_field(payload, "scale") ? get_number_in(payload, "scale", 0.01, 16.0) : 1.0;
  if (has_field(payload, "scale") && (has_field(payload, "width") || has_field(payload, "height"))) {
    fail(StatusCode::InvalidArgument, "scale cannot be combined with width or height");
  }
  ExportPlan plan;
  k.exporters().plan_export(doc, solo, trim, plan);
  const IRect area = plan.area;
  if (area.empty()) {
    return {Json{{"empty", true}, {"width", 0}, {"height", 0}, {"format", name_of(kExportFormats, format)}}, {}};
  }
  const int dw = area.w;
  const int dh = area.h;
  const int sw = std::max(1, static_cast<int>(std::lround(dw * factor)));
  const int sh = std::max(1, static_cast<int>(std::lround(dh * factor)));
  const int w = layered ? dw : static_cast<int>(get_int_or(payload, "width", sw));
  const int h = layered ? dh : static_cast<int>(get_int_or(payload, "height", sh));
  if (w < 1 || h < 1 || w > kMaxCanvas || h > kMaxCanvas) {
    fail(StatusCode::InvalidArgument, "export width and height must be 1.." + std::to_string(kMaxCanvas));
  }
  options.width = w;
  options.height = h;
  if (has_field(payload, "matte")) {
    options.matte = parse_color(payload["matte"], 3, "matte");
  }
  options.name = get_string_or(payload, "name", doc.name + name_of(kExportExtensions, format));
  options.convert_srgb = get_bool_or(payload, "convert_srgb", false);
  options.embed_profile = get_bool_or(payload, "embed_profile", true);
  options.dither = Parsed<bool>::from([&] { return get_bool_or(payload, "dither", true); });
  options.colors = Parsed<std::int64_t>::from([&] { return get_int_or(payload, "colors", 256); });
  options.tga_bits = static_cast<int>(get_int_or(payload, "tga_bits", 24));
  if (options.tga_bits != 16 && options.tga_bits != 24 && options.tga_bits != 32) {
    fail(StatusCode::InvalidArgument, "tga_bits must be 16, 24 or 32");
  }
  options.rle = get_bool_or(payload, "rle", false);
  options.ascii = get_bool_or(payload, "ascii", false);
  if (options.ascii && format == ExportFormat::Pam) {
    fail(StatusCode::InvalidArgument, "pam has no ascii encoding");
  }
  options.raw_header = static_cast<std::uint64_t>(has_field(payload, "raw_header") ? get_int_in(payload, "raw_header", 0, 1 << 20) : 0);
  options.interleaved = get_bool_or(payload, "interleaved", true);
  options.little_endian = get_enum_or(payload, "byte_order", kByteOrders, false, true);
  options.alpha_channels = get_bool_or(payload, "alpha_channels", true);
  ExportResult exported = k.exporters().export_asset(doc, plan, options);
  Json result = asset_json(exported.info);
  result["width"] = w;
  result["height"] = h;
  result["x"] = area.x;
  result["y"] = area.y;
  result["format"] = name_of(kExportFormats, format);
  result["profile"] = exported.profile ? Json(*exported.profile) : Json(nullptr);
  result["written"] = Json{{"bits_per_channel", exported.written.bits},
                           {"channels", exported.written.channels},
                           {"profile", result["profile"]},
                           {"converted_from", exported.written.converted_from ? Json(*exported.written.converted_from) : Json(nullptr)}};
  if (exported.report) {
    result["export_report"] = std::move(*exported.report);
  }
  return {std::move(result), {}};
}

Reply export_png(Kernel &k, const Json &payload) {
  Document &doc = k.documents().find(get_string(payload, "document_id"));
  ByteBuffer png = k.exporters().export_png(doc);
  if (png.size() > kMaxBinBytes) {
    fail(StatusCode::OutOfBudget, "encoded PNG exceeds max_bin");
  }
  Json result{{"width", doc.state.width}, {"height", doc.state.height}, {"bytes", png.size()}};
  result["written"] = Json{{"bits_per_channel", 8}, {"channels", "RGBA"}, {"profile", nullptr}, {"converted_from", nullptr}};
  Json degraded = Json::array();
  if (doc.state.depth == 16) {
    degraded.push_back("16 bits per channel saved as 8 (document.export_png writes 8-bit PNG; document.export keeps 16)");
  }
  if (!is_exact_srgb(doc.state.profile.get())) {
    degraded.push_back(doc.state.profile->name + " pixels written without a color profile");
  }
  if (!degraded.empty()) {
    result["export_report"] = Json{{"preserved", Json::array()}, {"degraded", std::move(degraded)}, {"lost", Json::array()}};
  }
  return {std::move(result), blob_from(std::move(png))};
}

JobWork export_job(Reply (*method)(Kernel &, const Json &), Kernel &k, const Json &p) {
  auto reply = std::make_shared<Reply>();
  return {[&k, &p, reply, method](Interrupt *interrupt) {
            InterruptScope scope(interrupt);
            *reply = method(k, p);
          },
          [reply] { return std::move(*reply); }};
}

}

JobWork document_export(Kernel &k, const Json &p, const InFrame &) { return export_job(export_asset, k, p); }

JobWork document_export_png(Kernel &k, const Json &p, const InFrame &) { return export_job(export_png, k, p); }

}
}
