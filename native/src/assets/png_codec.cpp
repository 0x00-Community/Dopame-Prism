#include "editor/png_codec.hpp"

#include "editor/image_codec.hpp"
#include "editor/memory.hpp"
#include "editor/thread_pool.hpp"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>

#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "editor/zlib_stream.hpp"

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
    for (int x = 0; x < width; ++x) {
      const unsigned a = src[x * 4 + 3];
      for (int c = 0; c < 3; ++c) {
        dst[x * 3 + c] = static_cast<std::uint8_t>((src[x * 4 + c] * a + 255u * (255u - a) + 127u) / 255u);
      }
    }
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

void put_be32(std::uint8_t *p, std::uint32_t v) {
  p[0] = static_cast<std::uint8_t>(v >> 24);
  p[1] = static_cast<std::uint8_t>(v >> 16);
  p[2] = static_cast<std::uint8_t>(v >> 8);
  p[3] = static_cast<std::uint8_t>(v);
}

void append_be32(ByteBuffer &out, std::uint32_t v) {
  std::uint8_t b[4];
  put_be32(b, v);
  out.insert(out.end(), b, b + 4);
}

inline std::uint8_t paeth(int a, int b, int c) {
  int p = a + b - c;
  int pa = p > a ? p - a : a - p;
  int pb = p > b ? p - b : b - p;
  int pc = p > c ? p - c : c - p;
  if (pa <= pb && pa <= pc) {
    return static_cast<std::uint8_t>(a);
  }
  return static_cast<std::uint8_t>(pb <= pc ? b : c);
}

std::uint64_t residual_cost(const std::uint8_t *r, std::size_t n) {
  std::uint64_t cost = 0;
  for (std::size_t i = 0; i < n; ++i) {
    std::uint8_t v = r[i];
    cost += v < 128 ? v : 256u - v;
  }
  return cost;
}

void filter_row(const std::uint8_t *row, const std::uint8_t *prev, std::size_t n, std::uint8_t *out) {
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
  for (std::size_t i = 0; i < 4 && i < n; ++i) {
    sub[i] = row[i];
    up[i] = static_cast<std::uint8_t>(row[i] - prev[i]);
    avg[i] = static_cast<std::uint8_t>(row[i] - (prev[i] >> 1));
    pae[i] = static_cast<std::uint8_t>(row[i] - prev[i]);
  }
  for (std::size_t i = 4; i < n; ++i) {
    sub[i] = static_cast<std::uint8_t>(row[i] - row[i - 4]);
    up[i] = static_cast<std::uint8_t>(row[i] - prev[i]);
    avg[i] = static_cast<std::uint8_t>(row[i] - ((row[i - 4] + prev[i]) >> 1));
  }
  for (std::size_t i = 4; i < n; ++i) {
    pae[i] = static_cast<std::uint8_t>(row[i] - paeth(row[i - 4], prev[i], prev[i - 4]));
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
  put_be32(ihdr, static_cast<std::uint32_t>(width));
  put_be32(ihdr + 4, static_cast<std::uint32_t>(height));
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
  put_be32(trailer, static_cast<std::uint32_t>(adler));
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
                      int level, std::size_t band_bytes) {
  const std::size_t row_bytes = static_cast<std::size_t>(width) * 4;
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
    put_be32(ihdr, static_cast<std::uint32_t>(width));
    put_be32(ihdr + 4, static_cast<std::uint32_t>(height));
    ihdr[8] = 8;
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
        filter_row(row, above, row_bytes, band + r * line);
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
      put_be32(trailer, static_cast<std::uint32_t>(adler));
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
                      int level, std::size_t band_bytes) {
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
