#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/pnm_codec.hpp"
#include "editor/assets/codecs/tga_codec.hpp"
#include "editor/assets/codecs/tiff_codec.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/tile_store.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstring>
#include <memory>
#include <vector>

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_MALLOC(sz) editor::heap_malloc(sz)
#define STBI_REALLOC(p, newsz) editor::heap_realloc(p, newsz)
#define STBI_FREE(p) editor::heap_free(p)
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include "editor/assets/codecs/zlib_stream.hpp"

#include "codec_internal.hpp"

namespace editor {

using codec_internal::kPngSignature;

namespace {

constexpr int kStripRows = 256;

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

struct PngInfo {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  int depth = 0;
  int color = 0;
  int interlace = 0;
  int channels = 0;
  bool has_trns = false;
  std::array<std::uint16_t, 3> trns{};
  std::array<std::uint8_t, 1024> palette{};
  int palette_size = 0;
  std::vector<std::pair<const std::uint8_t *, std::size_t>> idat;
};

int channels_of(int color) {
  switch (color) {
  case 0:
  case 3:
    return 1;
  case 2:
    return 3;
  case 4:
    return 2;
  case 6:
    return 4;
  default:
    return 0;
  }
}

bool valid_depth(int color, int depth) {
  switch (color) {
  case 0:
    return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
  case 3:
    return depth == 1 || depth == 2 || depth == 4 || depth == 8;
  case 2:
  case 4:
  case 6:
    return depth == 8 || depth == 16;
  default:
    return false;
  }
}

bool read_ihdr(const std::uint8_t *data, std::size_t size, PngInfo &info) {
  if (size < 33 || std::memcmp(data, kPngSignature, 8) != 0 || load_be32(data + 8) != 13 ||
      std::memcmp(data + 12, "IHDR", 4) != 0) {
    return false;
  }
  const std::uint8_t *h = data + 16;
  info.width = load_be32(h);
  info.height = load_be32(h + 4);
  info.depth = h[8];
  info.color = h[9];
  info.interlace = h[12];
  info.channels = channels_of(info.color);
  return info.width > 0 && info.height > 0 && info.width <= INT_MAX && info.height <= INT_MAX && h[10] == 0 &&
         h[11] == 0 && info.interlace <= 1 && info.channels > 0 && valid_depth(info.color, info.depth);
}

bool scan_png(const std::uint8_t *data, std::size_t size, PngInfo &info, std::string &error) {
  if (!read_ihdr(data, size, info)) {
    error = "PNG header is invalid or uses an unsupported format";
    return false;
  }
  for (int i = 0; i < 256; ++i) {
    info.palette[static_cast<std::size_t>(i) * 4 + 3] = 255;
  }
  const codec_internal::ChunkWalk walk = codec_internal::walk_png_chunks(data, size, [&](const codec_internal::PngChunk &c) {
    if (c.is("PLTE")) {
      if (c.length % 3 != 0 || c.length > 768) {
        error = "PNG palette is invalid";
        return false;
      }
      info.palette_size = static_cast<int>(c.length / 3);
      for (int i = 0; i < info.palette_size; ++i) {
        std::memcpy(&info.palette[static_cast<std::size_t>(i) * 4], c.body + i * 3, 3);
      }
    } else if (c.is("tRNS")) {
      if (info.color == 3) {
        for (std::uint32_t i = 0; i < c.length && i < 256; ++i) {
          info.palette[i * 4 + 3] = c.body[i];
        }
      } else if (info.color == 0 && c.length >= 2) {
        info.has_trns = true;
        info.trns[0] = load_be16(c.body);
      } else if (info.color == 2 && c.length >= 6) {
        info.has_trns = true;
        info.trns = {load_be16(c.body), load_be16(c.body + 2), load_be16(c.body + 4)};
      }
    } else if (c.is("IDAT") && c.length > 0) {
      info.idat.emplace_back(c.body, c.length);
    }
    return true;
  });
  if (walk == codec_internal::ChunkWalk::Stopped) {
    return false;
  }
  if (walk == codec_internal::ChunkWalk::Overrun) {
    error = "PNG chunk runs past the end of the file";
    return false;
  }
  if (info.idat.empty()) {
    error = walk == codec_internal::ChunkWalk::End ? "PNG has no image data" : "PNG is truncated";
    return false;
  }
  if (info.color == 3 && info.palette_size == 0) {
    error = "PNG palette is missing";
    return false;
  }
  return true;
}

bool unfilter(std::uint8_t filter, std::uint8_t *row, const std::uint8_t *prev, std::size_t n, std::size_t bpp) {
  switch (filter) {
  case 0:
    return true;
  case 1:
    for (std::size_t i = bpp; i < n; ++i) {
      row[i] = static_cast<std::uint8_t>(row[i] + row[i - bpp]);
    }
    return true;
  case 2:
    for (std::size_t i = 0; i < n; ++i) {
      row[i] = static_cast<std::uint8_t>(row[i] + prev[i]);
    }
    return true;
  case 3:
    for (std::size_t i = 0; i < bpp && i < n; ++i) {
      row[i] = static_cast<std::uint8_t>(row[i] + (prev[i] >> 1));
    }
    for (std::size_t i = bpp; i < n; ++i) {
      row[i] = static_cast<std::uint8_t>(row[i] + ((row[i - bpp] + prev[i]) >> 1));
    }
    return true;
  case 4:
    for (std::size_t i = 0; i < bpp && i < n; ++i) {
      row[i] = static_cast<std::uint8_t>(row[i] + prev[i]);
    }
    for (std::size_t i = bpp; i < n; ++i) {
      row[i] = static_cast<std::uint8_t>(row[i] + codec_internal::paeth(row[i - bpp], prev[i], prev[i - bpp]));
    }
    return true;
  default:
    return false;
  }
}

std::uint16_t sample(const std::uint8_t *row, std::size_t index, int depth) {
  if (depth == 16) {
    return load_be16(row + index * 2);
  }
  if (depth == 8) {
    return row[index];
  }
  std::size_t bit = index * static_cast<std::size_t>(depth);
  int shift = 8 - depth - static_cast<int>(bit % 8);
  return static_cast<std::uint16_t>((row[bit / 8] >> shift) & ((1 << depth) - 1));
}

std::uint8_t to8(std::uint16_t v, int depth) {
  switch (depth) {
  case 1:
    return v ? 255 : 0;
  case 2:
    return static_cast<std::uint8_t>(v * 0x55);
  case 4:
    return static_cast<std::uint8_t>(v * 0x11);
  case 16:
    return static_cast<std::uint8_t>(v >> 8);
  default:
    return static_cast<std::uint8_t>(v);
  }
}

void convert_low(const PngInfo &info, const std::uint8_t *row, const std::uint8_t *hi, std::uint8_t *out) {
  const std::size_t w = info.width;
  for (std::size_t x = 0; x < w; ++x) {
    std::uint8_t *o = out + x * 4;
    switch (info.color) {
    case 0:
      o[0] = o[1] = o[2] = static_cast<std::uint8_t>(sample(row, x, 16) & 255u);
      o[3] = hi[x * 4 + 3];
      break;
    case 2:
      for (std::size_t c = 0; c < 3; ++c) {
        o[c] = static_cast<std::uint8_t>(sample(row, x * 3 + c, 16) & 255u);
      }
      o[3] = hi[x * 4 + 3];
      break;
    case 4:
      o[0] = o[1] = o[2] = static_cast<std::uint8_t>(sample(row, x * 2, 16) & 255u);
      o[3] = static_cast<std::uint8_t>(sample(row, x * 2 + 1, 16) & 255u);
      break;
    default:
      for (std::size_t c = 0; c < 4; ++c) {
        o[c] = static_cast<std::uint8_t>(sample(row, x * 4 + c, 16) & 255u);
      }
      break;
    }
  }
}

void convert_row(const PngInfo &info, const std::uint8_t *row, std::uint8_t *out) {
  const std::size_t w = info.width;
  const int d = info.depth;
  if (info.color == 6 && d == 8) {
    std::memcpy(out, row, w * 4);
    return;
  }
  if (info.color == 2 && d == 8 && !info.has_trns) {
    for (std::size_t x = 0; x < w; ++x) {
      out[x * 4] = row[x * 3];
      out[x * 4 + 1] = row[x * 3 + 1];
      out[x * 4 + 2] = row[x * 3 + 2];
      out[x * 4 + 3] = 255;
    }
    return;
  }
  for (std::size_t x = 0; x < w; ++x) {
    std::uint8_t *o = out + x * 4;
    switch (info.color) {
    case 0: {
      std::uint16_t g = sample(row, x, d);
      std::uint8_t v = to8(g, d);
      o[0] = o[1] = o[2] = v;
      o[3] = info.has_trns && g == info.trns[0] ? 0 : 255;
      break;
    }
    case 2: {
      std::uint16_t r = sample(row, x * 3, d);
      std::uint16_t g = sample(row, x * 3 + 1, d);
      std::uint16_t b = sample(row, x * 3 + 2, d);
      o[0] = to8(r, d);
      o[1] = to8(g, d);
      o[2] = to8(b, d);
      o[3] = info.has_trns && r == info.trns[0] && g == info.trns[1] && b == info.trns[2] ? 0 : 255;
      break;
    }
    case 3: {
      std::uint16_t i = sample(row, x, d);
      std::memcpy(o, &info.palette[static_cast<std::size_t>(i) * 4], 4);
      break;
    }
    case 4:
      o[0] = o[1] = o[2] = to8(sample(row, x * 2, d), d);
      o[3] = to8(sample(row, x * 2 + 1, d), d);
      break;
    default:
      o[0] = to8(sample(row, x * 4, d), d);
      o[1] = to8(sample(row, x * 4 + 1, d), d);
      o[2] = to8(sample(row, x * 4 + 2, d), d);
      o[3] = to8(sample(row, x * 4 + 3, d), d);
      break;
    }
  }
}

#if defined(EDITOR_HAVE_ZLIB)

bool decode_png_streaming(const PngInfo &info, const RowSink &sink, std::string &error, DecodeStats *stats,
                          const RowSink *low_sink) {
  const bool deep = low_sink && info.depth == 16 && info.color != 3;
  const std::size_t bits = static_cast<std::size_t>(info.channels) * static_cast<std::size_t>(info.depth);
  const std::size_t stride = (static_cast<std::size_t>(info.width) * bits + 7) / 8;
  const std::size_t bpp = std::max<std::size_t>(1, bits / 8);
  const std::size_t pitch = stride + 1;
  const int height = static_cast<int>(info.height);
  if (pitch * static_cast<std::size_t>(std::min(kStripRows, height)) > UINT_MAX) {
    error = "PNG rows are too wide to decode";
    return false;
  }
  std::vector<std::uint8_t> raw(pitch * static_cast<std::size_t>(std::min(kStripRows, height)));
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(info.width) * 4 *
                                 static_cast<std::size_t>(std::min(kStripRows, height)));
  std::vector<std::uint8_t> low(deep ? rgba.size() : 0);
  std::vector<std::uint8_t> prev(stride, 0);
  InflateStream stream;
  if (!stream.ok()) {
    error = "zlib inflateInit failed";
    return false;
  }
  z_stream &zs = stream.get();
  std::size_t next_idat = 0;
  bool ended = false;
  bool ok = true;
  for (int y = 0; y < height && ok; y += kStripRows) {
    const int rows = std::min(kStripRows, height - y);
    auto t0 = Clock::now();
    zs.next_out = raw.data();
    zs.avail_out = static_cast<uInt>(pitch * static_cast<std::size_t>(rows));
    while (zs.avail_out > 0) {
      if (zs.avail_in == 0) {
        if (next_idat == info.idat.size()) {
          error = "PNG image data ends early";
          ok = false;
          break;
        }
        zs.next_in = const_cast<Bytef *>(info.idat[next_idat].first);
        zs.avail_in = static_cast<uInt>(info.idat[next_idat].second);
        ++next_idat;
      }
      if (ended) {
        error = "PNG image data ends early";
        ok = false;
        break;
      }
      int rc = inflate(&zs, Z_NO_FLUSH);
      if (rc == Z_STREAM_END) {
        ended = true;
      } else if (rc != Z_OK && rc != Z_BUF_ERROR) {
        error = std::string("PNG image data is corrupt: ") + (zs.msg ? zs.msg : "inflate error");
        ok = false;
        break;
      }
    }
    if (!ok) {
      break;
    }
    auto t1 = Clock::now();
    for (int r = 0; r < rows; ++r) {
      std::uint8_t *line = raw.data() + pitch * static_cast<std::size_t>(r);
      const std::uint8_t *above = r == 0 ? prev.data() : line - pitch + 1;
      if (!unfilter(line[0], line + 1, above, stride, bpp)) {
        error = "PNG row uses an unknown filter";
        ok = false;
        break;
      }
      convert_row(info, line + 1, rgba.data() + static_cast<std::size_t>(r) * info.width * 4);
      if (deep) {
        convert_low(info, line + 1, rgba.data() + static_cast<std::size_t>(r) * info.width * 4,
                    low.data() + static_cast<std::size_t>(r) * info.width * 4);
      }
    }
    if (!ok) {
      break;
    }
    std::memcpy(prev.data(), raw.data() + pitch * static_cast<std::size_t>(rows - 1) + 1, stride);
    auto t2 = Clock::now();
    sink(y, rows, rgba.data(), static_cast<std::size_t>(info.width) * 4);
    if (deep) {
      (*low_sink)(y, rows, low.data(), static_cast<std::size_t>(info.width) * 4);
    }
    if (stats) {
      stats->inflate_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
      stats->unfilter_ms += std::chrono::duration<double, std::milli>(t2 - t1).count();
      stats->sink_ms += ms_since(t2);
    }
  }
  if (ok && stats) {
    stats->streamed = true;
  }
  return ok;
}

#endif

}

