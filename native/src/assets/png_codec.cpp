#include "editor/png_codec.hpp"

#include "editor/endian.hpp"
#include "editor/image_codec.hpp"
#include "editor/memory.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>

#define STBI_WRITE_NO_STDIO
#define STBIW_MALLOC(sz) editor::heap_malloc(sz)
#define STBIW_REALLOC(p, newsz) editor::heap_realloc(p, newsz)
#define STBIW_FREE(p) editor::heap_free(p)
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "editor/zlib_stream.hpp"

#include "codec_internal.hpp"

namespace editor {

namespace {

constexpr std::uint8_t kPngSignature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};

struct StbSink {
  ByteBuffer out;
  bool failed = false;
};

void append_bytes(void *context, void *data, int size) {
  auto *sink = static_cast<StbSink *>(context);
  if (sink->failed) {
    return;
  }
  const auto *p = static_cast<const std::uint8_t *>(data);
  try {
    sink->out.insert(sink->out.end(), p, p + size);
  } catch (const std::bad_alloc &) {
    sink->failed = true;
  }
}

ByteBuffer take(StbSink &sink) {
  if (sink.failed) {
    throw std::bad_alloc();
  }
  return std::move(sink.out);
}

}

namespace {

std::uint32_t chunk_crc(const std::uint8_t *data, std::size_t len) {
  static const auto table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t n = 0; n < 256; ++n) {
      std::uint32_t c = n;
      for (int k = 0; k < 8; ++k) {
        c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      }
      t[n] = c;
    }
    return t;
  }();
  std::uint32_t c = 0xFFFFFFFFu;
  for (std::size_t i = 0; i < len; ++i) {
    c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
  }
  return c ^ 0xFFFFFFFFu;
}

ByteBuffer iccp_chunk(const std::vector<std::uint8_t> &icc, const std::string &name) {
  std::string label = name.substr(0, 79);
  for (char &ch : label) {
    if (static_cast<unsigned char>(ch) < 32 || static_cast<unsigned char>(ch) > 126) {
      ch = '_';
    }
  }
  if (label.empty()) {
    label = "ICC profile";
  }
  int zlen = 0;
  codec_internal::HeapPtr<unsigned char> z(
      stbi_zlib_compress(const_cast<unsigned char *>(icc.data()), static_cast<int>(icc.size()), &zlen, 8));
  ByteBuffer chunk;
  if (!z) {
    return chunk;
  }
  const std::size_t len = label.size() + 2 + static_cast<std::size_t>(zlen);
  chunk.resize(12 + len);
  store_be32(chunk.data(), static_cast<std::uint32_t>(len));
  std::memcpy(chunk.data() + 4, "iCCP", 4);
  std::memcpy(chunk.data() + 8, label.data(), label.size());
  chunk[8 + label.size()] = 0;
  chunk[9 + label.size()] = 0;
  std::memcpy(chunk.data() + 10 + label.size(), z.get(), static_cast<std::size_t>(zlen));
  store_be32(chunk.data() + 8 + len, chunk_crc(chunk.data() + 4, len + 4));
  return chunk;
}

}

static ByteBuffer itxt_xmp_chunk(const std::string &xmp) {
  static const char kKey[] = "XML:com.adobe.xmp";
  const std::size_t head = sizeof(kKey) + 4;
  const std::size_t len = head + xmp.size();
  ByteBuffer chunk(12 + len, 0);
  store_be32(chunk.data(), static_cast<std::uint32_t>(len));
  std::memcpy(chunk.data() + 4, "iTXt", 4);
  std::memcpy(chunk.data() + 8, kKey, sizeof(kKey));
  std::memcpy(chunk.data() + 8 + head, xmp.data(), xmp.size());
  store_be32(chunk.data() + 8 + len, chunk_crc(chunk.data() + 4, len + 4));
  return chunk;
}

