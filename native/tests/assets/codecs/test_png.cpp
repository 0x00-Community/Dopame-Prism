#include "harness.hpp"

#include "editor/assets/codecs/gif_codec.hpp"
#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/codecs/raster_formats.hpp"
#include "editor/assets/codecs/tiff_codec.hpp"
#include "editor/base/status.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cstring>
#include <zlib.h>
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

std::vector<std::uint8_t> rgb_tiff(bool big, unsigned bits, unsigned compression, unsigned predictor,
                                   const std::vector<std::uint8_t> &strip) {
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
  short_entry(259, compression);
  short_entry(262, 2);
  long_entry(273, data_at);
  short_entry(277, 3);
  long_entry(278, 1);
  long_entry(279, static_cast<std::uint32_t>(strip.size()));
  short_entry(317, predictor);
  u32(0);
  u16(bits);
  u16(bits);
  u16(bits);
  f.insert(f.end(), strip.begin(), strip.end());
  return f;
}

std::vector<std::uint8_t> predicted_rgb16_tiff(bool big) {
  std::vector<std::uint8_t> strip;
  for (unsigned v : {0x1000u, 0x8000u, 0xFF00u, 0x1000u, 0x1000u, 0x0200u}) {
    strip.push_back(static_cast<std::uint8_t>(big ? v >> 8 : v & 0xFF));
    strip.push_back(static_cast<std::uint8_t>(big ? v & 0xFF : v >> 8));
  }
  return rgb_tiff(big, 16, 1, 2, strip);
}

std::vector<std::uint8_t> decode_tiff_pixels(const std::vector<std::uint8_t> &file, bool &ok) {
  std::vector<std::uint8_t> rgba;
  std::string error;
  ok = decode_tiff(file.data(), file.size(),
                   [&](int, int rows, const std::uint8_t *px, std::size_t stride) {
                     for (int r = 0; r < rows; ++r) {
                       rgba.insert(rgba.end(), px + static_cast<std::size_t>(r) * stride,
                                   px + static_cast<std::size_t>(r) * stride + 8);
                     }
                   },
                   error);
  return rgba;
}

}

TEST(tiff_decodes_16_bit_horizontal_predictor_in_both_byte_orders) {
  for (bool big : {true, false}) {
    bool ok = false;
    const std::vector<std::uint8_t> rgba = decode_tiff_pixels(predicted_rgb16_tiff(big), ok);
    CHECK(ok);
    const std::vector<std::uint8_t> want = {0x10, 0x80, 0xFF, 255, 0x20, 0x90, 0x01, 255};
    CHECK(rgba == want);
  }
}

TEST(tiff_decodes_packbits_and_deflate_strips_and_rejects_short_ones) {
  const std::vector<std::uint8_t> want = {10, 20, 30, 255, 40, 50, 60, 255};
  bool ok = false;
  CHECK(decode_tiff_pixels(rgb_tiff(false, 8, 32773, 1, {5, 10, 20, 30, 40, 50, 60}), ok) == want);
  CHECK(ok);
  const std::vector<std::uint8_t> repeat = {7, 7, 7, 255, 7, 7, 7, 255};
  CHECK(decode_tiff_pixels(rgb_tiff(true, 8, 32773, 1, {0xFB, 7}), ok) == repeat);
  CHECK(ok);
  decode_tiff_pixels(rgb_tiff(false, 8, 32773, 1, {5, 10, 20, 30}), ok);
  CHECK(!ok);
  const std::uint8_t raw[6] = {10, 20, 30, 40, 50, 60};
  uLongf zlen = compressBound(6);
  std::vector<std::uint8_t> z(zlen);
  REQUIRE(compress(z.data(), &zlen, raw, 6) == Z_OK);
  z.resize(zlen);
  CHECK(decode_tiff_pixels(rgb_tiff(false, 8, 8, 1, z), ok) == want);
  CHECK(ok);
  z.resize(z.size() - 6);
  decode_tiff_pixels(rgb_tiff(false, 8, 8, 1, z), ok);
  CHECK(!ok);
}

