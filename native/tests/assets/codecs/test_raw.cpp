#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/raw_codec.hpp"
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

Bytes random_bytes(std::size_t n, unsigned seed) {
  Bytes out(n);
  std::mt19937 rng(seed);
  for (auto &b : out) {
    b = static_cast<std::uint8_t>(rng());
  }
  return out;
}

std::size_t plane_bytes(const RawLayout &l) {
  return static_cast<std::size_t>(l.width) * static_cast<std::size_t>(l.height) * (l.depth == 16 ? 2u : 1u);
}

Bytes encode(const RawLayout &l, const Bytes &planes) {
  const std::size_t row = static_cast<std::size_t>(l.width) * (l.depth == 16 ? 2u : 1u);
  Bytes out;
  encode_raw(
      l,
      [&](int y, int rows, std::uint8_t *dst) {
        for (int c = 0; c < l.channels; ++c) {
          std::memcpy(dst + static_cast<std::size_t>(c) * row * static_cast<std::size_t>(rows),
                      planes.data() + static_cast<std::size_t>(c) * plane_bytes(l) + static_cast<std::size_t>(y) * row,
                      row * static_cast<std::size_t>(rows));
        }
      },
      [&](std::uint64_t at, const std::uint8_t *d, std::size_t n) {
        out.resize(std::max<std::size_t>(out.size(), static_cast<std::size_t>(at) + n));
        std::memcpy(out.data() + at, d, n);
      });
  return out;
}

bool decode(const Bytes &file, const RawLayout &l, Bytes &planes, std::string &error) {
  const std::size_t row = static_cast<std::size_t>(l.width) * (l.depth == 16 ? 2u : 1u);
  planes.assign(plane_bytes(l) * static_cast<std::size_t>(l.channels), 0);
  return decode_raw(
      file.data(), file.size(), l,
      [&](int y, int rows, const std::uint8_t *src) {
        for (int c = 0; c < l.channels; ++c) {
          std::memcpy(planes.data() + static_cast<std::size_t>(c) * plane_bytes(l) + static_cast<std::size_t>(y) * row,
                      src + static_cast<std::size_t>(c) * row * static_cast<std::size_t>(rows), row * static_cast<std::size_t>(rows));
        }
      },
      error);
}

Json open_raw(Env &env, const Bytes &file, Json layout) {
  Call c = env.call("document.open", {{"asset_id", env.upload(file)}, {"raw", std::move(layout)}});
  return c.ok() ? c.result() : Json{{"error", c.code()}};
}

}

TEST(raw_round_trips_every_layout) {
  for (int depth : {8, 16}) {
    for (bool interleaved : {true, false}) {
      for (bool little : {false, true}) {
        RawLayout l{37, 300, depth == 8 ? 5 : 3, depth, interleaved, little, interleaved ? 0u : 37u};
        const Bytes planes = random_bytes(plane_bytes(l) * static_cast<std::size_t>(l.channels), static_cast<unsigned>(depth + little));
        const Bytes file = encode(l, planes);
        CHECK_EQ(file.size(), static_cast<std::size_t>(l.header + raw_data_bytes(l)));
        Bytes back;
        std::string error;
        REQUIRE(decode(file, l, back, error));
        CHECK(back == planes);
      }
    }
  }
}

TEST(raw_byte_layout_follows_interleave_and_byte_order) {
  const Bytes planes = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0};
  RawLayout l{2, 1, 2, 16, true, false, 2};
  CHECK(encode(l, planes) == (Bytes{0, 0, 0x12, 0x34, 0x9A, 0xBC, 0x56, 0x78, 0xDE, 0xF0}));
  l.little_endian = true;
  CHECK(encode(l, planes) == (Bytes{0, 0, 0x34, 0x12, 0xBC, 0x9A, 0x78, 0x56, 0xF0, 0xDE}));
  l.interleaved = false;
  CHECK(encode(l, planes) == (Bytes{0, 0, 0x34, 0x12, 0x78, 0x56, 0xBC, 0x9A, 0xF0, 0xDE}));
  RawLayout eight{3, 1, 2, 8, true, true, 0};
  CHECK(encode(eight, Bytes{1, 2, 3, 4, 5, 6}) == (Bytes{1, 4, 2, 5, 3, 6}));
}