static ByteSink after_ihdr(const ByteSink &sink, ByteBuffer chunk) {
  constexpr std::size_t kHead = 8 + 25;
  struct State {
    ByteBuffer head;
    ByteBuffer chunk;
    bool done = false;
  };
  auto state = std::make_shared<State>();
  state->chunk = std::move(chunk);
  return [sink, state](const std::uint8_t *data, std::size_t size) {
    if (state->done) {
      sink(data, size);
      return;
    }
    const std::size_t need = kHead - state->head.size();
    const std::size_t take = std::min(need, size);
    state->head.insert(state->head.end(), data, data + take);
    if (state->head.size() < kHead) {
      return;
    }
    state->done = true;
    sink(state->head.data(), state->head.size());
    sink(state->chunk.data(), state->chunk.size());
    if (size > take) {
      sink(data + take, size - take);
    }
  };
}

ByteSink with_png_icc(const ByteSink &sink, const std::vector<std::uint8_t> &icc, const std::string &name) {
  return icc.empty() ? sink : after_ihdr(sink, iccp_chunk(icc, name));
}

ByteSink with_png_xmp(const ByteSink &sink, const std::string &xmp) {
  return xmp.empty() || xmp.size() > (std::size_t{1} << 24) ? sink : after_ihdr(sink, itxt_xmp_chunk(xmp));
}

ByteBuffer jpeg_with_icc(const ByteBuffer &jpeg, const std::vector<std::uint8_t> &icc) {
  if (icc.empty() || jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) {
    return jpeg;
  }
  std::size_t at = 2;
  if (jpeg.size() > 6 && jpeg[2] == 0xFF && jpeg[3] == 0xE0) {
    at = 4 + load_be16(jpeg.data() + 4);
  }
  constexpr std::size_t kMaxPart = 65519;
  const std::size_t count = (icc.size() + kMaxPart - 1) / kMaxPart;
  if (count > 255) {
    return jpeg;
  }
  ByteBuffer out(jpeg.begin(), jpeg.begin() + static_cast<std::ptrdiff_t>(at));
  static const char kTag[12] = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0};
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t from = i * kMaxPart;
    const std::size_t n = std::min(kMaxPart, icc.size() - from);
    const std::size_t len = 2 + 12 + 2 + n;
    const std::size_t base = out.size();
    out.resize(base + 2 + len);
    out[base] = 0xFF;
    out[base + 1] = 0xE2;
    store_be16(out.data() + base + 2, static_cast<std::uint16_t>(len));
    std::memcpy(out.data() + base + 4, kTag, 12);
    out[base + 16] = static_cast<std::uint8_t>(i + 1);
    out[base + 17] = static_cast<std::uint8_t>(count);
    std::memcpy(out.data() + base + 18, icc.data() + from, n);
  }
  out.insert(out.end(), jpeg.begin() + static_cast<std::ptrdiff_t>(at), jpeg.end());
  return out;
}

ByteBuffer jpeg_with_xmp(const ByteBuffer &jpeg, const std::string &xmp) {
  static const char kTag[29] = "http://ns.adobe.com/xap/1.0/";
  if (xmp.empty() || xmp.size() > 65535 - 2 - sizeof(kTag) || jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) {
    return jpeg;
  }
  std::size_t at = 2;
  if (jpeg.size() > 6 && jpeg[2] == 0xFF && jpeg[3] == 0xE0) {
    at = 4 + load_be16(jpeg.data() + 4);
  }
  const std::size_t len = 2 + sizeof(kTag) + xmp.size();
  ByteBuffer out(jpeg.begin(), jpeg.begin() + static_cast<std::ptrdiff_t>(at));
  const std::size_t base = out.size();
  out.resize(base + 2 + len);
  out[base] = 0xFF;
  out[base + 1] = 0xE1;
  store_be16(out.data() + base + 2, static_cast<std::uint16_t>(len));
  std::memcpy(out.data() + base + 4, kTag, sizeof(kTag));
  std::memcpy(out.data() + base + 4 + sizeof(kTag), xmp.data(), xmp.size());
  out.insert(out.end(), jpeg.begin() + static_cast<std::ptrdiff_t>(at), jpeg.end());
  return out;
}

bool png_signature(const std::uint8_t *data, std::size_t size) {
  return size >= 8 && std::memcmp(data, kPngSignature, 8) == 0;
}

