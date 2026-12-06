#include "alloc_fault.hpp"
#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/tga_codec.hpp"
#include "editor/base/status.hpp"

#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

Bytes random_rgba(int w, int h, unsigned seed, bool runs) {
  Bytes px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  std::mt19937 rng(seed);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    const std::size_t p = runs ? (i / 4) / 5 : i / 4;
    std::mt19937 local(static_cast<unsigned>(p) * 2654435761u + seed);
    std::mt19937 &g = runs ? local : rng;
    for (int c = 0; c < 4; ++c) {
      px[i + static_cast<std::size_t>(c)] = static_cast<std::uint8_t>(g());
    }
  }
  return px;
}

Bytes encode(const Bytes &rgba, int w, int h, const TgaOptions &o) {
  Bytes out;
  encode_tga(
      w, h, o,
      [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        for (int r = 0; r < rows; ++r) {
          std::memcpy(dst + static_cast<std::size_t>(r) * stride, rgba.data() + static_cast<std::size_t>(y + r) * w * 4,
                      static_cast<std::size_t>(w) * 4);
        }
      },
      [&](const std::uint8_t *d, std::size_t n) { out.insert(out.end(), d, d + n); });
  return out;
}

bool decode(const Bytes &file, Bytes &rgba, std::string &error) {
  int w = 0;
  int h = 0;
  if (!image_dimensions(file.data(), file.size(), w, h)) {
    error = "no dimensions";
    return false;
  }
  rgba.clear();
  return decode_image(
      file.data(), file.size(),
      [&](int y, int rows, const std::uint8_t *px, std::size_t stride) {
        rgba.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        for (int r = 0; r < rows; ++r) {
          std::memcpy(rgba.data() + static_cast<std::size_t>(y + r) * w * 4, px + static_cast<std::size_t>(r) * stride,
                      static_cast<std::size_t>(w) * 4);
        }
      },
      error);
}

std::uint8_t over_white(std::uint8_t c, std::uint8_t a) {
  return static_cast<std::uint8_t>((c * a + 255u * (255u - a) + 127u) / 255u);
}

Bytes header(int type, int w, int h, int depth, int desc, int cmap_len = 0, int cmap_bits = 0, int first = 0) {
  return Bytes{0,
               static_cast<std::uint8_t>(cmap_len > 0 ? 1 : 0),
               static_cast<std::uint8_t>(type),
               static_cast<std::uint8_t>(first),
               static_cast<std::uint8_t>(first >> 8),
               static_cast<std::uint8_t>(cmap_len),
               static_cast<std::uint8_t>(cmap_len >> 8),
               static_cast<std::uint8_t>(cmap_bits),
               0,
               0,
               0,
               0,
               static_cast<std::uint8_t>(w),
               static_cast<std::uint8_t>(w >> 8),
               static_cast<std::uint8_t>(h),
               static_cast<std::uint8_t>(h >> 8),
               static_cast<std::uint8_t>(depth),
               static_cast<std::uint8_t>(desc)};
}

void footer(Bytes &file, int attribute) {
  const std::size_t ext = file.size();
  file.resize(ext + 495, 0);
  file[ext] = 495 & 255;
  file[ext + 1] = 495 >> 8;
  file[ext + 494] = static_cast<std::uint8_t>(attribute);
  const std::uint8_t tail[26] = {static_cast<std::uint8_t>(ext), static_cast<std::uint8_t>(ext >> 8),
                                 static_cast<std::uint8_t>(ext >> 16), static_cast<std::uint8_t>(ext >> 24),
                                 0, 0, 0, 0, 'T', 'R', 'U', 'E', 'V', 'I', 'S', 'I', 'O', 'N', '-', 'X', 'F', 'I', 'L',
                                 'E', '.', 0};
  file.insert(file.end(), tail, tail + 26);
}

}

TEST(tga_32_bit_round_trips_raw_and_rle_exactly) {
  for (bool rle : {false, true}) {
    for (int round = 0; round < 3; ++round) {
      const int w = round == 0 ? 1 : 131 + round * 17;
      const int h = round == 0 ? 1 : 300 - round * 40;
      const Bytes px = random_rgba(w, h, static_cast<unsigned>(round + 9), round == 2);
      const Bytes file = encode(px, w, h, TgaOptions{32, rle, false});
      CHECK(sniff_image(file.data(), file.size()) == ImageFormat::Tga);
      CHECK(image_mode(file.data(), file.size()) == ImageMode::Rgb);
      Bytes out;
      std::string error;
      REQUIRE(decode(file, out, error));
      CHECK(out == px);
      if (rle && round == 2) {
        CHECK(file.size() < static_cast<std::size_t>(w) * h * 4 / 3);
      }
    }
  }
}

