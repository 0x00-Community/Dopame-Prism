#include "editor/assets/codecs/tga_codec.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/status.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace editor {

namespace {

constexpr std::size_t kHeader = 18;
constexpr std::size_t kFooter = 26;
constexpr std::size_t kExtension = 495;
constexpr char kSignature[18] = {'T', 'R', 'U', 'E', 'V', 'I', 'S', 'I', 'O', 'N', '-', 'X', 'F', 'I', 'L', 'E', '.', 0};
constexpr int kBandRows = 256;

struct TgaHeader {
  int cmap_type = 0;
  int type = 0;
  int kind = 0;
  int cmap_first = 0;
  int cmap_length = 0;
  int cmap_bits = 0;
  int width = 0;
  int height = 0;
  int depth = 0;
  int alpha_bits = 0;
  bool right = false;
  bool top = false;
  std::size_t cmap_at = 0;
  std::size_t data_at = 0;
};

bool truecolor_bits(int bits) { return bits == 15 || bits == 16 || bits == 24 || bits == 32; }

bool parse_header(const std::uint8_t *d, std::size_t size, TgaHeader &h) {
  if (size <= kHeader) {
    return false;
  }
  h.cmap_type = d[1];
  h.type = d[2];
  h.kind = h.type & 3;
  h.cmap_first = load_le16(d + 3);
  h.cmap_length = load_le16(d + 5);
  h.cmap_bits = d[7];
  h.width = load_le16(d + 12);
  h.height = load_le16(d + 14);
  h.depth = d[16];
  const int desc = d[17];
  h.alpha_bits = desc & 15;
  h.right = (desc & 0x10) != 0;
  h.top = (desc & 0x20) != 0;
  const bool known = h.type == 1 || h.type == 2 || h.type == 3 || h.type == 9 || h.type == 10 || h.type == 11;
  if (!known || (desc & 0xC0) != 0 || h.cmap_type > 1 || h.width == 0 || h.height == 0 || h.alpha_bits > 8) {
    return false;
  }
  if (h.cmap_type == 1 && (!truecolor_bits(h.cmap_bits) || h.cmap_length == 0)) {
    return false;
  }
  if (h.kind == 1 && (h.cmap_type != 1 || (h.depth != 8 && h.depth != 16))) {
    return false;
  }
  if (h.kind == 2 && !truecolor_bits(h.depth)) {
    return false;
  }
  if (h.kind == 3 && h.depth != 8 && h.depth != 16) {
    return false;
  }
  h.cmap_at = kHeader + d[0];
  const std::size_t entry = static_cast<std::size_t>((h.cmap_bits + 7) / 8);
  h.data_at = h.cmap_at + (h.cmap_type == 1 ? static_cast<std::size_t>(h.cmap_length) * entry : 0);
  return h.data_at < size;
}

int alpha_attribute(const std::uint8_t *d, std::size_t size) {
  if (size < kHeader + kFooter || std::memcmp(d + size - sizeof(kSignature), kSignature, sizeof(kSignature)) != 0) {
    return -1;
  }
  const std::size_t ext = load_le32(d + size - kFooter);
  if (ext < kHeader || ext + kExtension > size - kFooter || load_le16(d + ext) != kExtension) {
    return -1;
  }
  return d[ext + kExtension - 1];
}

struct Pixels {
  const TgaHeader &h;
  const std::uint8_t *cmap;
  bool alpha;

  void color(const std::uint8_t *e, int bits, std::uint8_t *o) const {
    if (bits <= 16) {
      const unsigned v = load_le16(e);
      const unsigned r = (v >> 10) & 31u;
      const unsigned g = (v >> 5) & 31u;
      const unsigned b = v & 31u;
      o[0] = static_cast<std::uint8_t>((r << 3) | (r >> 2));
      o[1] = static_cast<std::uint8_t>((g << 3) | (g >> 2));
      o[2] = static_cast<std::uint8_t>((b << 3) | (b >> 2));
      o[3] = bits == 16 && alpha && (v & 0x8000u) == 0 ? 0 : 255;
      return;
    }
    o[0] = e[2];
    o[1] = e[1];
    o[2] = e[0];
    o[3] = bits == 32 && alpha ? e[3] : 255;
  }