TEST(jpeg_xmp_is_found_after_fill_bytes) {
  static const char kTag[29] = "http://ns.adobe.com/xap/1.0/";
  std::vector<std::uint8_t> jpeg = {0xFF, 0xD8, 0xFF, 0xFF, 0xE1};
  const std::string xmp = "<x:xmpmeta/>";
  const std::size_t len = 2 + sizeof(kTag) + xmp.size();
  jpeg.push_back(static_cast<std::uint8_t>(len >> 8));
  jpeg.push_back(static_cast<std::uint8_t>(len));
  jpeg.insert(jpeg.end(), kTag, kTag + sizeof(kTag));
  jpeg.insert(jpeg.end(), xmp.begin(), xmp.end());
  jpeg.insert(jpeg.end(), {0xFF, 0xD9});
  CHECK_EQ(embedded_xmp(jpeg.data(), jpeg.size()), xmp);
}

TEST(jpeg_metadata_insert_tolerates_an_app0_longer_than_the_file) {
  const ByteBuffer jpeg = {0xFF, 0xD8, 0xFF, 0xE0, 0xFF, 0xF0, 0x00};
  const std::vector<std::uint8_t> icc(40, 7);
  const ByteBuffer out = jpeg_with_icc(jpeg, icc);
  CHECK_EQ(out.size(), jpeg.size() + 4 + 12 + 2 + icc.size());
  CHECK(std::equal(jpeg.begin(), jpeg.end(), out.begin()));
  const ByteBuffer with_xmp = jpeg_with_xmp(jpeg, "<x/>");
  CHECK_EQ(with_xmp.size(), jpeg.size() + 4 + 29 + 4);
}

namespace {

template <typename Fn> std::string status_of(Fn &&fn) {
  try {
    fn();
  } catch (const Error &e) {
    return status_name(e.code());
  }
  return "OK";
}

}

TEST(raster_encoders_refuse_sizes_their_32_bit_fields_cannot_hold) {
  CHECK_EQ(status_of([] { encode_tiff_rgba(70000, 70000, nullptr, {}); }), std::string("OUT_OF_BUDGET"));
  CHECK_EQ(status_of([] { encode_bmp_rgb(1 << 20, 4096, nullptr); }), std::string("OUT_OF_BUDGET"));
  const std::vector<std::array<std::uint8_t, 3>> palette(4);
  const std::vector<std::uint8_t> indices(4, 0);
  CHECK_EQ(status_of([&] { encode_gif(70000, 1, palette, indices.data(), -1); }), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(status_of([&] { encode_gif(2, 2, palette, indices.data(), 256); }), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(status_of([&] { encode_gif(2, 2, palette, indices.data(), 3); }), std::string("OK"));
}

TEST(png_decode_refuses_a_header_larger_than_the_pixel_limit) {
  std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
  const std::uint32_t side = 100000;
  for (int i = 0; i < 2; ++i) {
    png.push_back(static_cast<std::uint8_t>(side >> 24));
    png.push_back(static_cast<std::uint8_t>(side >> 16));
    png.push_back(static_cast<std::uint8_t>(side >> 8));
    png.push_back(static_cast<std::uint8_t>(side));
  }
  png.insert(png.end(), {8, 6, 0, 0, 0, 0, 0, 0, 0});
  png.insert(png.end(), {0, 0, 0, 2, 'I', 'D', 'A', 'T', 0x78, 0x9c, 0, 0, 0, 0});
  png.insert(png.end(), {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82});
  Image image;
  std::string error;
  CHECK(!decode_png(png.data(), png.size(), image, error));
  CHECK(error.find("larger") != std::string::npos);
  CHECK(image.rgba.empty());
  CHECK(!decode_image(png.data(), png.size(), [](int, int, const std::uint8_t *, std::size_t) {}, error));
  CHECK(error.find("larger") != std::string::npos);
}

TEST(jpeg_icc_insert_says_whether_the_profile_fit) {
  const ByteBuffer jpeg = {0xFF, 0xD8, 0xFF, 0xD9};
  bool embedded = false;
  const ByteBuffer small = jpeg_with_icc(jpeg, std::vector<std::uint8_t>(1000, 3), &embedded);
  CHECK(embedded);
  CHECK(small.size() > jpeg.size());
  const ByteBuffer big = jpeg_with_icc(jpeg, std::vector<std::uint8_t>(std::size_t{255} * 65519 + 1, 3), &embedded);
  CHECK(!embedded);
  CHECK(big == jpeg);
  jpeg_with_icc(jpeg, {}, &embedded);
  CHECK(!embedded);
}