bool png_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height) {
  return png_signature(data, size) && image_dimensions(data, size, width, height);
}

bool decode_png(const std::uint8_t *data, std::size_t size, Image &out, std::string &error) {
  int w = 0;
  int h = 0;
  if (!png_dimensions(data, size, w, h)) {
    error = "binary is not a PNG";
    return false;
  }
  out.width = w;
  out.height = h;
  out.rgba.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
  const std::size_t pitch = static_cast<std::size_t>(w) * 4;
  return decode_image(
      data, size,
      [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
        for (int r = 0; r < rows; ++r) {
          std::memcpy(out.rgba.data() + static_cast<std::size_t>(y + r) * pitch,
                      rgba + static_cast<std::size_t>(r) * stride, pitch);
        }
      },
      error);
}

ByteBuffer encode_png_stb(const std::uint8_t *rgba, int width, int height, std::size_t stride) {
  StbSink sink;
  stbi_write_png_to_func(append_bytes, &sink, width, height, 4, rgba, static_cast<int>(stride));
  return take(sink);
}

ByteBuffer encode_jpeg_rgb(const std::uint8_t *rgb, int width, int height, int quality) {
  StbSink sink;
  if (!stbi_write_jpg_to_func(append_bytes, &sink, width, height, 3, rgb, std::clamp(quality, 1, 100))) {
    sink.out.clear();
  }
  return take(sink);
}

ByteBuffer encode_jpeg(const std::uint8_t *rgba, int width, int height, std::size_t stride, int quality) {
  ByteBuffer rgb(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3);
  for (int y = 0; y < height; ++y) {
    const std::uint8_t *src = rgba + static_cast<std::size_t>(y) * stride;
    std::uint8_t *dst = rgb.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 3;
    flatten_over_white(src, dst, width);
  }
  return encode_jpeg_rgb(rgb.data(), width, height, quality);
}

#if defined(EDITOR_HAVE_ZLIB)