TEST(raw_layouts_that_do_not_fit_fail_with_an_error) {
  std::string error;
  CHECK(!check_raw_layout(RawLayout{10, 10, 3, 8, true, false, 0}, 299, error));
  CHECK(error.find("needs 300 bytes") != std::string::npos);
  CHECK(check_raw_layout(RawLayout{10, 10, 3, 8, true, false, 0}, 300, error));
  CHECK(!check_raw_layout(RawLayout{10, 10, 3, 8, true, false, 1}, 300, error));
  CHECK(!check_raw_layout(RawLayout{0, 10, 1, 8, true, false, 0}, 300, error));
  CHECK(!check_raw_layout(RawLayout{10, 10, 0, 8, true, false, 0}, 300, error));
  CHECK(!check_raw_layout(RawLayout{1, 1, kRawMaxChannels + 1, 8, true, false, 0}, 300, error));
  CHECK(!check_raw_layout(RawLayout{10, 10, 1, 12, true, false, 0}, 300, error));
  CHECK(!check_raw_layout(RawLayout{kRawMaxSide, kRawMaxSide, kRawMaxChannels, 16, true, false, kRawMaxHeader}, 300, error));
  Bytes out;
  CHECK(!decode(Bytes(5, 0), RawLayout{2, 2, 2, 8, false, false, 0}, out, error));
  bool refused = false;
  try {
    encode(RawLayout{2, 2, 1, 32, true, false, 0}, Bytes(16));
  } catch (const Error &e) {
    refused = e.code() == StatusCode::InvalidArgument;
  }
  CHECK(refused);
}

TEST(raw_open_builds_gray_rgb_and_alpha_channels) {
  Env env;
  const Bytes rgb = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120};
  Json doc = open_raw(env, rgb, {{"width", 2}, {"height", 2}, {"channels", 3}});
  REQUIRE(doc.contains("document_id"));
  CHECK_EQ(doc["color_mode"].get<std::string>(), std::string("rgb"));
  const Bytes px = env.read_composite(doc["document_id"]);
  CHECK(px == (Bytes{10, 20, 30, 255, 40, 50, 60, 255, 70, 80, 90, 255, 100, 110, 120, 255}));

  Bytes gray16 = {0, 0, 0x80, 0x12, 0x34, 0xFF, 0xFF};
  Json g = open_raw(env, gray16, {{"width", 3}, {"height", 1}, {"channels", 1}, {"depth", 16}, {"byte_order", "ibm"}, {"header", 1}});
  REQUIRE(g.contains("document_id"));
  CHECK_EQ(g["color_mode"].get<std::string>(), std::string("gray"));
  CHECK_EQ(env.snapshot(g["document_id"])["bit_depth"].get<int>(), 16);
  const Bytes gp = env.read_composite(g["document_id"]);
  CHECK(gp[0] == 0x80 && gp[4] == 0x34 && gp[5] == 0x34 && gp[8] == 255 && gp[11] == 255);

  Bytes planar(4 * 5);
  for (std::size_t i = 0; i < planar.size(); ++i) {
    planar[i] = static_cast<std::uint8_t>(i * 11);
  }
  Json five = open_raw(env, planar, {{"width", 2}, {"height", 2}, {"channels", 5}, {"interleaved", false}});
  REQUIRE(five.contains("document_id"));
  const std::string id = five["document_id"];
  const Json channels = env.snapshot(id)["channels"];
  REQUIRE(channels.size() == 2);
  CHECK_EQ(channels[0]["name"].get<std::string>(), std::string("Alpha 1"));
  CHECK_EQ(channels[1]["name"].get<std::string>(), std::string("Alpha 2"));
  Call c2 = env.call("channel.read", {{"document_id", id}, {"channel_id", channels[1]["id"]}});
  REQUIRE(c2.ok());
  CHECK(Bytes(c2.binary.bytes(), c2.binary.bytes() + c2.binary.size) == (Bytes{176, 187, 198, 209}));
  CHECK(env.read_composite(id)[1] == 44);
  CHECK(five["import_report"]["preserved"].size() == 2);

  Json two = open_raw(env, Bytes{1, 2, 3, 4}, {{"width", 2}, {"height", 1}, {"channels", 2}});
  REQUIRE(two.contains("document_id"));
  CHECK_EQ(two["color_mode"].get<std::string>(), std::string("gray"));
  CHECK_EQ(env.snapshot(two["document_id"])["channels"].size(), 1u);

  CHECK_EQ(open_raw(env, rgb, {{"width", 3}, {"height", 2}, {"channels", 3}})["error"].get<std::string>(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(open_raw(env, rgb, {{"width", 2}, {"height", 2}, {"channels", 3}, {"byte_order", "pdp"}})["error"].get<std::string>(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(open_raw(env, rgb, {{"width", 2}, {"height", 2}, {"channels", 3}, {"depth", 12}})["error"].get<std::string>(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(open_raw(env, rgb, {{"width", 20000}, {"height", 1}, {"channels", 1}})["error"].get<std::string>(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(open_raw(env, rgb, Json("wide"))["error"].get<std::string>(), std::string("INVALID_ARGUMENT"));
}

TEST(raw_export_reopens_with_the_same_layout) {
  Env env;
  Json made = env.create(30, 20, "transparent");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0,
                     {{{"op", "fill.apply"},
                       {"target_id", bg},
                       {"args", {{"color", {30, 160, 220, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 12}, {"h", 20}}}}}},
                      {{"op", "selection.set"},
                       {"target_id", ""},
                       {"args", {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 5}, {"y", 5}, {"w", 10}, {"h", 4}}}, {"antialias", false}, {"feather", 0}}}},
                      {{"op", "channel.save"}, {"target_id", ""}, {"args", Json::object()}}})
              .ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "raw"}, {"interleaved", false}, {"raw_header", 7}});
  REQUIRE(exported.ok());
  const Bytes file = env.download(exported.result());
  CHECK_EQ(file.size(), static_cast<std::size_t>(7 + 30 * 20 * 4));
  CHECK(exported.result()["export_report"]["preserved"].size() == 2);
  Json back = open_raw(env, file, {{"width", 30}, {"height", 20}, {"channels", 4}, {"interleaved", false}, {"header", 7}});
  REQUIRE(back.contains("document_id"));
  const Bytes px = env.read_composite(back["document_id"]);
  const Bytes src = env.read_composite(doc);
  CHECK(px[0] == 30 && px[1] == 160 && px[2] == 220);
  CHECK(px[(5 * 30 + 20) * 4] == 255 && px[(5 * 30 + 20) * 4 + 1] == 255);
  CHECK(src[(5 * 30 + 20) * 4 + 3] == 0);
  const Json channels = env.snapshot(back["document_id"])["channels"];
  REQUIRE(channels.size() == 1);
  Call ch = env.call("channel.read", {{"document_id", back["document_id"]}, {"channel_id", channels[0]["id"]}});
  REQUIRE(ch.ok());
  CHECK(ch.binary.bytes()[5 * 30 + 5] == 255 && ch.binary.bytes()[5 * 30 + 4] == 0 && ch.binary.bytes()[0] == 0);

  Call flat = env.call("document.export", {{"document_id", doc}, {"format", "raw"}, {"alpha_channels", false}});
  REQUIRE(flat.ok());
  CHECK_EQ(flat.result()["size"].get<std::uint64_t>(), 30u * 20u * 3u);

  const std::uint64_t rev = env.snapshot(doc)["revision"];
  REQUIRE(env.commit(doc, rev, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"color", "gray"}}}}}).ok());
  const std::uint64_t rev2 = env.snapshot(doc)["revision"];
  REQUIRE(env.commit(doc, rev2, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"depth", 16}}}}}).ok());
  Call deep = env.call("document.export",
                       {{"document_id", doc}, {"format", "raw"}, {"alpha_channels", false}, {"byte_order", "ibm"}});
  REQUIRE(deep.ok());
  const Bytes deep_file = env.download(deep.result());
  CHECK_EQ(deep_file.size(), static_cast<std::size_t>(30 * 20 * 2));
  Json reopened = open_raw(env, deep_file, {{"width", 30}, {"height", 20}, {"channels", 1}, {"depth", 16}, {"byte_order", "ibm"}});
  REQUIRE(reopened.contains("document_id"));
  CHECK_EQ(reopened["color_mode"].get<std::string>(), std::string("gray"));
  Bytes flattened = env.read_composite(doc);
  for (std::size_t i = 0; i < flattened.size(); i += 4) {
    if (flattened[i + 3] == 0) {
      flattened[i] = flattened[i + 1] = flattened[i + 2] = 255;
    }
    flattened[i + 3] = 255;
  }
  CHECK(env.read_composite(reopened["document_id"]) == flattened);
  CHECK(!env.call("document.export", {{"document_id", doc}, {"format", "raw"}, {"byte_order", "vax"}}).ok());
}

