#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/pnm_codec.hpp"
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

Bytes random_pixels(int w, int h, int lanes, unsigned seed) {
  Bytes px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * static_cast<std::size_t>(lanes));
  std::mt19937 rng(seed);
  for (auto &b : px) {
    b = static_cast<std::uint8_t>(rng());
  }
  return px;
}

Bytes encode(const Bytes &px, int w, int h, const PnmOptions &o) {
  const std::size_t line = static_cast<std::size_t>(w) * (o.depth == 16 ? 8 : 4);
  Bytes out;
  encode_pnm(
      w, h, o,
      [&](int y, int rows, std::uint8_t *dst, std::size_t stride) {
        for (int r = 0; r < rows; ++r) {
          std::memcpy(dst + static_cast<std::size_t>(r) * stride, px.data() + static_cast<std::size_t>(y + r) * line, line);
        }
      },
      [&](const std::uint8_t *d, std::size_t n) { out.insert(out.end(), d, d + n); });
  return out;
}

Bytes text(const std::string &s) { return Bytes(s.begin(), s.end()); }

struct Decoded {
  Bytes hi;
  Bytes lo;
  bool deep = false;
  std::string error;
};

bool decode(const Bytes &file, Decoded &out) {
  int w = 0;
  int h = 0;
  if (!image_dimensions(file.data(), file.size(), w, h)) {
    out.error = "no dimensions";
    return false;
  }
  const std::size_t line = static_cast<std::size_t>(w) * 4;
  out.hi.assign(line * static_cast<std::size_t>(h), 0);
  out.lo.assign(out.hi.size(), 0);
  out.deep = false;
  auto into = [&](Bytes &dst) {
    return [&dst, line](int y, int rows, const std::uint8_t *px, std::size_t stride) {
      for (int r = 0; r < rows; ++r) {
        std::memcpy(dst.data() + static_cast<std::size_t>(y + r) * line, px + static_cast<std::size_t>(r) * stride, line);
      }
    };
  };
  const auto lo_rows = into(out.lo);
  const RowSink low = [&](int y, int rows, const std::uint8_t *px, std::size_t stride) {
    out.deep = true;
    lo_rows(y, rows, px, stride);
  };
  return decode_image(file.data(), file.size(), into(out.hi), out.error, nullptr, &low);
}

unsigned over_white(unsigned c, unsigned a, unsigned top) { return (c * a + top * (top - a) + top / 2) / top; }

unsigned luminance(unsigned r, unsigned g, unsigned b) { return (30u * r + 59u * g + 11u * b + 50u) / 100u; }

}

TEST(pnm_8_bit_binary_and_ascii_follow_their_pixel_formats) {
  const int w = 41;
  const int h = 29;
  const Bytes px = random_pixels(w, h, 4, 3);
  for (bool ascii : {false, true}) {
    Decoded out;
    const Bytes ppm = encode(px, w, h, PnmOptions{PnmKind::Ppm, ascii, 8, false});
    CHECK_EQ(+ppm[1], ascii ? '3' : '6');
    CHECK(sniff_image(ppm.data(), ppm.size()) == ImageFormat::Pnm);
    CHECK(image_mode(ppm.data(), ppm.size()) == ImageMode::Rgb);
    REQUIRE(decode(ppm, out));
    CHECK(!out.deep);
    for (std::size_t i = 0; i < px.size(); i += 4) {
      for (int c = 0; c < 3; ++c) {
        CHECK_EQ(+out.hi[i + c], static_cast<int>(over_white(px[i + c], px[i + 3], 255)));
      }
      CHECK_EQ(+out.hi[i + 3], 255);
    }
    const Bytes pgm = encode(px, w, h, PnmOptions{PnmKind::Pgm, ascii, 8, false});
    CHECK(image_mode(pgm.data(), pgm.size()) == ImageMode::Gray);
    REQUIRE(decode(pgm, out));
    for (std::size_t i = 0; i < px.size(); i += 4) {
      const unsigned y = luminance(over_white(px[i], px[i + 3], 255), over_white(px[i + 1], px[i + 3], 255),
                                   over_white(px[i + 2], px[i + 3], 255));
      CHECK(out.hi[i] == y && out.hi[i + 1] == y && out.hi[i + 2] == y && out.hi[i + 3] == 255);
    }
    const Bytes pbm = encode(px, w, h, PnmOptions{PnmKind::Pbm, ascii, 8, false});
    CHECK(image_mode(pbm.data(), pbm.size()) == ImageMode::Bitmap);
    REQUIRE(decode(pbm, out));
    for (std::size_t i = 0; i < px.size(); i += 4) {
      const unsigned y = luminance(over_white(px[i], px[i + 3], 255), over_white(px[i + 1], px[i + 3], 255),
                                   over_white(px[i + 2], px[i + 3], 255));
      CHECK_EQ(+out.hi[i], y * 2 < 255 ? 0 : 255);
    }
    if (ascii) {
      std::size_t width = 0;
      std::size_t longest = 0;
      for (std::uint8_t b : ppm) {
        width = b == '\n' ? 0 : width + 1;
        longest = std::max(longest, width);
      }
      CHECK(longest <= 70);
    }
  }
  Decoded out;
  const Bytes pam = encode(px, w, h, PnmOptions{PnmKind::Pam, false, 8, false});
  CHECK(image_mode(pam.data(), pam.size()) == ImageMode::Rgb);
  REQUIRE(decode(pam, out));
  CHECK(out.hi == px);
}

