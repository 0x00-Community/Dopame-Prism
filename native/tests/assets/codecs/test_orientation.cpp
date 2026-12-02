#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/codecs/tiff_codec.hpp"

#include <array>
#include <cstdlib>

using namespace service_env;

namespace {

constexpr int kCell = 8;
constexpr int kCols = 3;
constexpr int kRows = 2;
constexpr int kW = kCols * kCell;
constexpr int kH = kRows * kCell;

const std::array<std::array<std::uint8_t, 3>, 6> kColors = {{
    {{230, 20, 20}},
    {{20, 230, 20}},
    {{20, 20, 230}},
    {{230, 230, 20}},
    {{20, 230, 230}},
    {{230, 20, 230}},
}};

std::vector<std::uint8_t> exif_app1(int orientation, bool big) {
  std::vector<std::uint8_t> tiff;
  auto u16 = [&](unsigned v) {
    const std::uint8_t hi = static_cast<std::uint8_t>(v >> 8);
    const std::uint8_t lo = static_cast<std::uint8_t>(v);
    tiff.push_back(big ? hi : lo);
    tiff.push_back(big ? lo : hi);
  };
  auto u32 = [&](std::uint32_t v) {
    u16(big ? v >> 16 : v & 0xFFFF);
    u16(big ? v & 0xFFFF : v >> 16);
  };
  tiff.push_back(big ? 'M' : 'I');
  tiff.push_back(big ? 'M' : 'I');
  u16(42);
  u32(8);
  u16(1);
  u16(0x0112);
  u16(3);
  u32(1);
  u16(static_cast<unsigned>(orientation));
  u16(0);
  u32(0);
  std::vector<std::uint8_t> seg{0xFF, 0xE1};
  const std::size_t len = 2 + 6 + tiff.size();
  seg.push_back(static_cast<std::uint8_t>(len >> 8));
  seg.push_back(static_cast<std::uint8_t>(len));
  for (char ch : {'E', 'x', 'i', 'f', '\0', '\0'}) {
    seg.push_back(static_cast<std::uint8_t>(ch));
  }
  seg.insert(seg.end(), tiff.begin(), tiff.end());
  return seg;
}

std::vector<std::uint8_t> oriented_jpeg(int orientation) {
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(kW) * kH * 4);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const auto &c = kColors[static_cast<std::size_t>((y / kCell) * kCols + x / kCell)];
      std::uint8_t *p = &rgba[(static_cast<std::size_t>(y) * kW + x) * 4];
      p[0] = c[0];
      p[1] = c[1];
      p[2] = c[2];
      p[3] = 255;
    }
  }
  ByteBuffer jpeg = encode_jpeg(rgba.data(), kW, kH, static_cast<std::size_t>(kW) * 4, 100);
  std::vector<std::uint8_t> out(jpeg.begin(), jpeg.begin() + 2);
  const std::vector<std::uint8_t> app1 = exif_app1(orientation, orientation % 2 == 0);
  out.insert(out.end(), app1.begin(), app1.end());
  out.insert(out.end(), jpeg.begin() + 2, jpeg.end());
  return out;
}

void stored_of(int orientation, int ox, int oy, int &sx, int &sy) {
  switch (orientation) {
  case 2:
    sx = kW - 1 - ox;
    sy = oy;
    break;
  case 3:
    sx = kW - 1 - ox;
    sy = kH - 1 - oy;
    break;
  case 4:
    sx = ox;
    sy = kH - 1 - oy;
    break;
  case 5:
    sx = oy;
    sy = ox;
    break;
  case 6:
    sx = oy;
    sy = kH - 1 - ox;
    break;
  case 7:
    sx = kW - 1 - oy;
    sy = kH - 1 - ox;
    break;
  case 8:
    sx = kW - 1 - oy;
    sy = ox;
    break;
  default:
    sx = ox;
    sy = oy;
    break;
  }
}

int check_upright(int orientation, const std::vector<std::uint8_t> &px, int width, int left, int top) {
  const bool swap = orientation >= 5;
  const int ow = swap ? kH : kW;
  const int oh = swap ? kW : kH;
  int bad = 0;
  for (int oy = 1; oy < oh; oy += kCell / 2) {
    for (int ox = 1; ox < ow; ox += kCell / 2) {
      int sx = 0;
      int sy = 0;
      stored_of(orientation, ox, oy, sx, sy);
      if (sx % kCell == 0 || sx % kCell == kCell - 1 || sy % kCell == 0 || sy % kCell == kCell - 1) {
        continue;
      }
      const auto &want = kColors[static_cast<std::size_t>((sy / kCell) * kCols + sx / kCell)];
      const std::uint8_t *p = &px[(static_cast<std::size_t>(top + oy) * static_cast<std::size_t>(width) +
                                   static_cast<std::size_t>(left + ox)) *
                                  4];
      for (int c = 0; c < 3; ++c) {
        if (std::abs(p[c] - want[static_cast<std::size_t>(c)]) > 24) {
          ++bad;
          break;
        }
      }
    }
  }
  return bad;
}