TEST(raw_encode_reads_each_band_once_in_both_orders) {
  for (const bool interleaved : {true, false}) {
    for (const int depth : {8, 16}) {
      RawLayout l;
      l.width = 3000;
      l.height = 900;
      l.channels = 4;
      l.depth = depth;
      l.interleaved = interleaved;
      l.little_endian = true;
      l.header = 7;
      const Bytes planes = random_bytes(plane_bytes(l) * 4, 41u + static_cast<unsigned>(depth));
      const std::size_t row = static_cast<std::size_t>(l.width) * (depth == 16 ? 2u : 1u);
      int next = 0;
      int calls = 0;
      Bytes out;
      encode_raw(
          l,
          [&](int y, int rows, std::uint8_t *dst) {
            CHECK_EQ(y, next);
            next = y + rows;
            ++calls;
            for (int c = 0; c < l.channels; ++c) {
              std::memcpy(dst + static_cast<std::size_t>(c) * row * static_cast<std::size_t>(rows),
                          planes.data() + static_cast<std::size_t>(c) * plane_bytes(l) + static_cast<std::size_t>(y) * row,
                          row * static_cast<std::size_t>(rows));
            }
          },
          [&](std::uint64_t at, const std::uint8_t *d, std::size_t n) {
            out.resize(std::max<std::size_t>(out.size(), static_cast<std::size_t>(at) + n));
            std::memcpy(out.data() + at, d, n);
          });
      CHECK_EQ(next, l.height);
      CHECK_EQ(calls, (l.height + raw_band_rows(l) - 1) / raw_band_rows(l));
      CHECK(calls > 1);
      Bytes back;
      std::string error;
      REQUIRE(decode(out, l, back, error));
      CHECK(back == planes);
    }
  }
}