ImageFormat sniff_image(const std::uint8_t *data, std::size_t size) {
  if (size >= 8 && std::memcmp(data, kPngSignature, 8) == 0) {
    return ImageFormat::Png;
  }
  if (size >= 3 && data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff) {
    return ImageFormat::Jpeg;
  }
  if (size >= 6 && (std::memcmp(data, "GIF87a", 6) == 0 || std::memcmp(data, "GIF89a", 6) == 0)) {
    return ImageFormat::Gif;
  }
  if (size >= 26 && data[0] == 'B' && data[1] == 'M') {
    return ImageFormat::Bmp;
  }
  if (size >= 8 && ((data[0] == 'I' && data[1] == 'I' && data[2] == 42 && data[3] == 0) ||
                    (data[0] == 'M' && data[1] == 'M' && data[2] == 0 && data[3] == 42))) {
    return ImageFormat::Tiff;
  }
  if (pnm_signature(data, size)) {
    return ImageFormat::Pnm;
  }
  int w = 0;
  int h = 0;
  if (tga_dimensions(data, size, w, h)) {
    return ImageFormat::Tga;
  }
  return ImageFormat::Unknown;
}

ImageMode image_mode(const std::uint8_t *data, std::size_t size) {
  const ImageFormat format = sniff_image(data, size);
  if (format == ImageFormat::Pnm) {
    return pnm_mode(data, size);
  }
  if (format == ImageFormat::Tga && tga_grayscale(data, size)) {
    return ImageMode::Gray;
  }
  return ImageMode::Rgb;
}

