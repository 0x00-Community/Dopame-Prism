#include "editor/assets/codecs/png_codec.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/base/endian.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/scratch.hpp"
#include "editor/scheduler/thread_pool.hpp"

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

#include "editor/assets/codecs/zlib_stream.hpp"

#include "codec_internal.hpp"

namespace editor {

namespace {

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

std::uint32_t png_crc(std::uint32_t crc, const std::uint8_t *data, std::size_t len) {
#if defined(EDITOR_HAVE_ZLIB)
  while (len > 0) {
    const uInt step = static_cast<uInt>(std::min<std::size_t>(len, UINT_MAX));
    crc = static_cast<std::uint32_t>(crc32(crc, data, step));
    data += step;
    len -= step;
  }
  return crc;
#else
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
  std::uint32_t c = crc ^ 0xFFFFFFFFu;
  for (std::size_t i = 0; i < len; ++i) {
    c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
  }
  return c ^ 0xFFFFFFFFu;
#endif
}

void append_chunk(ByteBuffer &out, const char *type, const std::uint8_t *data, std::size_t len) {
  ByteWriter<ByteBuffer> w(out);
  w.u32(static_cast<std::uint32_t>(len));
  const std::size_t start = out.size();
  w.fourcc(type);
  w.bytes(data, len);
  w.u32(png_crc(0, out.data() + start, len + 4));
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
  ByteBuffer body(label.begin(), label.end());
  body.push_back(0);
  body.push_back(0);
  body.insert(body.end(), z.get(), z.get() + zlen);
  append_chunk(chunk, "iCCP", body.data(), body.size());
  return chunk;
}

ByteBuffer itxt_xmp_chunk(const std::string &xmp) {
  static const char kKey[] = "XML:com.adobe.xmp";
  ByteBuffer body(sizeof(kKey) + 4, 0);
  std::memcpy(body.data(), kKey, sizeof(kKey));
  body.insert(body.end(), xmp.begin(), xmp.end());
  ByteBuffer chunk;
  append_chunk(chunk, "iTXt", body.data(), body.size());
  return chunk;
}

ByteSink after_ihdr(const ByteSink &sink, ByteBuffer chunk) {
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

std::size_t jpeg_insert_at(const ByteBuffer &jpeg) {
  if (jpeg.size() > 6 && jpeg[2] == 0xFF && jpeg[3] == 0xE0) {
    return std::min(jpeg.size(), 4 + std::size_t{load_be16(jpeg.data() + 4)});
  }
  return 2;
}

ByteBuffer jpeg_with_segments(const ByteBuffer &jpeg, const ByteBuffer &segments) {
  const auto at = jpeg.begin() + static_cast<std::ptrdiff_t>(jpeg_insert_at(jpeg));
  ByteBuffer out(jpeg.begin(), at);
  out.insert(out.end(), segments.begin(), segments.end());
  out.insert(out.end(), at, jpeg.end());
  return out;
}

}

ByteSink with_png_icc(const ByteSink &sink, const std::vector<std::uint8_t> &icc, const std::string &name) {
  return icc.empty() ? sink : after_ihdr(sink, iccp_chunk(icc, name));
}

ByteSink with_png_xmp(const ByteSink &sink, const std::string &xmp) {
  return xmp.empty() || xmp.size() > (std::size_t{1} << 24) ? sink : after_ihdr(sink, itxt_xmp_chunk(xmp));
}

ByteBuffer jpeg_with_icc(const ByteBuffer &jpeg, const std::vector<std::uint8_t> &icc, bool *embedded) {
  if (embedded) {
    *embedded = false;
  }
  if (icc.empty() || jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) {
    return jpeg;
  }
  constexpr std::size_t kMaxPart = 65519;
  const std::size_t count = (icc.size() + kMaxPart - 1) / kMaxPart;
  if (count > 255) {
    return jpeg;
  }
  if (embedded) {
    *embedded = true;
  }
  static const char kTag[12] = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0};
  ByteBuffer segments;
  ByteWriter<ByteBuffer> w(segments);
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t from = i * kMaxPart;
    const std::size_t n = std::min(kMaxPart, icc.size() - from);
    w.u8(0xFF);
    w.u8(0xE2);
    w.u16(static_cast<std::uint16_t>(2 + sizeof(kTag) + 2 + n));
    w.bytes(kTag, sizeof(kTag));
    w.u8(static_cast<std::uint8_t>(i + 1));
    w.u8(static_cast<std::uint8_t>(count));
    w.bytes(icc.data() + from, n);
  }
  return jpeg_with_segments(jpeg, segments);
}

