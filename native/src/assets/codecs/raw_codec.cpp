#include "editor/assets/codecs/raw_codec.hpp"

#include "editor/base/status.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace editor {

namespace {

constexpr std::size_t kBandBytes = std::size_t{8} << 20;

std::size_t sample_bytes(const RawLayout &l) { return l.depth == 16 ? 2 : 1; }

bool layout_ok(const RawLayout &l, std::string &error) {
  if (l.width < 1 || l.height < 1 || l.width > kRawMaxSide || l.height > kRawMaxSide) {
    error = "Photoshop Raw width and height must be 1.." + std::to_string(kRawMaxSide);
    return false;
  }
  if (l.channels < 1 || l.channels > kRawMaxChannels) {
    error = "Photoshop Raw channel count must be 1.." + std::to_string(kRawMaxChannels);
    return false;
  }
  if (l.depth != 8 && l.depth != 16) {
    error = "Photoshop Raw depth must be 8 or 16 bits";
    return false;
  }
  if (l.header > kRawMaxHeader) {
    error = "Photoshop Raw header is larger than " + std::to_string(kRawMaxHeader) + " bytes";
    return false;
  }
  return true;
}

void copy_sample(const std::uint8_t *src, std::uint8_t *dst, std::size_t bytes, bool swap) {
  if (bytes == 2 && swap) {
    dst[0] = src[1];
    dst[1] = src[0];
  } else {
    std::memcpy(dst, src, bytes);
  }
}

}

std::uint64_t raw_data_bytes(const RawLayout &l) {
  return static_cast<std::uint64_t>(l.width) * static_cast<std::uint64_t>(l.height) *
         static_cast<std::uint64_t>(l.channels) * sample_bytes(l);
}

int raw_band_rows(const RawLayout &l) {
  const std::size_t row = static_cast<std::size_t>(l.width) * static_cast<std::size_t>(l.channels) * sample_bytes(l);
  return static_cast<int>(std::clamp<std::size_t>(kBandBytes / std::max<std::size_t>(row, 1), 1, 256));
}

bool check_raw_layout(const RawLayout &l, std::uint64_t file_size, std::string &error) {
  if (!layout_ok(l, error)) {
    return false;
  }
  const std::uint64_t need = l.header + raw_data_bytes(l);
  if (need > file_size) {
    error = "Photoshop Raw layout needs " + std::to_string(need) + " bytes (" + std::to_string(l.header) +
            " header + " + std::to_string(l.width) + " x " + std::to_string(l.height) + " x " +
            std::to_string(l.channels) + " channels x " + std::to_string(sample_bytes(l)) + " bytes) but the file has " +
            std::to_string(file_size);
    return false;
  }
  return true;
}

bool decode_raw(const std::uint8_t *data, std::size_t size, const RawLayout &l, const RawPlaneSink &sink,
                std::string &error) {
  if (!check_raw_layout(l, size, error)) {
    return false;
  }
  const std::size_t b = sample_bytes(l);
  const std::size_t w = static_cast<std::size_t>(l.width);
  const std::size_t c = static_cast<std::size_t>(l.channels);
  const std::size_t plane = w * static_cast<std::size_t>(l.height) * b;
  const bool swap = l.little_endian && b == 2;
  const std::uint8_t *base = data + l.header;
  const int band = std::min(raw_band_rows(l), l.height);
  std::vector<std::uint8_t> out(c * static_cast<std::size_t>(band) * w * b);
  for (int y = 0; y < l.height; y += band) {
    const int rows = std::min(band, l.height - y);
    const std::size_t slice = static_cast<std::size_t>(rows) * w * b;
    for (std::size_t ch = 0; ch < c; ++ch) {
      std::uint8_t *dst = out.data() + ch * slice;
      if (!l.interleaved) {
        const std::uint8_t *src = base + ch * plane + static_cast<std::size_t>(y) * w * b;
        if (!swap) {
          std::memcpy(dst, src, slice);
          continue;
        }
        for (std::size_t i = 0; i < slice; i += 2) {
          copy_sample(src + i, dst + i, 2, true);
        }
        continue;
      }
      const std::uint8_t *src = base + static_cast<std::size_t>(y) * w * c * b + ch * b;
      for (std::size_t i = 0; i < static_cast<std::size_t>(rows) * w; ++i) {
        copy_sample(src + i * c * b, dst + i * b, b, swap);
      }
    }
    sink(y, rows, out.data());
  }
  return true;
}

void encode_raw(const RawLayout &l, const RawPlaneSource &source, const RawWriter &write) {
  std::string error;
  if (!layout_ok(l, error)) {
    fail(StatusCode::InvalidArgument, error);
  }
  const std::size_t b = sample_bytes(l);
  const std::size_t w = static_cast<std::size_t>(l.width);
  const std::size_t c = static_cast<std::size_t>(l.channels);
  const bool swap = l.little_endian && b == 2;
  std::vector<std::uint8_t> zeros(static_cast<std::size_t>(std::min<std::uint64_t>(l.header, 1u << 16)), 0);
  for (std::uint64_t at = 0; at < l.header;) {
    const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(l.header - at, zeros.size()));
    write(at, zeros.data(), n);
    at += n;
  }
  const std::uint64_t plane = static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(l.height) * b;
  const int band = std::min(raw_band_rows(l), l.height);
  std::vector<std::uint8_t> planes(c * static_cast<std::size_t>(band) * w * b);
  std::vector<std::uint8_t> out(planes.size());
  for (int y = 0; y < l.height; y += band) {
    const int rows = std::min(band, l.height - y);
    const std::size_t pixels = static_cast<std::size_t>(rows) * w;
    const std::size_t slice = pixels * b;
    const std::uint64_t row_at = static_cast<std::uint64_t>(y) * w * b;
    source(y, rows, planes.data());
    if (!l.interleaved) {
      for (std::size_t ch = 0; ch < c; ++ch) {
        const std::uint8_t *src = planes.data() + ch * slice;
        for (std::size_t i = 0; i < slice; i += b) {
          copy_sample(src + i, out.data() + i, b, swap);
        }
        write(l.header + ch * plane + row_at, out.data(), slice);
      }
      continue;
    }
    for (std::size_t i = 0; i < pixels; ++i) {
      for (std::size_t ch = 0; ch < c; ++ch) {
        copy_sample(planes.data() + ch * slice + i * b, out.data() + (i * c + ch) * b, b, swap);
      }
    }
    write(l.header + row_at * c, out.data(), slice * c);
  }
}

}