const char *image_format_name(ImageFormat format) {
  switch (format) {
  case ImageFormat::Png:
    return "png";
  case ImageFormat::Jpeg:
    return "jpeg";
  case ImageFormat::Gif:
    return "gif";
  case ImageFormat::Bmp:
    return "bmp";
  case ImageFormat::Tiff:
    return "tiff";
  case ImageFormat::Pnm:
    return "pnm";
  case ImageFormat::Tga:
    return "tga";
  default:
    return "unknown";
  }
}

bool image_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height) {
  ImageFormat format = sniff_image(data, size);
  if (format == ImageFormat::Tiff) {
    return tiff_dimensions(data, size, width, height);
  }
  if (format == ImageFormat::Tga) {
    return tga_dimensions(data, size, width, height);
  }
  if (format == ImageFormat::Pnm) {
    return pnm_dimensions(data, size, width, height);
  }
  if (format == ImageFormat::Png) {
    PngInfo info;
    if (!read_ihdr(data, size, info)) {
      return false;
    }
    width = static_cast<int>(info.width);
    height = static_cast<int>(info.height);
    return true;
  }
  if ((format == ImageFormat::Jpeg || format == ImageFormat::Gif || format == ImageFormat::Bmp) &&
      size <= static_cast<std::size_t>(INT_MAX)) {
    int comp = 0;
    return stbi_info_from_memory(data, static_cast<int>(size), &width, &height, &comp) != 0;
  }
  return false;
}