namespace {

constexpr std::size_t kChunkTarget = std::size_t{1} << 20;

void run_parallel(ThreadPool *pool, std::size_t n, const std::function<void(std::size_t)> &fn) {
  if (pool) {
    pool->parallel_for(n, fn);
    return;
  }
  for (std::size_t i = 0; i < n; ++i) {
    fn(i);
  }
}

void append_be32(ByteBuffer &out, std::uint32_t v) {
  std::uint8_t b[4];
  store_be32(b, v);
  out.insert(out.end(), b, b + 4);
}

std::uint64_t residual_cost(const std::uint8_t *r, std::size_t n) {
  std::uint64_t cost = 0;
  for (std::size_t i = 0; i < n; ++i) {
    std::uint8_t v = r[i];
    cost += v < 128 ? v : 256u - v;
  }
  return cost;
}

void filter_row(const std::uint8_t *row, const std::uint8_t *prev, std::size_t n, std::uint8_t *out,
                std::size_t bpp = 4) {
  thread_local std::vector<std::uint8_t> scratch;
  thread_local std::vector<std::uint8_t> zeros;
  if (scratch.size() < n * 4) {
    scratch.assign(n * 4, 0);
  }
  if (!prev) {
    if (zeros.size() < n) {
      zeros.assign(n, 0);
    }
    prev = zeros.data();
  }
  std::uint8_t *sub = scratch.data();
  std::uint8_t *up = sub + n;
  std::uint8_t *avg = up + n;
  std::uint8_t *pae = avg + n;
  for (std::size_t i = 0; i < bpp && i < n; ++i) {
    sub[i] = row[i];
    up[i] = static_cast<std::uint8_t>(row[i] - prev[i]);
    avg[i] = static_cast<std::uint8_t>(row[i] - (prev[i] >> 1));
    pae[i] = static_cast<std::uint8_t>(row[i] - prev[i]);
  }
  for (std::size_t i = bpp; i < n; ++i) {
    sub[i] = static_cast<std::uint8_t>(row[i] - row[i - bpp]);
    up[i] = static_cast<std::uint8_t>(row[i] - prev[i]);
    avg[i] = static_cast<std::uint8_t>(row[i] - ((row[i - bpp] + prev[i]) >> 1));
  }
  for (std::size_t i = bpp; i < n; ++i) {
    pae[i] = static_cast<std::uint8_t>(row[i] - codec_internal::paeth(row[i - bpp], prev[i], prev[i - bpp]));
  }
  const std::uint8_t *candidates[5] = {row, sub, up, avg, pae};
  std::uint64_t best_cost = UINT64_MAX;
  int best = 0;
  for (int f = 0; f < 5; ++f) {
    std::uint64_t cost = residual_cost(candidates[f], n);
    if (cost < best_cost) {
      best_cost = cost;
      best = f;
    }
  }
  out[0] = static_cast<std::uint8_t>(best);
  std::memcpy(out + 1, candidates[best], n);
}

struct DeflatePart {
  ByteBuffer bytes;
  std::uint32_t adler = 1;
  std::uint32_t crc = 0;
  std::size_t input = 0;
  bool ok = false;
};

void deflate_part(const std::uint8_t *data, std::size_t start, std::size_t len, bool last, int level,
                  DeflatePart &part) {
  DeflateStream stream(level, -15, 8);
  if (!stream.ok()) {
    return;
  }
  z_stream &zs = stream.get();
  if (start > 0) {
    std::size_t dict = std::min<std::size_t>(32768, start);
    deflateSetDictionary(&zs, data + start - dict, static_cast<uInt>(dict));
  }
  part.bytes.resize(deflateBound(&zs, static_cast<uLong>(len)) + 64);
  zs.next_in = const_cast<Bytef *>(data + start);
  zs.avail_in = static_cast<uInt>(len);
  int flush = last ? Z_FINISH : Z_SYNC_FLUSH;
  for (;;) {
    if (zs.total_out == part.bytes.size()) {
      part.bytes.resize(part.bytes.size() * 2);
    }
    zs.next_out = part.bytes.data() + zs.total_out;
    zs.avail_out = static_cast<uInt>(part.bytes.size() - zs.total_out);
    int rc = deflate(&zs, flush);
    if (rc == Z_STREAM_ERROR) {
      return;
    }
    if (last ? rc == Z_STREAM_END : (zs.avail_in == 0 && zs.avail_out > 0)) {
      break;
    }
  }
  part.bytes.resize(zs.total_out);
  part.input = len;
  part.adler = static_cast<std::uint32_t>(adler32(1, data + start, static_cast<uInt>(len)));
  part.crc = static_cast<std::uint32_t>(crc32(0, part.bytes.data(), static_cast<uInt>(part.bytes.size())));
  part.ok = true;
}

void append_chunk(ByteBuffer &out, const char *type, const std::uint8_t *data, std::size_t len) {
  append_be32(out, static_cast<std::uint32_t>(len));
  std::size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  if (len > 0) {
    out.insert(out.end(), data, data + len);
  }
  uLong crc = crc32(0, out.data() + start, static_cast<uInt>(len + 4));
  append_be32(out, static_cast<std::uint32_t>(crc));
}
}

