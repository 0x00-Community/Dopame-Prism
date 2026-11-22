#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../native/third_party/stb_image_write.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::uint32_t hash(std::uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dU;
  x ^= x >> 15;
  x *= 0x846ca68bU;
  x ^= x >> 16;
  return x;
}

std::uint8_t clamp8(double v) { return static_cast<std::uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v + 0.5); }

} // namespace

int main(int argc, char **argv) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: gen-image <width> <height> <noise 0-255> <out.png|out.jpg> [quality]\n");
    return 2;
  }
  const int w = std::atoi(argv[1]);
  const int h = std::atoi(argv[2]);
  const int noise = std::atoi(argv[3]);
  const std::string out = argv[4];
  const int quality = argc > 5 ? std::atoi(argv[5]) : 90;
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    const double v = static_cast<double>(y) / h;
    for (int x = 0; x < w; ++x) {
      const double u = static_cast<double>(x) / w;
      const double ring = std::sin(std::hypot(u - 0.4, v - 0.55) * 60.0);
      const bool check = ((x >> 9) ^ (y >> 9)) & 1;
      const double n =
          noise ? (static_cast<int>(hash(static_cast<std::uint32_t>(y * w + x)) & 255) - 128) * noise / 128.0 : 0;
      std::uint8_t *p = &px[(static_cast<std::size_t>(y) * w + x) * 4];
      p[0] = clamp8(255 * u + 30 * ring + (check ? 20 : 0) + n);
      p[1] = clamp8(255 * v - 30 * ring + n);
      p[2] = clamp8(128 + 100 * std::sin(6.28 * (u + v)) + (check ? -20 : 0) + n);
      p[3] = 255;
    }
  }
  const bool jpg =
      out.size() > 4 && (out.compare(out.size() - 4, 4, ".jpg") == 0 || out.compare(out.size() - 5, 5, ".jpeg") == 0);
  const int ok = jpg ? stbi_write_jpg(out.c_str(), w, h, 4, px.data(), quality)
                     : stbi_write_png(out.c_str(), w, h, 4, px.data(), w * 4);
  if (!ok) {
    std::fprintf(stderr, "write failed: %s\n", out.c_str());
    return 1;
  }
  return 0;
}