int image_orientation(const std::uint8_t *data, std::size_t size) {
  const ImageFormat format = sniff_image(data, size);
  if (format == ImageFormat::Tiff) {
    return tiff_orientation(data, size);
  }
  int out = 1;
  if (format == ImageFormat::Jpeg) {
    static const char kTag[6] = {'E', 'x', 'i', 'f', 0, 0};
    codec_internal::walk_jpeg_segments(data, size, [&](const codec_internal::JpegSegment &seg) {
      if (seg.marker == 0xE1 && seg.length > sizeof(kTag) && std::memcmp(seg.body, kTag, sizeof(kTag)) == 0) {
        out = tiff_orientation(seg.body + sizeof(kTag), seg.length - sizeof(kTag));
        return false;
      }
      return true;
    });
  }
  return out;
}

bool oriented_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height) {
  if (!image_dimensions(data, size, width, height)) {
    return false;
  }
  if (orientation_swaps(image_orientation(data, size))) {
    std::swap(width, height);
  }
  return true;
}

std::string embedded_xmp(const std::uint8_t *data, std::size_t size) {
  const ImageFormat format = sniff_image(data, size);
  if (format == ImageFormat::Tiff) {
    return tiff_xmp(data, size);
  }
  std::string out;
  if (format == ImageFormat::Jpeg) {
    static const char kTag[29] = "http://ns.adobe.com/xap/1.0/";
    codec_internal::walk_jpeg_segments(data, size, [&](const codec_internal::JpegSegment &seg) {
      if (seg.marker == 0xE1 && seg.length >= sizeof(kTag) && std::memcmp(seg.body, kTag, sizeof(kTag)) == 0) {
        out.assign(reinterpret_cast<const char *>(seg.body + sizeof(kTag)), seg.length - sizeof(kTag));
        return false;
      }
      return true;
    });
    return out;
  }
  if (format == ImageFormat::Png) {
    static const char kKey[] = "XML:com.adobe.xmp";
    codec_internal::walk_png_chunks(data, size, [&](const codec_internal::PngChunk &c) {
      if (!c.is("iTXt") || c.length <= sizeof(kKey) + 2 || std::memcmp(c.body, kKey, sizeof(kKey)) != 0) {
        return true;
      }
      const std::uint8_t *body = c.body;
      const std::size_t len = c.length;
      const bool compressed = body[sizeof(kKey)] != 0;
      std::size_t at = sizeof(kKey) + 2;
      for (int field = 0; field < 2 && at < len; ++field) {
        const void *nul = std::memchr(body + at, 0, len - at);
        if (!nul) {
          return false;
        }
        at = static_cast<std::size_t>(static_cast<const std::uint8_t *>(nul) - body) + 1;
      }
      if (at > len) {
        return false;
      }
      if (!compressed) {
        out.assign(reinterpret_cast<const char *>(body + at), len - at);
        return false;
      }
      if (len - at > static_cast<std::size_t>(INT_MAX)) {
        return false;
      }
      int got = 0;
      codec_internal::HeapPtr<char> text(
          stbi_zlib_decode_malloc(reinterpret_cast<const char *>(body + at), static_cast<int>(len - at), &got));
      if (text) {
        out.assign(text.get(), static_cast<std::size_t>(got));
      }
      return false;
    });
  }
  return out;
}