TEST(tga_24_and_16_bit_and_gray_follow_their_pixel_formats) {
  const int w = 37;
  const int h = 23;
  const Bytes px = random_rgba(w, h, 5, false);
  Bytes out;
  std::string error;
  for (bool rle : {false, true}) {
    REQUIRE(decode(encode(px, w, h, TgaOptions{24, rle, false}), out, error));
    for (std::size_t i = 0; i < px.size(); i += 4) {
      for (int c = 0; c < 3; ++c) {
        CHECK_EQ(+out[i + c], +over_white(px[i + c], px[i + 3]));
      }
      CHECK_EQ(+out[i + 3], 255);
    }
    REQUIRE(decode(encode(px, w, h, TgaOptions{16, rle, false}), out, error));
    for (std::size_t i = 0; i < px.size(); i += 4) {
      for (int c = 0; c < 3; ++c) {
        const unsigned v = (px[i + c] * 31u + 127u) / 255u;
        CHECK_EQ(+out[i + c], static_cast<int>((v << 3) | (v >> 2)));
      }
      CHECK_EQ(+out[i + 3], px[i + 3] >= 128 ? 255 : 0);
    }
    const Bytes gray = encode(px, w, h, TgaOptions{24, rle, true});
    CHECK(image_mode(gray.data(), gray.size()) == ImageMode::Gray);
    REQUIRE(decode(gray, out, error));
    for (std::size_t i = 0; i < px.size(); i += 4) {
      const unsigned r = over_white(px[i], px[i + 3]);
      const unsigned g = over_white(px[i + 1], px[i + 3]);
      const unsigned b = over_white(px[i + 2], px[i + 3]);
      const int y = static_cast<int>((30u * r + 59u * g + 11u * b + 50u) / 100u);
      CHECK(out[i] == y && out[i + 1] == y && out[i + 2] == y && out[i + 3] == 255);
    }
  }
}