ByteBuffer encode_png_level(const std::uint8_t *rgba, int width, int height, std::size_t stride, ThreadPool *pool,
                            int level, PngTimings *timings) {
  auto t0 = std::chrono::steady_clock::now();
  const std::size_t row_bytes = static_cast<std::size_t>(width) * 4;
  const std::size_t line = row_bytes + 1;
  const std::size_t rows = static_cast<std::size_t>(height);
  ByteBuffer filtered(line * rows);
  const std::size_t band = 16;
  run_parallel(pool, (rows + band - 1) / band, [&](std::size_t b) {
    for (std::size_t y = b * band; y < std::min(rows, (b + 1) * band); ++y) {
      const std::uint8_t *row = rgba + y * stride;
      const std::uint8_t *prev = y > 0 ? rgba + (y - 1) * stride : nullptr;
      filter_row(row, prev, row_bytes, filtered.data() + y * line);
    }
  });
  auto t1 = std::chrono::steady_clock::now();
  std::size_t rows_per_part = std::max<std::size_t>(1, kChunkTarget / line);
  std::size_t parts_count = (rows + rows_per_part - 1) / rows_per_part;
  std::vector<DeflatePart> parts(parts_count);
  run_parallel(pool, parts_count, [&](std::size_t i) {
    std::size_t start = i * rows_per_part * line;
    std::size_t end = std::min(rows, (i + 1) * rows_per_part) * line;
    deflate_part(filtered.data(), start, end - start, i + 1 == parts_count, level, parts[i]);
  });
  auto t2 = std::chrono::steady_clock::now();
  std::size_t compressed = 2 + 4;
  uLong adler = 1;
  for (const DeflatePart &p : parts) {
    if (!p.ok) {
      return {};
    }
    compressed += p.bytes.size();
    adler = adler32_combine(adler, p.adler, static_cast<z_off_t>(p.input));
  }
  if (compressed > static_cast<std::size_t>(INT32_MAX)) {
    return {};
  }
  ByteBuffer out;
  out.reserve(compressed + 128);
  static const std::uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  out.insert(out.end(), kSignature, kSignature + 8);
  std::uint8_t ihdr[13];
  store_be32(ihdr, static_cast<std::uint32_t>(width));
  store_be32(ihdr + 4, static_cast<std::uint32_t>(height));
  ihdr[8] = 8;
  ihdr[9] = 6;
  ihdr[10] = 0;
  ihdr[11] = 0;
  ihdr[12] = 0;
  append_chunk(out, "IHDR", ihdr, sizeof(ihdr));
  append_be32(out, static_cast<std::uint32_t>(compressed));
  static const std::uint8_t kIdatHead[6] = {'I', 'D', 'A', 'T', 0x78, 0x9c};
  out.insert(out.end(), kIdatHead, kIdatHead + 6);
  uLong crc = crc32(0, kIdatHead, 6);
  for (const DeflatePart &p : parts) {
    out.insert(out.end(), p.bytes.begin(), p.bytes.end());
    crc = crc32_combine(crc, p.crc, static_cast<z_off_t>(p.bytes.size()));
  }
  std::uint8_t trailer[4];
  store_be32(trailer, static_cast<std::uint32_t>(adler));
  out.insert(out.end(), trailer, trailer + 4);
  crc = crc32(crc, trailer, 4);
  append_be32(out, static_cast<std::uint32_t>(crc));
  append_chunk(out, "IEND", nullptr, 0);
  if (timings) {
    timings->filter_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    timings->deflate_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    timings->assemble_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t2).count();
  }
  return out;
}

ByteBuffer encode_png(const std::uint8_t *rgba, int width, int height, std::size_t stride, ThreadPool *pool) {
  return encode_png_level(rgba, width, height, stride, pool, kPngDefaultLevel, nullptr);
}