std::vector<std::uint8_t> embedded_icc(const std::uint8_t *data, std::size_t size) {
  const ImageFormat format = sniff_image(data, size);
  if (format == ImageFormat::Tiff) {
    return tiff_icc(data, size);
  }
  std::vector<std::uint8_t> out;
  if (format == ImageFormat::Png) {
    codec_internal::walk_png_chunks(data, size, [&](const codec_internal::PngChunk &c) {
      if (c.is("IDAT")) {
        return false;
      }
      if (!c.is("iCCP")) {
        return true;
      }
      const std::uint8_t *nul =
          static_cast<const std::uint8_t *>(std::memchr(c.body, 0, std::min<std::size_t>(c.length, 80)));
      if (!nul || static_cast<std::size_t>(nul - c.body) + 2 > c.length || nul[1] != 0) {
        return false;
      }
      const std::size_t skip = static_cast<std::size_t>(nul - c.body) + 2;
      if (c.length - skip > static_cast<std::size_t>(INT_MAX)) {
        return false;
      }
      int got = 0;
      codec_internal::HeapPtr<char> raw(stbi_zlib_decode_malloc(reinterpret_cast<const char *>(c.body + skip),
                                                                static_cast<int>(c.length - skip), &got));
      if (raw && got > 0) {
        out.assign(raw.get(), raw.get() + got);
      }
      return false;
    });
    return out;
  }
  if (format != ImageFormat::Jpeg) {
    return out;
  }
  std::vector<std::vector<std::uint8_t>> parts;
  static const char kTag[12] = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0};
  codec_internal::walk_jpeg_segments(data, size, [&](const codec_internal::JpegSegment &seg) {
    if (seg.marker == 0xE2 && seg.length > 14 && std::memcmp(seg.body, kTag, 12) == 0) {
      const std::size_t seq = seg.body[12];
      if (seq >= 1) {
        if (parts.size() < seq) {
          parts.resize(seq);
        }
        parts[seq - 1].assign(seg.body + 14, seg.body + seg.length);
      }
    }
    return true;
  });
  for (const auto &p : parts) {
    if (p.empty()) {
      return {};
    }
    out.insert(out.end(), p.begin(), p.end());
  }
  return out;
}

