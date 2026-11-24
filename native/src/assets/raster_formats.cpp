#include "editor/raster_formats.hpp"

#include <algorithm>
#include <cstring>

namespace editor {

namespace {

void put16(std::vector<std::uint8_t> &o, std::uint16_t v) {
  o.push_back(static_cast<std::uint8_t>(v & 0xFF));
  o.push_back(static_cast<std::uint8_t>(v >> 8));
}

void put32(std::vector<std::uint8_t> &o, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    o.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
  }
}

void set32(std::vector<std::uint8_t> &o, std::size_t at, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) {
    o[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF);
  }
}

struct Entry {
  std::uint16_t tag;
  std::uint16_t type;
  std::uint32_t count;
  std::uint32_t value;
};

}

std::vector<std::uint8_t> encode_tiff_rgba(int width, int height, const std::uint8_t *rgba, const std::vector<std::uint8_t> &icc,
                                           const std::string &xmp) {
  const std::uint32_t bytes = static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height) * 4u;
  std::vector<std::uint8_t> o;
  o.reserve(bytes + 512 + icc.size());
  o.push_back('I');
  o.push_back('I');
  put16(o, 42);
  put32(o, 0);
  const std::uint32_t pixels_at = static_cast<std::uint32_t>(o.size());
  o.insert(o.end(), rgba, rgba + bytes);
  if (o.size() % 2) {
    o.push_back(0);
  }
  const std::uint32_t bits_at = static_cast<std::uint32_t>(o.size());
  for (int i = 0; i < 4; ++i) {
    put16(o, 8);
  }
  const std::uint32_t res_at = static_cast<std::uint32_t>(o.size());
  put32(o, 72);
  put32(o, 1);
  std::uint32_t icc_at = 0;
  if (!icc.empty()) {
    icc_at = static_cast<std::uint32_t>(o.size());
    o.insert(o.end(), icc.begin(), icc.end());
    if (o.size() % 2) {
      o.push_back(0);
    }
  }
  std::uint32_t xmp_at = 0;
  if (xmp.size() > 4) {
    xmp_at = static_cast<std::uint32_t>(o.size());
    o.insert(o.end(), xmp.begin(), xmp.end());
    if (o.size() % 2) {
      o.push_back(0);
    }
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
  set32(o, 4, ifd_at);
  put16(o, static_cast<std::uint16_t>(tags.size()));
  for (const Entry &e : tags) {
    put16(o, e.tag);
    put16(o, e.type);
    put32(o, e.count);
    if (e.type == 3 && e.count == 1) {
      put16(o, static_cast<std::uint16_t>(e.value));
      put16(o, 0);
    } else {
      put32(o, e.value);
    }
  }
  put32(o, 0);
  return o;
}

std::vector<std::uint8_t> encode_bmp_rgb(int width, int height, const std::uint8_t *rgba) {
  const std::uint32_t row = (static_cast<std::uint32_t>(width) * 3u + 3u) & ~3u;
  const std::uint32_t data = row * static_cast<std::uint32_t>(height);
  std::vector<std::uint8_t> o;
  o.reserve(54 + data);
  o.push_back('B');
  o.push_back('M');
  put32(o, 54 + data);
  put32(o, 0);
  put32(o, 54);
  put32(o, 40);
  put32(o, static_cast<std::uint32_t>(width));
  put32(o, static_cast<std::uint32_t>(height));
  put16(o, 1);
  put16(o, 24);
  put32(o, 0);
  put32(o, data);
  put32(o, 2835);
  put32(o, 2835);
  put32(o, 0);
  put32(o, 0);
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
    o.insert(o.end(), line.begin(), line.end());
  }
  return o;
}

}