TEST(pnm_16_bit_ppm_and_pam_keep_both_bytes) {
  const int w = 19;
  const int h = 300;
  const Bytes px = random_pixels(w, h, 8, 11);
  Decoded out;
  REQUIRE(decode(encode(px, w, h, PnmOptions{PnmKind::Pam, false, 16, false}), out));
  REQUIRE(out.deep);
  for (std::size_t p = 0; p < static_cast<std::size_t>(w) * h; ++p) {
    for (int c = 0; c < 4; ++c) {
      CHECK(out.hi[p * 4 + c] == px[p * 8 + c * 2] && out.lo[p * 4 + c] == px[p * 8 + c * 2 + 1]);
    }
  }
  for (bool ascii : {false, true}) {
    const Bytes ppm = encode(px, w, h, PnmOptions{PnmKind::Ppm, ascii, 16, false});
    REQUIRE(decode(ppm, out));
    REQUIRE(out.deep);
    for (std::size_t p = 0; p < static_cast<std::size_t>(w) * h; ++p) {
      const unsigned a = (px[p * 8 + 6] << 8) | px[p * 8 + 7];
      for (int c = 0; c < 3; ++c) {
        const unsigned v = over_white((px[p * 8 + c * 2] << 8) | px[p * 8 + c * 2 + 1], a, 65535);
        CHECK(out.hi[p * 4 + c] == (v >> 8) && out.lo[p * 4 + c] == (v & 255));
      }
    }
  }
  const Bytes gray = encode(px, w, h, PnmOptions{PnmKind::Pgm, false, 16, true});
  CHECK(std::string(gray.begin(), gray.begin() + 15) == "P5\n19 300\n65535");
  REQUIRE(decode(gray, out));
  CHECK(out.deep);
}

TEST(pnm_headers_with_comments_maxvals_and_tuple_types_decode) {
  Decoded out;
  REQUIRE(decode(text("P2 # gray\n# more\n3 1 15\n0 15 # end\n 7\n"), out));
  CHECK(out.hi[0] == 0 && out.hi[4] == 255 && out.hi[8] == 119 && out.hi[11] == 255);
  REQUIRE(decode(text("P1\n4 2\n0101\n1 1 0 0\n"), out));
  CHECK(out.hi[0] == 255 && out.hi[4] == 0 && out.hi[16] == 0 && out.hi[28] == 255);
  Bytes p4 = text("P4\n10 1\n");
  p4.insert(p4.end(), {0xA0, 0x40});
  REQUIRE(decode(p4, out));
  CHECK(out.hi[0] == 0 && out.hi[4] == 255 && out.hi[8] == 0 && out.hi[36] == 0 && out.hi[32] == 255);
  Bytes p5 = text("P5 2 1 1000\n");
  p5.insert(p5.end(), {0x03, 0xE8, 0x01, 0xF4});
  REQUIRE(decode(p5, out));
  CHECK(out.deep);
  CHECK(out.hi[0] == 255 && out.lo[0] == 255);
  CHECK(out.hi[4] == 0x80 && out.lo[4] == 0x00);
  Bytes bw = text("P7\nWIDTH 2\nHEIGHT 1\nDEPTH 1\nMAXVAL 1\nTUPLTYPE BLACKANDWHITE\nENDHDR\n");
  bw.insert(bw.end(), {0, 1});
  CHECK(image_mode(bw.data(), bw.size()) == ImageMode::Bitmap);
  REQUIRE(decode(bw, out));
  CHECK(out.hi[0] == 0 && out.hi[4] == 255);
  Bytes ga = text("P7\r\nWIDTH 1\nHEIGHT 1\n# c\nDEPTH 2\nMAXVAL 255\nTUPLTYPE GRAYSCALE_ALPHA\nENDHDR\n");
  ga.insert(ga.end(), {90, 128});
  CHECK(image_mode(ga.data(), ga.size()) == ImageMode::Gray);
  REQUIRE(decode(ga, out));
  CHECK(out.hi[0] == 90 && out.hi[2] == 90 && out.hi[3] == 128);
  Bytes rgb = text("P7\nWIDTH 1\nHEIGHT 1\nDEPTH 3\nMAXVAL 255\nENDHDR\n");
  rgb.insert(rgb.end(), {1, 2, 3});
  REQUIRE(decode(rgb, out));
  CHECK(out.hi[0] == 1 && out.hi[2] == 3 && out.hi[3] == 255);
}

