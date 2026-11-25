#include "harness.hpp"

#include "editor/png_codec.hpp"
#include "editor/tiff_codec.hpp"
#include "editor/thread_pool.hpp"

#include <cstring>
#include <random>

inline std::vector<std::uint8_t> to_vector(const editor::ByteBuffer &b) {
  return std::vector<std::uint8_t>(b.begin(), b.end());
}

using namespace editor;

TEST(png_roundtrip_random_rgba) {
  ThreadPool pool(4);
  for (int round = 0; round < 4; ++round) {
    int w = round == 0 ? 1 : (round == 3 ? 1024 : 300 + round * 77);
    int h = round == 0 ? 1 : (round == 3 ? 700 : 200 + round * 31);
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4);
    std::mt19937 rng(static_cast<unsigned>(round + 3));
    for (std::size_t i = 0; i < pixels.size(); ++i) {
      pixels[i] = round == 2 ? static_cast<std::uint8_t>((i / 4) % 7 * 30) : static_cast<std::uint8_t>(rng());
    }
    std::vector<std::uint8_t> png = to_vector(encode_png(pixels.data(), w, h, static_cast<std::size_t>(w) * 4, &pool));
    REQUIRE(png_signature(png.data(), png.size()));
    int dw = 0;
    int dh = 0;
    CHECK(png_dimensions(png.data(), png.size(), dw, dh));
    CHECK_EQ(dw, w);
    CHECK_EQ(dh, h);
    Image image;
    std::string error;
    REQUIRE(decode_png(png.data(), png.size(), image, error));
    CHECK_EQ(image.width, w);
    CHECK_EQ(image.height, h);
    CHECK(image.rgba == pixels);
    std::vector<std::uint8_t> reference =
        to_vector(encode_png_stb(pixels.data(), w, h, static_cast<std::size_t>(w) * 4));
    Image ref_image;
    REQUIRE(decode_png(reference.data(), reference.size(), ref_image, error));
    CHECK(ref_image.rgba == pixels);
  }
}

TEST(png_rejects_garbage) {
  std::vector<std::uint8_t> junk = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  Image image;
  std::string error;
  CHECK(!decode_png(junk.data(), junk.size(), image, error));
  CHECK(!error.empty());
  std::vector<std::uint8_t> truncated = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0};
  CHECK(!decode_png(truncated.data(), truncated.size(), image, error));
}

TEST(png_banded_encoder_matches_pixels_across_bands) {
  ThreadPool pool(4);
  const int w = 300;
  const int h = 700;
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(w) * h * 4);
  std::mt19937 rng(17);
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    pixels[i] = (i / 4) % 3 == 0 ? static_cast<std::uint8_t>(rng()) : static_cast<std::uint8_t>((i / 4) % 251);
  }
  int bands = 0;
  std::vector<std::uint8_t> file;
  bool ok = encode_png_bands(
      w, h,
      [&](int y, int rows, std::uint8_t *rgba, std::size_t stride) {
        ++bands;
        for (int r = 0; r < rows; ++r) {
          std::memcpy(rgba + static_cast<std::size_t>(r) * stride,
                      pixels.data() + static_cast<std::size_t>(y + r) * w * 4, static_cast<std::size_t>(w) * 4);
        }
      },
      [&](const std::uint8_t *data, std::size_t size) { file.insert(file.end(), data, data + size); }, &pool,
      kPngDefaultLevel, 64 * 1024);
  REQUIRE(ok);
  CHECK(bands > 4);
  Image image;
  std::string error;
  REQUIRE(decode_png(file.data(), file.size(), image, error));
  CHECK(image.rgba == pixels);
  int sw = 0;
  int sh = 0;
  int comp = 0;
  CHECK(png_dimensions(file.data(), file.size(), sw, sh));
  (void)comp;
  CHECK_EQ(sw, w);
}

namespace {

std::vector<std::uint8_t> predicted_rgb16_tiff(bool big) {
  std::vector<std::uint8_t> f;
  auto u16 = [&](unsigned v) {
    const std::uint8_t hi = static_cast<std::uint8_t>(v >> 8);
    const std::uint8_t lo = static_cast<std::uint8_t>(v);
    f.push_back(big ? hi : lo);
    f.push_back(big ? lo : hi);
  };
  auto u32 = [&](std::uint32_t v) {
    u16(big ? v >> 16 : v & 0xFFFF);
    u16(big ? v & 0xFFFF : v >> 16);
  };
  f.push_back(big ? 'M' : 'I');
  f.push_back(big ? 'M' : 'I');
  u16(42);
  u32(8);
  const std::uint32_t entries = 10;
  const std::uint32_t bits_at = 8 + 2 + entries * 12 + 4;
  const std::uint32_t data_at = bits_at + 6;
  u16(entries);
  auto short_entry = [&](unsigned tag, unsigned v) {
    u16(tag);
    u16(3);
    u32(1);
    u16(v);
    u16(0);
  };
  auto long_entry = [&](unsigned tag, std::uint32_t v) {
    u16(tag);
    u16(4);
    u32(1);
    u32(v);
  };
  short_entry(256, 2);
  short_entry(257, 1);
  u16(258);
  u16(3);
  u32(3);
  u32(bits_at);
  short_entry(259, 1);
  short_entry(262, 2);
  long_entry(273, data_at);
  short_entry(277, 3);
  long_entry(278, 1);
  long_entry(279, 12);
  short_entry(317, 2);
  u32(0);
  u16(16);
  u16(16);
  u16(16);
  for (unsigned v : {0x1000u, 0x8000u, 0xFF00u, 0x1000u, 0x1000u, 0x0200u}) {
    u16(v);
  }
  return f;
}

}

TEST(tiff_decodes_16_bit_horizontal_predictor_in_both_byte_orders) {
  for (bool big : {true, false}) {
    const std::vector<std::uint8_t> file = predicted_rgb16_tiff(big);
    std::vector<std::uint8_t> rgba;
    std::string error;
    REQUIRE(decode_tiff(file.data(), file.size(),
                        [&](int, int rows, const std::uint8_t *px, std::size_t stride) {
                          for (int r = 0; r < rows; ++r) {
                            rgba.insert(rgba.end(), px + static_cast<std::size_t>(r) * stride,
                                        px + static_cast<std::size_t>(r) * stride + 8);
                          }
                        },
                        error));
    const std::vector<std::uint8_t> want = {0x10, 0x80, 0xFF, 255, 0x20, 0x90, 0x01, 255};
    CHECK(rgba == want);
  }
}