  void convert(const std::uint8_t *p, std::uint8_t *o) const {
    if (h.kind == 2) {
      color(p, h.depth, o);
      return;
    }
    if (h.kind == 3) {
      o[0] = o[1] = o[2] = p[0];
      o[3] = h.depth == 16 && alpha ? p[1] : 255;
      return;
    }
    const int index = (h.depth == 8 ? p[0] : load_le16(p)) - h.cmap_first;
    if (index < 0 || index >= h.cmap_length) {
      o[0] = o[1] = o[2] = 0;
      o[3] = 255;
      return;
    }
    const std::size_t entry = static_cast<std::size_t>((h.cmap_bits + 7) / 8);
    color(cmap + static_cast<std::size_t>(index) * entry, h.cmap_bits, o);
  }
};

void finish_alpha(std::vector<std::uint8_t> &rgba, bool premultiplied) {
  bool any = false;
  for (std::size_t i = 3; i < rgba.size() && !any; i += 4) {
    any = rgba[i] != 0;
  }
  for (std::size_t i = 0; i < rgba.size(); i += 4) {
    std::uint8_t *p = &rgba[i];
    if (!any) {
      p[3] = 255;
    } else if (premultiplied && p[3] != 0 && p[3] != 255) {
      for (int c = 0; c < 3; ++c) {
        p[c] = static_cast<std::uint8_t>(std::min(255u, (p[c] * 255u + p[3] / 2u) / p[3]));
      }
    }
  }
}

void put_footer(ByteWriter<const ByteSink> &w) {
  w.u32(0);
  w.u32(0);
  w.bytes(kSignature, sizeof(kSignature));
}

void pack_row(const std::uint8_t *rgba, int width, const TgaOptions &o, std::uint8_t *out) {
  for (int x = 0; x < width; ++x) {
    const std::uint8_t *p = rgba + static_cast<std::size_t>(x) * 4;
    const unsigned a = p[3];
    if (o.gray || o.bits == 24) {
      unsigned c[3];
      for (int k = 0; k < 3; ++k) {
        c[k] = (p[k] * a + 255u * (255u - a) + 127u) / 255u;
      }
      if (o.gray) {
        out[x] = static_cast<std::uint8_t>((30u * c[0] + 59u * c[1] + 11u * c[2] + 50u) / 100u);
      } else {
        std::uint8_t *q = out + static_cast<std::size_t>(x) * 3;
        q[0] = static_cast<std::uint8_t>(c[2]);
        q[1] = static_cast<std::uint8_t>(c[1]);
        q[2] = static_cast<std::uint8_t>(c[0]);
      }
    } else if (o.bits == 32) {
      std::uint8_t *q = out + static_cast<std::size_t>(x) * 4;
      q[0] = p[2];
      q[1] = p[1];
      q[2] = p[0];
      q[3] = p[3];
    } else {
      const unsigned r = (p[0] * 31u + 127u) / 255u;
      const unsigned g = (p[1] * 31u + 127u) / 255u;
      const unsigned b = (p[2] * 31u + 127u) / 255u;
      const unsigned v = (a >= 128 ? 0x8000u : 0u) | (r << 10) | (g << 5) | b;
      out[x * 2] = static_cast<std::uint8_t>(v);
      out[x * 2 + 1] = static_cast<std::uint8_t>(v >> 8);
    }
  }
}

void rle_row(const std::uint8_t *line, int width, std::size_t bpp, std::vector<std::uint8_t> &out) {
  auto same = [&](int i, int j) { return std::memcmp(line + i * bpp, line + j * bpp, bpp) == 0; };
  int x = 0;
  while (x < width) {
    int run = 1;
    while (x + run < width && run < 128 && same(x, x + run)) {
      ++run;
    }
    if (run >= 2) {
      out.push_back(static_cast<std::uint8_t>(0x80 | (run - 1)));
      out.insert(out.end(), line + x * bpp, line + (x + 1) * bpp);
      x += run;
      continue;
    }
    int raw = 1;
    while (x + raw < width && raw < 128 && !(x + raw + 1 < width && same(x + raw, x + raw + 1))) {
      ++raw;
    }
    out.push_back(static_cast<std::uint8_t>(raw - 1));
    out.insert(out.end(), line + x * bpp, line + (x + raw) * bpp);
    x += raw;
  }
}

}

bool tga_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height) {
  TgaHeader h;
  if (!parse_header(data, size, h)) {
    return false;
  }
  width = h.width;
  height = h.height;
  return true;
}

bool tga_grayscale(const std::uint8_t *data, std::size_t size) {
  TgaHeader h;
  return parse_header(data, size, h) && h.kind == 3;
}

