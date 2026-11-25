#include "editor/raster_formats.hpp"

#include "editor/endian.hpp"
#include "editor/status.hpp"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>

namespace editor {

namespace {

struct Entry {
  std::uint16_t tag;
  std::uint16_t type;
  std::uint32_t count;
  std::uint32_t value;
};

}

std::vector<std::uint8_t> encode_tiff_rgba(int width, int height, const std::uint8_t *rgba, const std::vector<std::uint8_t> &icc,
                                           const std::string &xmp) {
  const std::uint64_t pixel_bytes = static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4u;
  if (width <= 0 || height <= 0 || pixel_bytes + icc.size() + xmp.size() + 1024 > UINT32_MAX) {
    fail(StatusCode::OutOfBudget, "TIFF export is larger than 4 GiB");
  }
  const std::uint32_t bytes = static_cast<std::uint32_t>(pixel_bytes);
  std::vector<std::uint8_t> o;
  o.reserve(bytes + 512 + icc.size());
  ByteWriter w(o, Endian::Little);
  w.u8('I');
  w.u8('I');
  w.u16(42);
  w.u32(0);
  const std::uint32_t pixels_at = static_cast<std::uint32_t>(o.size());
  w.bytes(rgba, bytes);
  w.zeros(o.size() % 2);
  const std::uint32_t bits_at = static_cast<std::uint32_t>(o.size());
  for (int i = 0; i < 4; ++i) {
    w.u16(8);
  }
  const std::uint32_t res_at = static_cast<std::uint32_t>(o.size());
  w.u32(72);
  w.u32(1);
  std::uint32_t icc_at = 0;
  if (!icc.empty()) {
    icc_at = static_cast<std::uint32_t>(o.size());
    w.bytes(icc.data(), icc.size());
    w.zeros(o.size() % 2);
  }
  std::uint32_t xmp_at = 0;
  if (xmp.size() > 4) {
    xmp_at = static_cast<std::uint32_t>(o.size());
    w.raw(xmp);
    w.zeros(o.size() % 2);
  }
  std::vector<Entry> tags = {
      {256, 4, 1, static_cast<std::uint32_t>(width)},
      {257, 4, 1, static_cast<std::uint32_t>(height)},
      {258, 3, 4, bits_at},
      {259, 3, 1, 1},
      {262, 3, 1, 2},
      {273, 4, 1, pixels_at},
      {277, 3, 1, 4},
      {278, 4, 1, static_cast<std::uint32_t>(height)},
      {279, 4, 1, bytes},
      {282, 5, 1, res_at},
      {283, 5, 1, res_at},
      {284, 3, 1, 1},
      {296, 3, 1, 2},
      {338, 3, 1, 2},
  };
  if (xmp_at != 0) {
    tags.push_back({700, 1, static_cast<std::uint32_t>(xmp.size()), xmp_at});
  }
  if (!icc.empty()) {
    tags.push_back({34675, 7, static_cast<std::uint32_t>(icc.size()), icc_at});
  }
  const std::uint32_t ifd_at = static_cast<std::uint32_t>(o.size());
  patch32(o, 4, ifd_at, Endian::Little);
  w.u16(static_cast<std::uint16_t>(tags.size()));
  for (const Entry &e : tags) {
    w.u16(e.tag);
    w.u16(e.type);
    w.u32(e.count);
    if (e.type == 3 && e.count == 1) {
      w.u16(static_cast<std::uint16_t>(e.value));
      w.u16(0);
    } else {
      w.u32(e.value);
    }
  }
  w.u32(0);
  return o;
}

std::vector<std::uint8_t> encode_bmp_rgb(int width, int height, const std::uint8_t *rgba) {
  const std::uint64_t row64 = (static_cast<std::uint64_t>(width) * 3u + 3u) & ~std::uint64_t{3};
  if (width <= 0 || height <= 0 || row64 * static_cast<std::uint64_t>(height) + 54 > UINT32_MAX) {
    fail(StatusCode::OutOfBudget, "BMP export is larger than 4 GiB");
  }
  const std::uint32_t row = static_cast<std::uint32_t>(row64);
  const std::uint32_t data = row * static_cast<std::uint32_t>(height);
  std::vector<std::uint8_t> o;
  o.reserve(54 + data);
  ByteWriter w(o, Endian::Little);
  w.u8('B');
  w.u8('M');
  w.u32(54 + data);
  w.u32(0);
  w.u32(54);
  w.u32(40);
  w.u32(static_cast<std::uint32_t>(width));
  w.u32(static_cast<std::uint32_t>(height));
  w.u16(1);
  w.u16(24);
  w.u32(0);
  w.u32(data);
  w.u32(2835);
  w.u32(2835);
  w.u32(0);
  w.u32(0);
  std::vector<std::uint8_t> line(row, 0);
  for (int y = height - 1; y >= 0; --y) {
    const std::uint8_t *src = rgba + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
    for (int x = 0; x < width; ++x) {
      const unsigned a = src[x * 4 + 3];
      for (int c = 0; c < 3; ++c) {
        line[static_cast<std::size_t>(x) * 3 + static_cast<std::size_t>(2 - c)] =
            static_cast<std::uint8_t>((src[x * 4 + c] * a + 255u * (255u - a) + 127u) / 255u);
      }
    }
    w.bytes(line.data(), line.size());
  }
  return o;
}

}