TEST(pnm_damaged_files_fail_with_an_error) {
  const Bytes px = random_pixels(20, 10, 4, 5);
  for (PnmKind kind : {PnmKind::Pbm, PnmKind::Pgm, PnmKind::Ppm, PnmKind::Pam}) {
    for (bool ascii : {false, true}) {
      if (kind == PnmKind::Pam && ascii) {
        continue;
      }
      Bytes file = encode(px, 20, 10, PnmOptions{kind, ascii, 8, false});
      file.resize(file.size() / 2);
      Decoded out;
      CHECK(!decode(file, out));
      CHECK(!out.error.empty());
    }
  }
  const char *const headers[] = {"P6\n0 4 255\n",
                                 "P6\n4 4 0\n",
                                 "P6\n4 4 70000\n",
                                 "P6\n4 4",
                                 "P5\n2 1 255",
                                 "P7\nWIDTH 1\nHEIGHT 1\nDEPTH 3\nMAXVAL 255\n",
                                 "P7\nWIDTH 1\nHEIGHT 1\nDEPTH 2\nMAXVAL 255\nTUPLTYPE RGB\nENDHDR\n...",
                                 "P7\nWIDTH 1\nHEIGHT 1\nDEPTH 1\nMAXVAL 255\nTUPLTYPE BLACKANDWHITE\nENDHDR\n.",
                                 "P7\nWIDTH 1\nHEIGHT 1\nDEPTH 5\nMAXVAL 255\nENDHDR\n.....",
                                 "P7\nWIDTH 1\nHEIGHT 1\nCOLOR 3\nENDHDR\n...",
                                 "P6\n99999999999 1 255\n"};
  for (const char *h : headers) {
    const Bytes file = text(h);
    int w = 0;
    int hh = 0;
    CHECK(!image_dimensions(file.data(), file.size(), w, hh));
    Decoded out;
    CHECK(!decode(file, out));
  }
  Decoded out;
  CHECK(!decode(text("P2\n2 1 255\n10 x\n"), out));
  CHECK(out.error.find("not a number") != std::string::npos);
  CHECK(!decode(text("P1\n2 1\n0 2\n"), out));
  CHECK(sniff_image(text("P8\n1 1 255\n.").data(), 10) == ImageFormat::Unknown);
  CHECK(sniff_image(text("P61 1 255\n.").data(), 10) == ImageFormat::Unknown);
  CHECK(!decode(text("P6\n20000 20000 255\n..."), out));
  CHECK(out.error.find("larger") != std::string::npos);
  CHECK(!decode(text("P6\n16384 16384 255\n..."), out));
  CHECK(out.error.find("truncated") != std::string::npos);
  bool refused = false;
  try {
    encode(px, 20, 10, PnmOptions{PnmKind::Pam, true, 8, false});
  } catch (const Error &e) {
    refused = e.code() == StatusCode::InvalidArgument;
  }
  CHECK(refused);
}

TEST(pnm_export_reopens_in_the_matching_color_mode_and_depth) {
  Env env;
  Json made = env.create(30, 20, "white");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0,
                     {{{"op", "fill.apply"},
                       {"target_id", bg},
                       {"args", {{"color", {30, 160, 220, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 12}, {"h", 20}}}}}}})
              .ok());
  const struct {
    const char *format;
    const char *mode;
    char magic;
  } cases[] = {{"ppm", "rgb", '6'}, {"pgm", "gray", '5'}, {"pbm", "bitmap", '4'}, {"pam", "rgb", '7'}};
  for (const auto &c : cases) {
    Call exported = env.call("document.export", {{"document_id", doc}, {"format", c.format}});
    REQUIRE(exported.ok());
    const Bytes file = env.download(exported.result());
    CHECK_EQ(file[1], static_cast<std::uint8_t>(c.magic));
    CHECK(exported.result()["export_report"]["preserved"].size() >= 1);
    Call opened = env.call("document.open", {{"asset_id", env.upload(file)}});
    REQUIRE(opened.ok());
    CHECK_EQ(opened.result()["color_mode"].get<std::string>(), std::string(c.mode));
    if (std::string(c.format) == "ppm" || std::string(c.format) == "pam") {
      CHECK(env.read_composite(opened.result()["document_id"]) == env.read_composite(doc));
    }
  }
  Call ascii = env.call("document.export", {{"document_id", doc}, {"format", "pgm"}, {"ascii", true}});
  REQUIRE(ascii.ok());
  CHECK_EQ(env.download(ascii.result())[1], static_cast<std::uint8_t>('2'));
  CHECK(!env.call("document.export", {{"document_id", doc}, {"format", "pam"}, {"ascii", true}}).ok());

  const std::uint64_t rev = env.snapshot(doc)["revision"];
  REQUIRE(env.commit(doc, rev, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"depth", 16}}}}}).ok());
  Call deep = env.call("document.export", {{"document_id", doc}, {"format", "ppm"}});
  REQUIRE(deep.ok());
  const Bytes deep_file = env.download(deep.result());
  CHECK(std::string(deep_file.begin(), deep_file.begin() + 15) == "P6\n30 20\n65535\n");
  Call reopened = env.call("document.open", {{"asset_id", env.upload(deep_file)}});
  REQUIRE(reopened.ok());
  const std::string back = reopened.result()["document_id"];
  CHECK_EQ(env.snapshot(back)["bit_depth"].get<int>(), 16);
  CHECK(env.read_composite(back) == env.read_composite(doc));
}