bool decode_tga(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error) {
  TgaHeader h;
  if (!parse_header(data, size, h)) {
    error = "Targa header is invalid or uses an unsupported format";
    return false;
  }
  const int attribute = alpha_attribute(data, size);
  const bool alpha = h.alpha_bits > 0 && (attribute < 0 || attribute == 3 || attribute == 4);
  const Pixels pixels{h, data + h.cmap_at, alpha};
  const std::size_t bpp = static_cast<std::size_t>((h.depth + 7) / 8);
  const std::size_t w = static_cast<std::size_t>(h.width);
  const std::size_t n = w * static_cast<std::size_t>(h.height);
  const std::size_t left = size > h.data_at ? size - h.data_at : 0;
  if (h.type < 9 ? n > left / bpp : (n + 127) / 128 > left / (bpp + 1)) {
    error = h.type < 9 ? "Targa image data is truncated" : "Targa RLE data is truncated";
    return false;
  }
  std::vector<std::uint8_t> rgba(n * 4);
  auto place = [&](std::size_t i) {
    const std::size_t fr = i / w;
    const std::size_t fc = i % w;
    const std::size_t row = h.top ? fr : static_cast<std::size_t>(h.height) - 1 - fr;
    const std::size_t col = h.right ? w - 1 - fc : fc;
    return rgba.data() + (row * w + col) * 4;
  };
  std::size_t at = h.data_at;
  if (h.type < 9) {
    if (n > (size - at) / bpp) {
      error = "Targa image data is truncated";
      return false;
    }
    for (std::size_t i = 0; i < n; ++i, at += bpp) {
      pixels.convert(data + at, place(i));
    }
  } else {
    std::size_t i = 0;
    while (i < n) {
      if (at >= size) {
        error = "Targa RLE data is truncated";
        return false;
      }
      const unsigned packet = data[at++];
      const std::size_t count = std::min<std::size_t>((packet & 0x7Fu) + 1u, n - i);
      const std::size_t need = packet & 0x80u ? bpp : ((packet & 0x7Fu) + 1u) * bpp;
      if (need > size - at) {
        error = "Targa RLE data is truncated";
        return false;
      }
      if (packet & 0x80u) {
        std::uint8_t px[4];
        pixels.convert(data + at, px);
        for (std::size_t k = 0; k < count; ++k) {
          std::memcpy(place(i + k), px, 4);
        }
      } else {
        for (std::size_t k = 0; k < count; ++k) {
          pixels.convert(data + at + k * bpp, place(i + k));
        }
      }
      at += need;
      i += count;
    }
  }
  if (alpha) {
    finish_alpha(rgba, attribute == 4);
  }
  for (int y = 0; y < h.height; y += kBandRows) {
    const int rows = std::min(kBandRows, h.height - y);
    sink(y, rows, rgba.data() + static_cast<std::size_t>(y) * w * 4, w * 4);
  }
  return true;
}

void encode_tga(int width, int height, const TgaOptions &options, const BandSource &source, const ByteSink &sink) {
  if (!options.gray && options.bits != 16 && options.bits != 24 && options.bits != 32) {
    fail(StatusCode::InvalidArgument, "Targa resolution must be 16, 24 or 32 bits per pixel");
  }
  if (width <= 0 || height <= 0 || width > 65535 || height > 65535) {
    fail(StatusCode::InvalidArgument, "Targa sides are limited to 65,535 pixels");
  }
  const int depth = options.gray ? 8 : options.bits;
  const std::size_t bpp = static_cast<std::size_t>(depth / 8);
  const int type = (options.gray ? 3 : 2) + (options.rle ? 8 : 0);
  const int alpha_bits = options.gray || depth == 24 ? 0 : depth == 32 ? 8 : 1;
  ByteWriter<const ByteSink> w(sink, Endian::Little);
  const std::uint8_t lead[12] = {0, 0, static_cast<std::uint8_t>(type), 0, 0, 0, 0, 0, 0, 0, 0, 0};
  w.bytes(lead, sizeof(lead));
  w.u16(static_cast<std::uint16_t>(width));
  w.u16(static_cast<std::uint16_t>(height));
  w.u8(static_cast<std::uint8_t>(depth));
  w.u8(static_cast<std::uint8_t>(alpha_bits));
  const std::size_t stride = static_cast<std::size_t>(width) * 4;
  std::vector<std::uint8_t> band(stride * static_cast<std::size_t>(std::min(kBandRows, height)));
  std::vector<std::uint8_t> line(static_cast<std::size_t>(width) * bpp);
  std::vector<std::uint8_t> packed;
  for (int end = height; end > 0; end -= kBandRows) {
    const int rows = std::min(kBandRows, end);
    const int y = end - rows;
    source(y, rows, band.data(), stride);
    packed.clear();
    for (int r = rows - 1; r >= 0; --r) {
      pack_row(band.data() + static_cast<std::size_t>(r) * stride, width, options, line.data());
      if (options.rle) {
        rle_row(line.data(), width, bpp, packed);
      } else {
        packed.insert(packed.end(), line.begin(), line.end());
      }
    }
    w.bytes(packed.data(), packed.size());
  }
  put_footer(w);
}

}
