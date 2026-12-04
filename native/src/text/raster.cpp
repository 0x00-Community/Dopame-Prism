#include "editor/text/text_layout.hpp"

#include "text_internal.hpp"

#include FT_OUTLINE_H
#include FT_BITMAP_H

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace editor {

namespace {

using text::Face;
using text::FaceRegistry;

struct Bitmap {
  std::int64_t x = 0;
  std::int64_t y = 0;
  int w = 0;
  int h = 0;
  std::vector<std::uint8_t> cover;
  std::size_t run = 0;
};

bool outline_bitmap(FaceRegistry &reg, FT_Outline &outline, double fx, double fy, std::size_t run, Bitmap &out);

bool render_glyph(FaceRegistry &reg, const PlacedGlyph &g, const TextPaint &paint, Bitmap &out) {
  Face &face = reg.face(g.face);
  if (!face.ft) {
    return false;
  }
  const double wide = g.size_x > 0.0 ? g.size_x : g.size;
  if (FT_Set_Char_Size(face.ft.get(), static_cast<FT_F26Dot6>(std::lround(wide * 64.0)),
                       static_cast<FT_F26Dot6>(std::lround(g.size * 64.0)), 72, 72) != 0) {
    return false;
  }
  if (FT_Load_Glyph(face.ft.get(), g.glyph, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0) {
    return false;
  }
  FT_GlyphSlot slot = face.ft->glyph;
  if (slot->format != FT_GLYPH_FORMAT_OUTLINE || slot->outline.n_points == 0) {
    return false;
  }
  FT_Outline &outline = slot->outline;
  if (paint.embolden) {
    const FT_Pos strength = static_cast<FT_Pos>(std::lround(g.size * 64.0 / 24.0));
    FT_Outline_EmboldenXY(&outline, strength, strength);
    FT_Outline_Translate(&outline, -strength / 2, -strength / 2);
  }
  if (paint.slant) {
    FT_Matrix shear{0x10000, static_cast<FT_Fixed>(0.2 * 0x10000), 0, 0x10000};
    FT_Outline_Transform(&outline, &shear);
  }
  if (g.rotated) {
    FT_Matrix quarter{0, 0x10000, -0x10000, 0};
    FT_Outline_Transform(&outline, &quarter);
  }
  if (g.angle != 0.0) {
    const FT_Fixed c = static_cast<FT_Fixed>(std::lround(std::cos(g.angle) * 65536.0));
    const FT_Fixed sn = static_cast<FT_Fixed>(std::lround(std::sin(g.angle) * 65536.0));
    FT_Matrix turn{c, sn, -sn, c};
    FT_Outline_Transform(&outline, &turn);
  }
  const double fx = std::floor(g.x);
  const double fy = std::floor(g.y);
  FT_Outline_Translate(&outline, static_cast<FT_Pos>(std::lround((g.x - fx) * 64.0)),
                       -static_cast<FT_Pos>(std::lround((g.y - fy) * 64.0)));
  return outline_bitmap(reg, outline, fx, fy, g.run, out);
}

bool outline_bitmap(FaceRegistry &reg, FT_Outline &outline, double fx, double fy, std::size_t run, Bitmap &out) {
  FT_BBox box;
  FT_Outline_Get_CBox(&outline, &box);
  const FT_Pos x0 = box.xMin >= 0 ? box.xMin / 64 : -((-box.xMin + 63) / 64);
  const FT_Pos y0 = box.yMin >= 0 ? box.yMin / 64 : -((-box.yMin + 63) / 64);
  const FT_Pos x1 = box.xMax >= 0 ? (box.xMax + 63) / 64 : -((-box.xMax) / 64);
  const FT_Pos y1 = box.yMax >= 0 ? (box.yMax + 63) / 64 : -((-box.yMax) / 64);
  const int w = static_cast<int>(x1 - x0);
  const int h = static_cast<int>(y1 - y0);
  if (w <= 0 || h <= 0 || static_cast<std::int64_t>(w) * h > (std::int64_t{1} << 28)) {
    return false;
  }
  FT_Outline_Translate(&outline, -x0 * 64, -y0 * 64);
  out.cover.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
  FT_Bitmap bmp;
  FT_Bitmap_Init(&bmp);
  bmp.rows = static_cast<unsigned>(h);
  bmp.width = static_cast<unsigned>(w);
  bmp.pitch = w;
  bmp.buffer = out.cover.data();
  bmp.num_grays = 256;
  bmp.pixel_mode = FT_PIXEL_MODE_GRAY;
  if (FT_Outline_Get_Bitmap(reg.library(), &outline, &bmp) != 0) {
    return false;
  }
  out.x = static_cast<std::int64_t>(fx) + x0;
  out.y = static_cast<std::int64_t>(fy) - y1;
  out.w = w;
  out.h = h;
  out.run = run;
  return true;
}

bool polygon_cover(FaceRegistry &reg, const TextPolygon &poly, Bitmap &out) {
  const std::size_t n = std::min(poly.x.size(), poly.y.size());
  if (n < 3 || n > 32767) {
    return false;
  }
  const double fx = std::floor(*std::min_element(poly.x.begin(), poly.x.begin() + static_cast<std::ptrdiff_t>(n)));
  const double fy = std::floor(*std::max_element(poly.y.begin(), poly.y.begin() + static_cast<std::ptrdiff_t>(n)));
  std::vector<FT_Vector> points(n);
  using Tag = std::remove_pointer_t<decltype(FT_Outline::tags)>;
  using Contour = std::remove_pointer_t<decltype(FT_Outline::contours)>;
  std::vector<Tag> tags(n, static_cast<Tag>(FT_CURVE_TAG_ON));
  Contour contours[1] = {static_cast<Contour>(n - 1)};
  for (std::size_t k = 0; k < n; ++k) {
    points[k].x = static_cast<FT_Pos>(std::lround((poly.x[k] - fx) * 64.0));
    points[k].y = -static_cast<FT_Pos>(std::lround((poly.y[k] - fy) * 64.0));
  }
  FT_Outline outline{};
  outline.n_contours = 1;
  outline.n_points = static_cast<decltype(outline.n_points)>(n);
  outline.points = points.data();
  outline.tags = tags.data();
  outline.contours = contours;
  return outline_bitmap(reg, outline, fx, fy, poly.run, out);
}

void decoration_cover(const TextDecoration &d, Bitmap &out) {
  const std::int64_t x0 = static_cast<std::int64_t>(std::floor(d.x0));
  const std::int64_t x1 = static_cast<std::int64_t>(std::ceil(d.x1));
  const std::int64_t y0 = static_cast<std::int64_t>(std::floor(d.y0));
  const std::int64_t y1 = static_cast<std::int64_t>(std::ceil(d.y1));
  out.x = x0;
  out.y = y0;
  out.w = static_cast<int>(std::max<std::int64_t>(0, x1 - x0));
  out.h = static_cast<int>(std::max<std::int64_t>(0, y1 - y0));
  out.run = d.run;
  out.cover.assign(static_cast<std::size_t>(out.w) * static_cast<std::size_t>(out.h), 0);
  for (int r = 0; r < out.h; ++r) {
    const double top = std::max(d.y0, static_cast<double>(y0 + r));
    const double bottom = std::min(d.y1, static_cast<double>(y0 + r + 1));
    const double cy = std::max(0.0, bottom - top);
    for (int c = 0; c < out.w; ++c) {
      const double left = std::max(d.x0, static_cast<double>(x0 + c));
      const double right = std::min(d.x1, static_cast<double>(x0 + c + 1));
      const double cx = std::max(0.0, right - left);
      out.cover[static_cast<std::size_t>(r) * static_cast<std::size_t>(out.w) + static_cast<std::size_t>(c)] =
          static_cast<std::uint8_t>(std::lround(std::clamp(cx * cy, 0.0, 1.0) * 255.0));
    }
  }
}

std::uint8_t aa_curve(TextAntialias mode, int i) {
  const double a = i / 255.0;
  double v = a;
  if (mode == TextAntialias::Sharp) {
    v = (a - 0.5) * 1.7 + 0.5;
  } else if (mode == TextAntialias::Crisp) {
    v = (a - 0.5) * 1.3 + 0.5;
  } else if (mode == TextAntialias::Strong) {
    v = 1.0 - std::pow(1.0 - a, 2.2);
  }
  if (i == 0) {
    return 0;
  }
  return static_cast<std::uint8_t>(std::floor(std::clamp(v, 0.0, 1.0) * 255.0 + 0.5));
}

}

bool text_engine_available() { return true; }

struct TextEngine::State {
  std::mutex mutex;
  FaceRegistry registry;
};

TextEngine::TextEngine() : state_(std::make_unique<State>()) {}

TextEngine::~TextEngine() = default;

void TextEngine::set_font_dir(const std::string &dir) {
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->registry.set_dir(dir);
}

std::string TextEngine::font_dir() {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->registry.dir();
}

bool TextEngine::font_from_postscript(const std::string &name, FontName &out) {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->registry.postscript(name, out);
}

std::string TextEngine::font_postscript_name(const FontName &name) {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->registry.postscript_name(name);
}

std::shared_ptr<const FontCatalog> TextEngine::fonts(bool refresh, bool &cached) {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->registry.catalog(refresh, cached);
}

TextLayout TextEngine::layout(const TextSpec &spec, double scale) {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return text::layout_entry(state_->registry, spec, scale);
}

TextRaster TextEngine::rasterize(const TextSpec &spec, const TextLayout &layout, const TextRect *clip) {
  std::lock_guard<std::mutex> lock(state_->mutex);
  FaceRegistry &reg = state_->registry;
  std::vector<Bitmap> parts;
  parts.reserve(layout.glyphs.size() + layout.decorations.size() + layout.polygons.size());
  auto outside = [&](double x0, double y0, double x1, double y1) {
    return clip && (x1 < static_cast<double>(clip->x) || y1 < static_cast<double>(clip->y) ||
                    x0 > static_cast<double>(clip->x + clip->w) || y0 > static_cast<double>(clip->y + clip->h));
  };
  for (const PlacedGlyph &g : layout.glyphs) {
    const double reach = std::max(g.size, g.size_x);
    const double turned = g.angle != 0.0 ? 2.0 * reach : reach;
    if (outside(g.x - turned, g.y - 2.0 * reach, g.x + 2.0 * reach, g.y + turned)) {
      continue;
    }
    Bitmap b;
    if (render_glyph(reg, g, layout.paints[g.run], b)) {
      parts.push_back(std::move(b));
    }
  }
  for (const TextPolygon &poly : layout.polygons) {
    Bitmap b;
    if (polygon_cover(reg, poly, b)) {
      parts.push_back(std::move(b));
    }
  }
  for (const TextDecoration &d : layout.decorations) {
    if (outside(d.x0, d.y0, d.x1, d.y1)) {
      continue;
    }
    Bitmap b;
    decoration_cover(d, b);
    if (b.w > 0 && b.h > 0) {
      parts.push_back(std::move(b));
    }
  }
  TextRaster out;
  if (parts.empty()) {
    return out;
  }
  std::int64_t x0 = parts[0].x;
  std::int64_t y0 = parts[0].y;
  std::int64_t x1 = parts[0].x + parts[0].w;
  std::int64_t y1 = parts[0].y + parts[0].h;
  for (const Bitmap &b : parts) {
    x0 = std::min(x0, b.x);
    y0 = std::min(y0, b.y);
    x1 = std::max(x1, b.x + b.w);
    y1 = std::max(y1, b.y + b.h);
  }
  if (spec.box) {
    const double s = layout.scale;
    const double bx = spec.x * s;
    const double by = spec.y * s;
    x0 = std::max(x0, static_cast<std::int64_t>(std::floor(bx)));
    y0 = std::max(y0, static_cast<std::int64_t>(std::floor(by)));
    x1 = std::min(x1, static_cast<std::int64_t>(std::ceil(bx + spec.box->w * s)));
    y1 = std::min(y1, static_cast<std::int64_t>(std::ceil(by + spec.box->h * s)));
  }
  if (clip) {
    x0 = std::max(x0, clip->x);
    y0 = std::max(y0, clip->y);
    x1 = std::min(x1, clip->x + clip->w);
    y1 = std::min(y1, clip->y + clip->h);
  }
  if (x1 <= x0 || y1 <= y0) {
    return out;
  }
  out.rect = {x0, y0, x1 - x0, y1 - y0};
  const std::size_t w = static_cast<std::size_t>(out.rect.w);
  const std::size_t h = static_cast<std::size_t>(out.rect.h);
  std::vector<float> acc(w * h * 4, 0.0f);
  for (const Bitmap &b : parts) {
    const TextPaint &paint = layout.paints[b.run];
    const float r = paint.color[0] / 255.0f;
    const float g = paint.color[1] / 255.0f;
    const float bl = paint.color[2] / 255.0f;
    for (int row = 0; row < b.h; ++row) {
      const std::int64_t y = b.y + row;
      if (y < y0 || y >= y1) {
        continue;
      }
      for (int col = 0; col < b.w; ++col) {
        const std::int64_t x = b.x + col;
        if (x < x0 || x >= x1) {
          continue;
        }
        const std::uint8_t c = b.cover[static_cast<std::size_t>(row) * static_cast<std::size_t>(b.w) + static_cast<std::size_t>(col)];
        if (c == 0) {
          continue;
        }
        const float a = c / 255.0f;
        float *px = &acc[(static_cast<std::size_t>(y - y0) * w + static_cast<std::size_t>(x - x0)) * 4];
        const float keep = 1.0f - a;
        px[0] = r * a + px[0] * keep;
        px[1] = g * a + px[1] * keep;
        px[2] = bl * a + px[2] * keep;
        px[3] = a + px[3] * keep;
      }
    }
  }
  const bool binary = !spec.antialias;
  const TextAntialias mode = spec.aa;
  std::uint8_t lut[256];
  for (int i = 0; i < 256; ++i) {
    lut[i] = binary ? (i >= 128 ? 255 : 0) : aa_curve(mode, i);
  }
  out.rgba.assign(w * h * 4, 0);
  for (std::size_t i = 0; i < w * h; ++i) {
    const float *px = &acc[i * 4];
    if (px[3] <= 0.0f) {
      continue;
    }
    const int a8 = static_cast<int>(std::lround(std::min(1.0f, px[3]) * 255.0f));
    std::uint8_t *o = &out.rgba[i * 4];
    for (int k = 0; k < 3; ++k) {
      o[k] = static_cast<std::uint8_t>(std::lround(std::clamp(px[k] / px[3], 0.0f, 1.0f) * 255.0f));
    }
    o[3] = lut[a8];
  }
  return out;
}

}
