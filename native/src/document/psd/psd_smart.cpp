#include "editor/document/psd/psd_smart.hpp"

#include "psd_filters_internal.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/base/endian.hpp"
#include "editor/base/scope_guard.hpp"
#include "editor/base/status.hpp"
#include "editor/base/text_encoding.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/composite/composite.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/operators/geometry/perspective_warp.hpp"
#include "editor/operators/geometry/transform.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/style/smart_object.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>

namespace editor {

namespace {

using Writer = ByteWriter<std::vector<std::uint8_t>>;

constexpr int kMaxNesting = 2;
thread_local int nesting = 0;

std::string strip_nul(std::string s) {
  while (!s.empty() && s.back() == '\0') {
    s.pop_back();
  }
  return s;
}

std::string read_pascal(ByteReader &in) {
  const std::size_t n = in.u8();
  return mac_roman_to_utf8(in.raw(n));
}

std::string read_unicode(ByteReader &in) {
  const std::uint32_t n = in.u32();
  in.need(std::size_t{n} * 2);
  std::vector<std::uint16_t> units(n);
  for (std::uint16_t &u : units) {
    u = in.u16();
  }
  return strip_nul(utf16_to_utf8(units));
}

void put_pascal(Writer &out, const std::string &s) {
  const std::string bytes = utf8_to_mac_roman(s).substr(0, 255);
  out.u8(static_cast<std::uint8_t>(bytes.size()));
  out.raw(bytes);
}

void put_unicode(Writer &out, const std::string &s) {
  const std::vector<std::uint16_t> units = utf8_to_utf16(s);
  out.u32(static_cast<std::uint32_t>(units.size() + 1));
  for (std::uint16_t u : units) {
    out.u16(u);
  }
  out.u16(0);
}

std::string four(std::string s) {
  s.resize(4, ' ');
  return s;
}

const PsdBlock *find_block(const PsdLayer &l, const char *key) {
  for (const PsdBlock &b : l.kept) {
    if (b.key == key) {
      return &b;
    }
  }
  return nullptr;
}

bool smart_descriptor(const std::vector<std::uint8_t> &data, Descriptor &out) {
  std::string error;
  return data.size() >= 12 && read_versioned_descriptor(data, 8, out, error);
}

std::string placed_id(const std::vector<std::uint8_t> &data) {
  try {
    ByteReader in(data.data(), data.size());
    in.skip(8);
    return strip_nul(read_pascal(in));
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    return {};
  }
}

std::optional<std::array<double, 8>> quad_of(const Descriptor &list) {
  if (!list.is_array() || list.size() != 8) {
    return std::nullopt;
  }
  std::array<double, 8> q{};
  for (std::size_t i = 0; i < 8; ++i) {
    if (!list[i].is_number() || !std::isfinite(list[i].get<double>())) {
      return std::nullopt;
    }
    q[i] = list[i].get<double>();
  }
  return q;
}

std::optional<std::array<double, 8>> placed_quad(const std::vector<std::uint8_t> &data, Descriptor *warp) {
  try {
    ByteReader in(data.data(), data.size());
    in.skip(8);
    read_pascal(in);
    in.skip(16);
    std::array<double, 8> q{};
    for (double &v : q) {
      v = in.f64();
    }
    if (warp) {
      in.skip(4);
      std::string error;
      std::vector<std::uint8_t> rest(in.here(), in.here() + in.left());
      if (!read_versioned_descriptor(rest, 0, *warp, error)) {
        *warp = Descriptor();
      }
    }
    return q;
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    return std::nullopt;
  }
}

bool warp_is_identity(const Descriptor &warp) {
  if (!warp.is_object()) {
    return true;
  }
  const std::string style = desc_enum_value(warp, "warpStyle");
  const bool flat = desc_number(warp, "warpValue", 0.0) == 0.0 && desc_number(warp, "warpPerspective", 0.0) == 0.0 &&
                    desc_number(warp, "warpPerspectiveOther", 0.0) == 0.0;
  if (style.empty() || style == "warpNone") {
    return true;
  }
  if (style != "warpCustom") {
    return flat;
  }
  if (!warp.contains("customEnvelopeWarp") || !warp["customEnvelopeWarp"].contains("meshPoints")) {
    return true;
  }
  const Descriptor &mesh = warp["customEnvelopeWarp"]["meshPoints"];
  const Descriptor &bounds = warp.contains("bounds") ? warp["bounds"] : Descriptor();
  const double top = desc_number(bounds, "Top ", 0.0);
  const double left = desc_number(bounds, "Left", 0.0);
  const double bottom = desc_number(bounds, "Btom", 0.0);
  const double right = desc_number(bounds, "Rght", 0.0);
  const int u = static_cast<int>(desc_number(warp, "uOrder", 4.0));
  const int v = static_cast<int>(desc_number(warp, "vOrder", 4.0));
  if (!mesh.contains("Hrzn") || !mesh.contains("Vrtc") || u < 2 || v < 2) {
    return false;
  }
  const Descriptor &xs = mesh["Hrzn"].value("_values", Descriptor::array());
  const Descriptor &ys = mesh["Vrtc"].value("_values", Descriptor::array());
  if (xs.size() != static_cast<std::size_t>(u * v) || ys.size() != xs.size()) {
    return false;
  }
  const double tol = 1e-6 * std::max({1.0, std::fabs(right - left), std::fabs(bottom - top)});
  for (int j = 0; j < v; ++j) {
    for (int i = 0; i < u; ++i) {
      const std::size_t k = static_cast<std::size_t>(j * u + i);
      const double x = left + (right - left) * i / (u - 1);
      const double y = top + (bottom - top) * j / (v - 1);
      if (!xs[k].is_number() || !ys[k].is_number() || std::fabs(xs[k].get<double>() - x) > tol ||
          std::fabs(ys[k].get<double>() - y) > tol) {
        return false;
      }
    }
  }
  return true;
}

std::optional<Raster> decode_flat(const std::uint8_t *data, std::size_t size, ThreadPool &pool) {
  int w = 0;
  int h = 0;
  if (!image_dimensions(data, size, w, h) || w <= 0 || h <= 0 || w > kMaxCanvas || h > kMaxCanvas) {
    return std::nullopt;
  }
  Raster out(w, h);
  std::string error;
  bool ok = decode_image(
      data, size,
      [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
        write_pixels(out, 0, y, rgba, w, rows, stride, pool);
      },
      error);
  if (!ok) {
    return std::nullopt;
  }
  return out;
}

std::optional<Raster> decode_nested(const std::uint8_t *data, std::size_t size, ThreadPool &pool, TextEngine &typeset) {
  if (nesting >= kMaxNesting) {
    return std::nullopt;
  }
  PsdDocument psd;
  std::string error;
  if (!read_psd(data, size, psd, error, pool, PsdPixels::Streamed) || psd.width > kMaxCanvas ||
      psd.height > kMaxCanvas) {
    return std::nullopt;
  }
  DocState state;
  state.width = psd.width;
  state.height = psd.height;
  std::uint64_t ids = 0;
  std::uint64_t clock = 0;
  {
    const DepthGuard depth(nesting);
    try {
      import_psd(psd, state, ids, clock, pool, typeset);
    } catch (const PsdDecodeError &) {
      return std::nullopt;
    }
  }
  const std::vector<CompositeLayer> program = composite_program(state);
  Raster out(psd.width, psd.height);
  const int band = 256;
  std::vector<std::uint8_t> rows(static_cast<std::size_t>(psd.width) * 4 * band);
  for (int y = 0; y < psd.height; y += band) {
    const int n = std::min(band, psd.height - y);
    composite_region(program, IRect{0, y, psd.width, n}, rows.data(), static_cast<std::size_t>(psd.width) * 4, pool);
    write_pixels(out, 0, y, rows.data(), psd.width, n, static_cast<std::size_t>(psd.width) * 4, pool);
  }
  return out;
}

std::string uuid_of(const Sha256Digest &d) {
  const std::string hex = to_hex(d);
  return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" +
         hex.substr(20, 12);
}

std::array<double, 8> quad_from(const SmartObject &smart) {
  const double w = smart.source.width();
  const double h = smart.source.height();
  const double xs[4] = {0, w, w, 0};
  const double ys[4] = {0, 0, h, h};
  const double *m = smart.matrix.m;
  std::array<double, 8> q{};
  for (int i = 0; i < 4; ++i) {
    const double d = m[6] * xs[i] + m[7] * ys[i] + m[8];
    q[2 * i] = (m[0] * xs[i] + m[1] * ys[i] + m[2]) / d;
    q[2 * i + 1] = (m[3] * xs[i] + m[4] * ys[i] + m[5]) / d;
  }
  return q;
}

Descriptor warp_descriptor(double w, double h) {
  Descriptor bounds = desc_object("Rctn");
  bounds["Top "] = desc_unit("#Pxl", 0.0);
  bounds["Left"] = desc_unit("#Pxl", 0.0);
  bounds["Btom"] = desc_unit("#Pxl", h);
  bounds["Rght"] = desc_unit("#Pxl", w);
  Descriptor warp = desc_object("warp");
  warp["warpStyle"] = desc_enum("warpStyle", "warpNone");
  warp["warpValue"] = 0.0;
  warp["warpPerspective"] = 0.0;
  warp["warpPerspectiveOther"] = 0.0;
  warp["warpRotate"] = desc_enum("Ornt", "Hrzn");
  warp["bounds"] = std::move(bounds);
  warp["uOrder"] = 4;
  warp["vOrder"] = 4;
  return warp;
}

Descriptor fraction(int numerator, int denominator) {
  Descriptor d = desc_object("null");
  d["numerator"] = numerator;
  d["denominator"] = denominator;
  return d;
}

}

bool psd_linked_key(const std::string &key) { return key == "lnk2" || key == "lnkD" || key == "lnk3"; }

std::vector<PsdLinkedFile> psd_linked_files(const std::vector<std::uint8_t> &block) {
  std::vector<PsdLinkedFile> out;
  std::size_t pos = 0;
  while (pos + 8 <= block.size()) {
    const std::uint64_t len = (std::uint64_t{load_be32(block.data() + pos)} << 32) | load_be32(block.data() + pos + 4);
    const std::size_t start = pos + 8;
    if (len > block.size() - start) {
      break;
    }
    PsdLinkedFile f;
    f.block = &block;
    f.entry = start;
    f.entry_size = static_cast<std::size_t>(len);
    try {
      ByteReader in(block.data() + start, f.entry_size);
      f.kind = in.fourcc();
      in.u32();
      f.id = strip_nul(read_pascal(in));
      f.name = read_unicode(in);
      f.type = in.fourcc();
      in.skip(4);
      const std::uint64_t size = in.u64();
      if (in.u8() != 0) {
        in.skip(4);
        Descriptor ignored;
        std::size_t at = in.pos();
        std::string error;
        if (!read_descriptor(block.data() + start, f.entry_size, at, ignored, error)) {
          throw ParseError(error);
        }
        in.seek(at);
      }
      if (f.kind == "liFD" && size <= in.left()) {
        f.data = start + in.pos();
        f.data_size = static_cast<std::size_t>(size);
      }
    } catch (const std::exception &e) {
      if (!parse_failure(e)) {
        throw;
      }
      f.kind.clear();
    }
    out.push_back(std::move(f));
    pos = start + static_cast<std::size_t>(len);
    pos += (4 - pos % 4) % 4;
  }
  return out;
}

std::vector<std::uint8_t> psd_linked_entry(const SmartFile &file) {
  std::vector<std::uint8_t> bytes;
  Writer out(bytes);
  out.fourcc("liFD");
  out.u32(7);
  put_pascal(out, file.id);
  put_unicode(out, file.name);
  out.raw(four(file.type));
  out.zeros(4);
  const std::size_t size = file.data ? file.data->size() : 0;
  out.u64(size);
  out.u8(0);
  if (size > 0) {
    out.bytes(file.data->data(), size);
  }
  out.u32(0);
  out.f64(0.0);
  out.u8(0);
  return bytes;
}

void append_linked_entry(std::vector<std::uint8_t> &block, const std::uint8_t *entry, std::size_t size) {
  Writer out(block);
  out.u64(size);
  out.bytes(entry, size);
  out.zeros((4 - size % 4) % 4);
}

std::string psd_smart_id(const std::string &key, const std::vector<std::uint8_t> &data) {
  if (key == "PlLd") {
    return placed_id(data);
  }
  Descriptor d;
  if ((key == "SoLd" || key == "SoLE") && smart_descriptor(data, d) && d.contains("Idnt") && d["Idnt"].is_string()) {
    return strip_nul(d["Idnt"].get<std::string>());
  }
  return {};
}

std::string psd_placed_id(const std::vector<std::uint8_t> &sold) {
  Descriptor d;
  if (!smart_descriptor(sold, d) || !d.contains("placed") || !d["placed"].is_string()) {
    return {};
  }
  return strip_nul(d["placed"].get<std::string>());
}

namespace {

std::shared_ptr<const SmartFile> external_link(const std::string &id, const std::vector<PsdLinkedFile> &files) {
  if (id.empty()) {
    return nullptr;
  }
  auto link = std::make_shared<SmartFile>();
  link->id = id;
  for (const PsdLinkedFile &f : files) {
    if (f.id == id) {
      link->name = strip_nul(f.name);
      link->type = f.type;
      break;
    }
  }
  return link;
}

}

PsdSmartImport smart_from_psd(const PsdLayer &l, const PsdSmartContext &context, PsdSmartCache &cache,
                              ThreadPool &pool, TextEngine &typeset) {
  const std::vector<PsdLinkedFile> &files = context.files;
  PsdSmartImport out;
  const PsdBlock *sold = find_block(l, "SoLd");
  const PsdBlock *sole = find_block(l, "SoLE");
  const PsdBlock *plld = find_block(l, "PlLd");
  out.found = sold || sole || plld;
  if (!out.found) {
    return out;
  }
  if (!sold && sole) {
    out.why = "it is linked to an external file";
    out.link = external_link(psd_smart_id("SoLE", sole->data), files);
    return out;
  }
  Descriptor desc;
  if (sold && !smart_descriptor(sold->data, desc)) {
    out.why = "its placement data could not be read";
    return out;
  }
  std::string id = sold ? psd_smart_id("SoLd", sold->data) : std::string();
  if (id.empty() && plld) {
    id = placed_id(plld->data);
  }
  Descriptor placed_warp;
  std::optional<std::array<double, 8>> quad;
  if (desc.contains("nonAffineTransform")) {
    quad = quad_of(desc["nonAffineTransform"]);
  }
  if (!quad && desc.contains("Trnf")) {
    quad = quad_of(desc["Trnf"]);
  }
  if (plld) {
    std::optional<std::array<double, 8>> q = placed_quad(plld->data, &placed_warp);
    quad = quad ? quad : q;
  }
  const Descriptor &warp = desc.contains("warp") ? desc["warp"] : placed_warp;
  if (!warp_is_identity(warp)) {
    out.why = "it is warped";
    return out;
  }
  const PsdLinkedFile *file = nullptr;
  for (const PsdLinkedFile &f : files) {
    if (!id.empty() && f.id == id) {
      file = &f;
      break;
    }
  }
  if (!file) {
    out.why = "its contents are not in the file";
    return out;
  }
  if (file->kind != "liFD" || file->data_size == 0) {
    out.why = "it is linked to an external file";
    out.link = external_link(id, files);
    return out;
  }
  if (!quad) {
    out.why = "it has no transform";
    return out;
  }
  const std::uint8_t *bytes = file->block->data() + file->data;
  SmartPtr &cached = cache[id];
  if (!cached) {
    std::optional<Raster> source;
    const bool nested = file->data_size >= 4 && std::memcmp(bytes, "8BPS", 4) == 0;
    if (nested) {
      source = decode_nested(bytes, file->data_size, pool, typeset);
    } else if (sniff_image(bytes, file->data_size) != ImageFormat::Unknown) {
      source = decode_flat(bytes, file->data_size, pool);
    }
    if (!source) {
      out.why = "its contents ('" + strip_nul(file->type) + "') cannot be read";
      return out;
    }
    auto first = std::make_shared<SmartObject>();
    first->source = std::move(*source);
    auto f = std::make_shared<SmartFile>();
    f->id = id;
    f->name = file->name;
    f->type = file->type;
    f->data = std::make_shared<const std::vector<std::uint8_t>>(bytes, bytes + file->data_size);
    f->digest = sha256(f->data->data(), f->data->size());
    first->file = std::move(f);
    cached = std::move(first);
  }
  const double w = cached->source.width();
  const double h = cached->source.height();
  const std::optional<Projective> m = quad_homography({0, 0, w, 0, w, h, 0, h}, *quad);
  if (!m || projective_singular(*m)) {
    out.why = "its transform is degenerate";
    return out;
  }
  auto smart = std::make_shared<SmartObject>(*cached);
  smart->matrix = *m;
  if (smart->matrix.m[8] != 0.0) {
    const double s = smart->matrix.m[8];
    for (double &v : smart->matrix.m) {
      v /= s;
    }
  }
  if (std::fabs(smart->matrix.m[6]) < 1e-12 && std::fabs(smart->matrix.m[7]) < 1e-12) {
    smart->matrix.m[6] = 0.0;
    smart->matrix.m[7] = 0.0;
    smart->matrix.m[8] = 1.0;
  }
  if (desc.contains("filterFX") && desc["filterFX"].is_object()) {
    PsdFilterStack stack = filters_from_psd(desc["filterFX"]);
    smart->filters = std::move(stack.filters);
    out.notes = std::move(stack.notes);
    const std::string placed = desc.contains("placed") && desc["placed"].is_string()
                                   ? strip_nul(desc["placed"].get<std::string>())
                                   : std::string();
    for (const PsdFilterEffect &e : context.effects) {
      if (e.id != placed || placed.empty() || !e.has_mask) {
        continue;
      }
      const IRect canvas{0, 0, context.width, context.height};
      const IRect rect = intersect(e.mask_rect, canvas);
      if (e.mask.size() != static_cast<std::size_t>(e.mask_rect.w) * static_cast<std::size_t>(e.mask_rect.h)) {
        out.notes.push_back("its filter mask could not be read");
        break;
      }
      const std::uint8_t *origin =
          e.mask.data() + static_cast<std::size_t>(rect.y - e.mask_rect.y) * static_cast<std::size_t>(e.mask_rect.w) +
          static_cast<std::size_t>(rect.x - e.mask_rect.x);
      LayerMask mask(mask_from_bytes(context.width, context.height, 255, rect, origin,
                                     static_cast<std::size_t>(e.mask_rect.w), pool),
                     255, stack.mask_enabled, 0);
      mask.linked = stack.mask_linked;
      smart->mask = std::move(mask);
      break;
    }
  }
  out.smart = std::move(smart);
  return out;
}

std::shared_ptr<const SmartFile> smart_file_for(const SmartObject &smart, const std::string &name, ThreadPool &pool) {
  if (smart.file && smart.file->data) {
    return smart.file;
  }
  const int w = smart.source.width();
  const int h = smart.source.height();
  auto bytes = std::make_shared<std::vector<std::uint8_t>>();
  encode_png_bands(
      w, h,
      [&](int y, int rows, std::uint8_t *rgba, std::size_t stride) {
        read_pixels(smart.source, IRect{0, y, w, rows}, rgba, stride, pool);
      },
      [&](const std::uint8_t *data, std::size_t size) { bytes->insert(bytes->end(), data, data + size); }, &pool);
  auto file = std::make_shared<SmartFile>();
  file->digest = sha256(bytes->data(), bytes->size());
  file->id = uuid_of(file->digest);
  file->name = (name.empty() ? std::string("Smart Object") : name) + ".png";
  file->type = "png ";
  file->data = std::move(bytes);
  return file;
}

PsdSmartExport smart_to_psd(const SmartObject &smart, const SmartFile &file, const std::string &seed, int width,
                            int height, ThreadPool &pool) {
  PsdSmartExport out;
  const std::string key = seed + "/" + file.id;
  const std::string placed = uuid_of(sha256(key.data(), key.size()));
  const double w = smart.source.width();
  const double h = smart.source.height();
  const std::array<double, 8> q = quad_from(smart);
  Descriptor quad = Descriptor::array();
  for (double v : q) {
    quad.push_back(v);
  }
  std::vector<std::uint8_t> plld;
  {
    Writer out(plld);
    out.fourcc("plcL");
    out.u32(3);
    put_pascal(out, file.id);
    out.u32(1);
    out.u32(1);
    out.u32(16);
    out.u32(2);
    for (double v : q) {
      out.f64(v);
    }
    out.u32(0);
    const std::vector<std::uint8_t> warp = versioned_descriptor(warp_descriptor(w, h));
    out.bytes(warp.data(), warp.size());
  }
  Descriptor d = desc_object("null");
  d["Idnt"] = file.id;
  d["placed"] = placed;
  d["PgNm"] = 1;
  d["totalPages"] = 1;
  d["Crop"] = 1;
  d["frameStep"] = fraction(0, 600);
  d["duration"] = fraction(0, 600);
  d["frameCount"] = 1;
  d["Annt"] = 16;
  d["Type"] = 2;
  d["Trnf"] = quad;
  d["nonAffineTransform"] = quad;
  d["warp"] = warp_descriptor(w, h);
  Descriptor size = desc_object("Pnt ");
  size["Wdth"] = w;
  size["Hght"] = h;
  d["Sz  "] = std::move(size);
  d["Rslt"] = desc_unit("#Rsl", 72.0);
  d["comp"] = -1;
  Descriptor comp = desc_object("null");
  comp["compID"] = -1;
  comp["originalCompID"] = -1;
  d["compInfo"] = std::move(comp);
  const Descriptor fx = filters_to_psd(smart, out.notes);
  if (!fx.is_null()) {
    d["filterFX"] = fx;
    const Raster base = render_smart(smart, width, height, pool);
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    read_pixels(base, IRect{0, 0, width, height}, rgba.data(), static_cast<std::size_t>(width) * 4, pool);
    std::vector<std::uint8_t> mask;
    if (smart.mask) {
      mask.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
      read_layer_mask(*smart.mask, IRect{0, 0, width, height}, mask.data(), static_cast<std::size_t>(width), pool);
    }
    out.effect = psd_filter_effect_entry(placed, width, height, rgba.data(), smart.mask ? mask.data() : nullptr);
  }
  std::vector<std::uint8_t> sold;
  {
    Writer out(sold);
    out.fourcc("soLD");
    out.u32(4);
  }
  const std::vector<std::uint8_t> body = versioned_descriptor(d);
  sold.insert(sold.end(), body.begin(), body.end());
  out.blocks = {{"PlLd", std::move(plld)}, {"SoLd", std::move(sold)}};
  out.placed = placed;
  return out;
}

}