ByteBuffer jpeg_with_xmp(const ByteBuffer &jpeg, const std::string &xmp) {
  static const char kTag[29] = "http://ns.adobe.com/xap/1.0/";
  if (xmp.empty() || xmp.size() > 65535 - 2 - sizeof(kTag) || jpeg.size() < 4 || jpeg[0] != 0xFF || jpeg[1] != 0xD8) {
    return jpeg;
  }
  ByteBuffer segment;
  ByteWriter<ByteBuffer> w(segment);
  w.u8(0xFF);
  w.u8(0xE1);
  w.u16(static_cast<std::uint16_t>(2 + sizeof(kTag) + xmp.size()));
  w.bytes(kTag, sizeof(kTag));
  w.raw(xmp);
  return jpeg_with_segments(jpeg, segment);
}

bool png_signature(const std::uint8_t *data, std::size_t size) {
  return size >= 8 && std::memcmp(data, codec_internal::kPngSignature, 8) == 0;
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
  if (!image_fits(w, h)) {
    error = "PNG is larger than " + std::to_string(kMaxImagePixels) + " pixels";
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

void append_png_head(ByteBuffer &out, int width, int height, int depth) {
  out.insert(out.end(), std::begin(codec_internal::kPngSignature), std::end(codec_internal::kPngSignature));
  ByteBuffer ihdr;
  ByteWriter<ByteBuffer> w(ihdr);
  w.u32(static_cast<std::uint32_t>(width));
  w.u32(static_cast<std::uint32_t>(height));
  w.u8(static_cast<std::uint8_t>(depth));
  w.u8(6);
  w.zeros(3);
  append_chunk(out, "IHDR", ihdr.data(), ihdr.size());
}

void run_parallel(ThreadPool *pool, std::size_t n, const std::function<void(std::size_t)> &fn) {
  if (pool) {
    pool->parallel_for(n, fn);
    return;
  }
  for (std::size_t i = 0; i < n; ++i) {
    fn(i);
  }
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
  thread_local ScratchBuffer<std::uint8_t> scratch_buffer;
  ScratchLease<std::uint8_t> scratch(scratch_buffer);
  thread_local ScratchBuffer<std::uint8_t> zeros_buffer;
  ScratchLease<std::uint8_t> zeros(zeros_buffer);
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
  append_png_head(out, width, height, 8);
  ByteWriter<ByteBuffer> w(out);
  w.u32(static_cast<std::uint32_t>(compressed));
  static const std::uint8_t kIdatHead[6] = {'I', 'D', 'A', 'T', 0x78, 0x9c};
  w.bytes(kIdatHead, sizeof(kIdatHead));
  uLong crc = crc32(0, kIdatHead, 6);
  for (const DeflatePart &p : parts) {
    w.bytes(p.bytes.data(), p.bytes.size());
    crc = crc32_combine(crc, p.crc, static_cast<z_off_t>(p.bytes.size()));
  }
  std::uint8_t trailer[4];
  store_be32(trailer, static_cast<std::uint32_t>(adler));
  w.bytes(trailer, sizeof(trailer));
  crc = crc32(crc, trailer, 4);
  w.u32(static_cast<std::uint32_t>(crc));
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
    append_png_head(head, width, height, depth == 16 ? 16 : 8);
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