std::string put_asset(Env &env, const std::string &name, const std::vector<std::uint8_t> &file) {
  Call begun = env.call("asset.begin", {{"name", name}, {"size", file.size()}});
  const std::string asset = begun.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", asset}, {"offset", 0}}, file);
  env.call("asset.commit", {{"asset_id", asset}});
  return asset;
}

}

TEST(exif_orientation_is_read_from_jpeg_app1_and_tiff_ifd0) {
  for (int o = 1; o <= 8; ++o) {
    const std::vector<std::uint8_t> jpeg = oriented_jpeg(o);
    CHECK_EQ(image_orientation(jpeg.data(), jpeg.size()), o);
    int w = 0;
    int h = 0;
    REQUIRE(oriented_dimensions(jpeg.data(), jpeg.size(), w, h));
    CHECK_EQ(w, o >= 5 ? kH : kW);
    CHECK_EQ(h, o >= 5 ? kW : kH);
    const std::vector<std::uint8_t> app1 = exif_app1(o, o > 4);
    const std::vector<std::uint8_t> tiff(app1.begin() + 10, app1.end());
    CHECK_EQ(tiff_orientation(tiff.data(), tiff.size()), o);
  }
  const std::vector<std::uint8_t> odd = exif_app1(9, false);
  const std::vector<std::uint8_t> tiff(odd.begin() + 10, odd.end());
  CHECK_EQ(tiff_orientation(tiff.data(), tiff.size()), 1);
  const std::vector<std::uint8_t> gray(64, 200);
  const ByteBuffer plain = encode_jpeg(gray.data(), 4, 4, 16, 90);
  CHECK_EQ(image_orientation(plain.data(), plain.size()), 1);
}

TEST(open_and_place_apply_all_eight_exif_orientations) {
  Env env;
  for (int o = 1; o <= 8; ++o) {
    const std::vector<std::uint8_t> jpeg = oriented_jpeg(o);
    const int ow = o >= 5 ? kH : kW;
    const int oh = o >= 5 ? kW : kH;
    Call opened = env.call("document.open", {{"asset_id", put_asset(env, "o.jpg", jpeg)}});
    REQUIRE(opened.ok());
    CHECK_EQ(opened.result()["width"].get<int>(), ow);
    CHECK_EQ(opened.result()["height"].get<int>(), oh);
    const std::string doc = opened.result()["document_id"];
    const std::string layer = opened.result()["nodes"][0]["id"];
    const std::vector<std::uint8_t> px = env.read_layer(doc, layer);
    REQUIRE(px.size() == static_cast<std::size_t>(ow) * oh * 4);
    CHECK_EQ(check_upright(o, px, ow, 0, 0), 0);

    const int cw = 40;
    const int ch = 40;
    Json canvas = env.create(cw, ch, "transparent");
    const std::string target = canvas["document_id"];
    Call placed = env.commit(target, canvas["revision"].get<std::uint64_t>(),
                             {{{"op", "image.place"}, {"args", {{"x", 5}, {"y", 3}, {"binary_index", 0}}}}},
                             Json::object(), jpeg);
    REQUIRE(placed.ok());
    const Json snap = env.snapshot(target);
    const std::string placed_id = snap["nodes"][snap["nodes"].size() - 1]["id"];
    const std::vector<std::uint8_t> layer_px = env.read_layer(target, placed_id);
    REQUIRE(layer_px.size() == static_cast<std::size_t>(cw) * ch * 4);
    CHECK_EQ(check_upright(o, layer_px, cw, 5, 3), 0);
    CHECK_EQ(layer_px[(static_cast<std::size_t>(3 + oh) * cw + 5) * 4 + 3], 0);
    CHECK_EQ(layer_px[(static_cast<std::size_t>(3) * cw + 5 + ow) * 4 + 3], 0);
    CHECK_EQ(layer_px[(static_cast<std::size_t>(3 + oh - 1) * cw + 5 + ow - 1) * 4 + 3], 255);
  }
}