bool encode_png_bands(int width, int height, const BandSource &source, const ByteSink &sink, ThreadPool *pool,
                      int level, std::size_t band_bytes, int depth) {
  const std::size_t bpp = depth == 16 ? 8 : 4;
  const std::size_t row_bytes = static_cast<std::size_t>(width) * bpp;
  const std::size_t line = row_bytes + 1;
  constexpr std::size_t kDict = 32768;
  const int band_rows = static_cast<int>(std::max<std::size_t>(16, band_bytes / line));
  const std::size_t rows_per_part = std::max<std::size_t>(1, kChunkTarget / line);
  ByteBuffer rgba(row_bytes * static_cast<std::size_t>(std::min(band_rows, height)));
  ByteBuffer prev_row(row_bytes);
  ByteBuffer filtered(kDict + line * static_cast<std::size_t>(std::min(band_rows, height)));
  std::size_t prefix = 0;
  uLong adler = 1;
  {
    ByteBuffer head;
    static const std::uint8_t kSignature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    head.insert(head.end(), kSignature, kSignature + 8);
    std::uint8_t ihdr[13];
    store_be32(ihdr, static_cast<std::uint32_t>(width));
    store_be32(ihdr + 4, static_cast<std::uint32_t>(height));
    ihdr[8] = static_cast<std::uint8_t>(depth == 16 ? 16 : 8);
    ihdr[9] = 6;
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    append_chunk(head, "IHDR", ihdr, sizeof(ihdr));
    sink(head.data(), head.size());
  }
  for (int y0 = 0; y0 < height; y0 += band_rows) {
    const int rows = std::min(band_rows, height - y0);
    const bool first = y0 == 0;
    const bool last = y0 + rows == height;
    source(y0, rows, rgba.data(), row_bytes);
    std::uint8_t *band = filtered.data() + prefix;
    const std::size_t band_parts = (static_cast<std::size_t>(rows) + rows_per_part - 1) / rows_per_part;
    run_parallel(pool, (static_cast<std::size_t>(rows) + 15) / 16, [&](std::size_t b) {
      for (std::size_t r = b * 16; r < std::min(static_cast<std::size_t>(rows), (b + 1) * 16); ++r) {
        const std::uint8_t *row = rgba.data() + r * row_bytes;
        const std::uint8_t *above = r > 0 ? row - row_bytes : (first ? nullptr : prev_row.data());
        filter_row(row, above, row_bytes, band + r * line, bpp);
      }
    });
    std::memcpy(prev_row.data(), rgba.data() + static_cast<std::size_t>(rows - 1) * row_bytes, row_bytes);
    std::vector<DeflatePart> parts(band_parts);
    run_parallel(pool, band_parts, [&](std::size_t i) {
      const std::size_t start = prefix + i * rows_per_part * line;
      const std::size_t end = prefix + std::min(static_cast<std::size_t>(rows), (i + 1) * rows_per_part) * line;
      deflate_part(filtered.data(), start, end - start, last && i + 1 == band_parts, level, parts[i]);
    });
    ByteBuffer data;
    std::size_t total = (first ? 2 : 0) + (last ? 4 : 0);
    for (const DeflatePart &part : parts) {
      if (!part.ok) {
        return false;
      }
      total += part.bytes.size();
    }
    data.reserve(total);
    if (first) {
      data.push_back(0x78);
      data.push_back(0x9c);
    }
    for (const DeflatePart &part : parts) {
      data.insert(data.end(), part.bytes.begin(), part.bytes.end());
      adler = adler32_combine(adler, part.adler, static_cast<z_off_t>(part.input));
    }
    if (last) {
      std::uint8_t trailer[4];
      store_be32(trailer, static_cast<std::uint32_t>(adler));
      data.insert(data.end(), trailer, trailer + 4);
    }
    if (data.size() > static_cast<std::size_t>(INT32_MAX)) {
      return false;
    }
    ByteBuffer chunk;
    chunk.reserve(data.size() + 12);
    append_chunk(chunk, "IDAT", data.data(), data.size());
    sink(chunk.data(), chunk.size());
    const std::size_t used = prefix + static_cast<std::size_t>(rows) * line;
    const std::size_t keep = std::min(kDict, used);
    std::memmove(filtered.data(), filtered.data() + used - keep, keep);
    prefix = keep;
  }
  ByteBuffer tail;
  append_chunk(tail, "IEND", nullptr, 0);
  sink(tail.data(), tail.size());
  return true;
}

#else

ByteBuffer encode_png_level(const std::uint8_t *rgba, int width, int height, std::size_t stride, ThreadPool *pool,
                            int level, PngTimings *timings) {
  (void)pool;
  (void)level;
  (void)timings;
  return encode_png_stb(rgba, width, height, stride);
}

ByteBuffer encode_png(const std::uint8_t *rgba, int width, int height, std::size_t stride, ThreadPool *pool) {
  (void)pool;
  return encode_png_stb(rgba, width, height, stride);
}

bool encode_png_bands(int width, int height, const BandSource &source, const ByteSink &sink, ThreadPool *pool,
                      int level, std::size_t band_bytes, int depth) {
  if (depth == 16) {
    return false;
  }
  (void)pool;
  (void)level;
  (void)band_bytes;
  ByteBuffer rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
  source(0, height, rgba.data(), static_cast<std::size_t>(width) * 4);
  ByteBuffer png = encode_png_stb(rgba.data(), width, height, static_cast<std::size_t>(width) * 4);
  sink(png.data(), png.size());
  return !png.empty();
}

#endif

}