std::uint64_t tile_grid_bytes(std::int64_t width, std::int64_t height) {
  if (width <= 0 || height <= 0) {
    return 0;
  }
  const auto across = static_cast<std::uint64_t>((width + kTileSize - 1) / kTileSize);
  const auto down = static_cast<std::uint64_t>((height + kTileSize - 1) / kTileSize);
  return across * down * kTileBytes;
}

bool estimate_image(const std::uint8_t *data, std::size_t size, ImportEstimate &out) {
  if (!image_dimensions(data, size, out.width, out.height)) {
    return false;
  }
  const ImageFormat format = sniff_image(data, size);
  const auto pixels = static_cast<std::uint64_t>(out.width) * static_cast<std::uint64_t>(out.height);
  const bool png = format == ImageFormat::Png && size > 28;
  const std::uint64_t planes = (png && data[24] == 16) || (format == ImageFormat::Pnm && pnm_deep(data, size)) ||
                                        (format == ImageFormat::Tiff && tiff_sixteen_bit(data, size))
                                    ? 2
                                    : 1;
  std::uint64_t workspace = (png && data[28] == 0) || format == ImageFormat::Pnm ? 0 : pixels * 4;
  if (format == ImageFormat::Gif) {
    workspace += pixels * 8;
  }
  const std::uint64_t grid = tile_grid_bytes(out.width, out.height) * planes;
  out.layers = 1;
  out.bytes = grid * (image_orientation(data, size) != 1 ? 2 : 1) + workspace;
  out.partial = false;
  return true;
}

bool decode_image_stb(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error) {
  if (size > static_cast<std::size_t>(INT_MAX)) {
    error = "image file is larger than 2 GiB";
    return false;
  }
  int w = 0;
  int h = 0;
  int comp = 0;
  codec_internal::HeapPtr<stbi_uc> pixels(stbi_load_from_memory(data, static_cast<int>(size), &w, &h, &comp, 4));
  if (!pixels) {
    const char *reason = stbi_failure_reason();
    error =
        std::string(image_format_name(sniff_image(data, size))) + " decode failed: " + (reason ? reason : "unknown");
    return false;
  }
  sink(0, h, pixels.get(), static_cast<std::size_t>(w) * 4);
  return true;
}

bool decode_image(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error,
                  DecodeStats *stats, const RowSink *low) {
  ImageFormat format = sniff_image(data, size);
  if (format == ImageFormat::Unknown) {
    error = "file is not a PNG, JPEG, GIF, BMP, TIFF, Portable Bitmap or Targa image";
    return false;
  }
  int width = 0;
  int height = 0;
  if (image_dimensions(data, size, width, height) && !image_fits(width, height)) {
    error = "image is larger than " + std::to_string(kMaxImagePixels) + " pixels";
    return false;
  }
  if (format == ImageFormat::Tiff) {
    return decode_tiff(data, size, sink, error, low);
  }
  if (format == ImageFormat::Tga) {
    return decode_tga(data, size, sink, error);
  }
  if (format == ImageFormat::Pnm) {
    return decode_pnm(data, size, sink, error, low);
  }
#if defined(EDITOR_HAVE_ZLIB)
  if (format == ImageFormat::Png) {
    PngInfo info;
    if (!scan_png(data, size, info, error)) {
      return false;
    }
    if (info.interlace == 0) {
      return decode_png_streaming(info, sink, error, stats, low);
    }
  }
#endif
  return decode_image_stb(data, size, sink, error);
}

}