TEST(tga_origin_flags_color_maps_and_gray_alpha_decode) {
  Bytes top = header(2, 2, 2, 24, 0x20);
  const std::uint8_t bgr[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  top.insert(top.end(), bgr, bgr + 12);
  Bytes out;
  std::string error;
  REQUIRE(decode(top, out, error));
  CHECK(out[0] == 3 && out[1] == 2 && out[2] == 1 && out[3] == 255);
  CHECK(out[12] == 12 && out[13] == 11 && out[14] == 10);
  Bytes bottom_right = header(2, 2, 2, 24, 0x10);
  bottom_right.insert(bottom_right.end(), bgr, bgr + 12);
  REQUIRE(decode(bottom_right, out, error));
  CHECK(out[8] == 6 && out[9] == 5 && out[10] == 4);
  CHECK(out[0] == 12 && out[1] == 11 && out[2] == 10);

  Bytes mapped = header(9, 3, 1, 8, 0x20, 2, 24, 5);
  mapped.insert(mapped.end(), {10, 20, 30, 40, 50, 60});
  mapped.insert(mapped.end(), {0x81, 6, 0x00, 5});
  REQUIRE(decode(mapped, out, error));
  CHECK(out[0] == 60 && out[1] == 50 && out[2] == 40);
  CHECK(out[4] == 60 && out[8] == 30 && out[9] == 20 && out[10] == 10);

  Bytes gray_alpha = header(3, 2, 1, 16, 0x28);
  gray_alpha.insert(gray_alpha.end(), {90, 200, 17, 0});
  REQUIRE(decode(gray_alpha, out, error));
  CHECK(out[0] == 90 && out[1] == 90 && out[3] == 200);
  CHECK(out[4] == 17 && out[7] == 0);
  CHECK(image_mode(gray_alpha.data(), gray_alpha.size()) == ImageMode::Gray);
}

TEST(tga_alpha_follows_the_descriptor_and_extension_area) {
  const std::uint8_t pixel[8] = {40, 80, 120, 128, 10, 20, 30, 0};
  Bytes no_bits = header(2, 2, 1, 32, 0x20);
  no_bits.insert(no_bits.end(), pixel, pixel + 8);
  Bytes out;
  std::string error;
  REQUIRE(decode(no_bits, out, error));
  CHECK(out[3] == 255 && out[7] == 255);

  Bytes alpha = header(2, 2, 1, 32, 0x28);
  alpha.insert(alpha.end(), pixel, pixel + 8);
  Bytes attr0 = alpha;
  footer(attr0, 0);
  REQUIRE(decode(attr0, out, error));
  CHECK(out[3] == 255 && out[7] == 255);
  Bytes premultiplied = alpha;
  footer(premultiplied, 4);
  REQUIRE(decode(premultiplied, out, error));
  CHECK(out[0] == 239 && out[1] == 159 && out[2] == 80 && out[3] == 128);
  CHECK(out[7] == 0);
  footer(alpha, 3);
  REQUIRE(decode(alpha, out, error));
  CHECK(out[0] == 120 && out[3] == 128 && out[7] == 0);

  Bytes zero = header(2, 2, 1, 32, 0x28);
  zero.insert(zero.end(), {1, 2, 3, 0, 4, 5, 6, 0});
  REQUIRE(decode(zero, out, error));
  CHECK(out[2] == 1 && out[3] == 255 && out[7] == 255);
}

TEST(tga_damaged_files_fail_with_an_error) {
  const Bytes px = random_rgba(20, 10, 3, true);
  for (bool rle : {false, true}) {
    Bytes file = encode(px, 20, 10, TgaOptions{32, rle, false});
    file.resize(file.size() - 26 - 9);
    Bytes out;
    std::string error;
    CHECK(!decode(file, out, error));
    CHECK(error.find("truncated") != std::string::npos);
  }
  Bytes bad_type = header(5, 2, 2, 24, 0);
  bad_type.resize(bad_type.size() + 12, 0);
  CHECK(sniff_image(bad_type.data(), bad_type.size()) == ImageFormat::Unknown);
  Bytes interleaved = header(2, 2, 2, 24, 0x40);
  interleaved.resize(interleaved.size() + 12, 0);
  CHECK(sniff_image(interleaved.data(), interleaved.size()) == ImageFormat::Unknown);
  Bytes no_map = header(1, 2, 2, 8, 0);
  no_map.resize(no_map.size() + 4, 0);
  CHECK(sniff_image(no_map.data(), no_map.size()) == ImageFormat::Unknown);
  const char text[] = "hello, this is not an image at all";
  CHECK(sniff_image(reinterpret_cast<const std::uint8_t *>(text), sizeof(text)) == ImageFormat::Unknown);
  Bytes out;
  std::string error;
  Bytes huge = header(2, 65535, 65535, 24, 0);
  huge.resize(huge.size() + 3, 0);
  CHECK(!decode(huge, out, error));
  CHECK(error.find("larger") != std::string::npos);
  bool refused = false;
  try {
    encode(px, 20, 10, TgaOptions{8, false, false});
  } catch (const Error &e) {
    refused = e.code() == StatusCode::InvalidArgument;
  }
  CHECK(refused);
}

TEST(tga_export_reopens_and_gray_documents_stay_gray) {
  Env env;
  Json made = env.create(30, 20, "transparent");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0,
                     {{{"op", "fill.apply"},
                       {"target_id", bg},
                       {"args", {{"color", {30, 160, 220, 200}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 12}, {"h", 20}}}}}}})
              .ok());
  Call tga = env.call("document.export", {{"document_id", doc}, {"format", "tga"}, {"tga_bits", 32}, {"rle", true}});
  REQUIRE(tga.ok());
  CHECK_EQ(tga.result()["format"].get<std::string>(), std::string("tga"));
  const Bytes file = env.download(tga.result());
  CHECK_EQ(+file[2], 10);
  Call opened = env.call("document.open", {{"asset_id", env.upload(file)}});
  REQUIRE(opened.ok());
  const std::string back = opened.result()["document_id"];
  CHECK(env.read_composite(back) == env.read_composite(doc));
  CHECK_EQ(opened.result()["color_mode"].get<std::string>(), std::string("rgb"));
  CHECK(!env.call("document.export", {{"document_id", doc}, {"format", "tga"}, {"tga_bits", 8}}).ok());

  const std::uint64_t rev = env.snapshot(doc)["revision"];
  REQUIRE(env.commit(doc, rev, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"color", "gray"}}}}}).ok());
  Call gray = env.call("document.export", {{"document_id", doc}, {"format", "tga"}});
  REQUIRE(gray.ok());
  const Bytes gray_file = env.download(gray.result());
  CHECK_EQ(+gray_file[2], 3);
  CHECK_EQ(+gray_file[16], 8);
  Call gray_open = env.call("document.open", {{"asset_id", env.upload(gray_file)}});
  REQUIRE(gray_open.ok());
  CHECK_EQ(gray_open.result()["color_mode"].get<std::string>(), std::string("gray"));
}

TEST(tga_damaged_headers_fail_before_allocating_the_image) {
  for (int type : {2, 10}) {
    Bytes big = header(type, 16384, 16384, 24, 0);
    big.resize(big.size() + 300, 0);
    Bytes out;
    std::string error;
    std::size_t large = 0;
    {
      test_support::AllocCount count(std::size_t{1} << 20);
      CHECK(!decode(big, out, error));
      large = count.count();
    }
    CHECK(error.find("truncated") != std::string::npos);
    CHECK_EQ(large, std::size_t{0});
    CHECK(out.empty());
  }
}
