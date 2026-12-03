#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/endian.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cstring>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

ThreadPool &bpool() {
  static ThreadPool p(4);
  return p;
}

template <typename Fn> std::string status_of(Fn &&fn) {
  try {
    fn();
  } catch (const Error &e) {
    return status_name(e.code());
  }
  return "OK";
}

PsdRows gradient_rows(int width) {
  return [width](int y, int rows, std::uint8_t *dst, std::size_t stride) {
    for (int r = 0; r < rows; ++r) {
      for (int x = 0; x < width; ++x) {
        std::uint8_t *p = dst + static_cast<std::size_t>(r) * stride + static_cast<std::size_t>(x) * 4;
        p[0] = static_cast<std::uint8_t>(x * 7);
        p[1] = static_cast<std::uint8_t>((y + r) * 31);
        p[2] = static_cast<std::uint8_t>(x / 1000);
        p[3] = 255;
      }
    }
  };
}

Bytes write_wide(int width, int height, PsdVersion version, const std::vector<PsdBlock> &globals = {},
                 bool layered = true) {
  Bytes out;
  PsdOutLayer layer;
  layer.name = "Wide";
  layer.rect = IRect{0, 0, width, height};
  layer.rgba = gradient_rows(width);
  write_psd(width, height, layered ? std::vector<PsdOutLayer>{layer} : std::vector<PsdOutLayer>{}, gradient_rows(width),
            [&out](const std::uint8_t *data, std::size_t size) { out.insert(out.end(), data, data + size); }, bpool(),
            {}, {}, 8, false, globals, version);
  return out;
}

std::string add_layer(Env &env, const std::string &doc, std::uint64_t &rev, const std::string &name) {
  Call c = env.commit(doc, rev, {{{"op", "layer.create"}, {"args", {{"name", name}}}}});
  CHECK(c.ok());
  if (!c.ok()) {
    return "";
  }
  rev = c.result()["revision"];
  const Json snap = env.snapshot(doc);
  return snap["nodes"][snap["nodes"].size() - 1]["id"];
}

}

TEST(psb_write_uses_version_2_and_wide_lengths_and_reads_back) {
  const Bytes psd = write_wide(64, 9, PsdVersion::Psd);
  const Bytes psb = write_wide(64, 9, PsdVersion::Psb);
  REQUIRE(psd.size() > 40 && psb.size() > psd.size());
  CHECK_EQ(load_be16(psd.data() + 4), 1u);
  CHECK_EQ(load_be16(psb.data() + 4), 2u);
  const std::size_t lmi = 26 + 4 + 4;
  CHECK_EQ(load_be32(psb.data() + lmi), 0u);
  CHECK(load_be32(psb.data() + lmi + 4) > 0u);
  CHECK_EQ(load_be32(psb.data() + lmi + 8), 0u);
  CHECK_EQ(load_be16(psb.data() + lmi + 16), 0xFFFFu);
  CHECK_EQ(load_be16(psd.data() + lmi + 8), 0xFFFFu);
  for (const Bytes *file : {&psd, &psb}) {
    PsdDocument doc;
    std::string error;
    REQUIRE(read_psd(file->data(), file->size(), doc, error, bpool()));
    CHECK_EQ(doc.version, file == &psd ? 1 : 2);
    CHECK_EQ(doc.width, 64);
    REQUIRE(doc.layers.size() == 1u);
    CHECK_EQ(doc.layers[0].name, std::string("Wide"));
    REQUIRE(doc.layers[0].rgba.size() == 64u * 9u * 4u);
    CHECK_EQ(+doc.layers[0].rgba[(5 * 64 + 10) * 4 + 0], 70);
    CHECK_EQ(+doc.layers[0].rgba[(5 * 64 + 10) * 4 + 1], (5 * 31) & 255);
  }
}

TEST(psb_merged_image_uses_32_bit_row_counts) {
  for (PsdVersion version : {PsdVersion::Psd, PsdVersion::Psb}) {
    const int width = version == PsdVersion::Psb ? kPsdMaxSide + 5 : 300;
    const Bytes file = write_wide(width, 9, version, {}, false);
    PsdDocument doc;
    std::string error;
    REQUIRE(read_psd(file.data(), file.size(), doc, error, bpool(), PsdPixels::Streamed));
    CHECK(doc.composite.present);
    const std::size_t row = static_cast<std::size_t>(width) * 4u;
    Bytes merged(row * 9u, 0);
    const RowSink copy = [&](int y, int rows, const std::uint8_t *px, std::size_t stride) {
      for (int r = 0; r < rows; ++r) {
        std::memcpy(merged.data() + static_cast<std::size_t>(y + r) * row, px + static_cast<std::size_t>(r) * stride, row);
      }
    };
    REQUIRE(psd_composite_rows(doc, copy, nullptr, error, bpool()));
    const std::size_t at = 8u * row + static_cast<std::size_t>(width - 1) * 4u;
    CHECK_EQ(+merged[at + 0], ((width - 1) * 7) & 255);
    CHECK_EQ(+merged[at + 1], (8 * 31) & 255);
    CHECK_EQ(+merged[at + 2], (width - 1) / 1000);
    CHECK_EQ(+merged[at + 3], 255);
  }
}

TEST(psb_holds_a_canvas_wider_than_the_psd_limit) {
  const int width = kPsdMaxSide + 10000;
  CHECK_EQ(status_of([&] { write_wide(width, 2, PsdVersion::Psd); }), std::string("UNSUPPORTED"));
  CHECK_EQ(status_of([&] { write_wide(kPsbMaxSide + 1, 1, PsdVersion::Psb); }), std::string("UNSUPPORTED"));
  const Bytes psb = write_wide(width, 2, PsdVersion::Psb);
  PsdDocument doc;
  std::string error;
  REQUIRE(read_psd(psb.data(), psb.size(), doc, error, bpool()));
  CHECK_EQ(doc.width, width);
  CHECK_EQ(doc.height, 2);
  REQUIRE(doc.layers.size() == 1u);
  REQUIRE(doc.layers[0].rgba.size() == static_cast<std::size_t>(width) * 2u * 4u);
  const std::size_t far = static_cast<std::size_t>(width - 1);
  CHECK_EQ(+doc.layers[0].rgba[(static_cast<std::size_t>(width) + far) * 4 + 2], (width - 1) / 1000);
  CHECK_EQ(+doc.layers[0].rgba[(static_cast<std::size_t>(width) + far) * 4 + 1], 31);
}

TEST(psb_export_round_trips_layers_masks_and_16_bit_pixels_like_psd) {
  Env env;
  Json made = env.create(40, 30, "transparent");
  const std::string doc = made["document_id"];
  std::uint64_t rev = 0;
  const std::string bg = made["nodes"][0]["id"];
  REQUIRE(env.commit(doc, rev,
                     {{{"op", "fill.apply"},
                       {"target_id", bg},
                       {"args", {{"color", {200, 40, 10, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 25}, {"h", 30}}}}}}})
              .ok());
  rev = env.snapshot(doc)["revision"];
  const std::string top = add_layer(env, doc, rev, "Top ✓");
  REQUIRE(env.commit(doc, rev,
                     {{{"op", "fill.apply"},
                       {"target_id", top},
                       {"args", {{"color", {10, 220, 90, 128}}, {"rect", {{"x", 10}, {"y", 5}, {"w", 20}, {"h", 20}}}}}},
                      {{"op", "mask.add"}, {"target_id", top}, {"args", {{"from", "reveal_all"}}}},
                      {{"op", "image.mode"}, {"target_id", ""}, {"args", {{"depth", 16}}}}})
              .ok());
  Call psd = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  Call psb = env.call("document.export", {{"document_id", doc}, {"format", "psb"}});
  REQUIRE(psd.ok());
  REQUIRE(psb.ok());
  CHECK_EQ(psb.result()["format"].get<std::string>(), std::string("psb"));
  CHECK(psb.result()["export_report"] == psd.result()["export_report"]);
  const Bytes a = env.download(psd.result());
  const Bytes b = env.download(psb.result());
  REQUIRE(b.size() > 26);
  CHECK_EQ(load_be16(b.data() + 4), 2u);
  CHECK_EQ(load_be16(b.data() + 22), 16u);
  Call from_psd = env.call("document.open", {{"asset_id", env.upload(a)}});
  Call from_psb = env.call("document.open", {{"asset_id", env.upload(b)}});
  REQUIRE(from_psd.ok());
  REQUIRE(from_psb.ok());
  CHECK_EQ(from_psb.result()["bit_depth"].get<int>(), 16);
  CHECK_EQ(from_psb.result()["nodes"].size(), from_psd.result()["nodes"].size());
  const std::string d1 = from_psd.result()["document_id"];
  const std::string d2 = from_psb.result()["document_id"];
  CHECK(env.read_composite(d1) == env.read_composite(d2));
  CHECK(env.read_composite(d2) == env.read_composite(doc));
  const DocState &s1 = env.kernel.documents().get(d1)->state;
  const DocState &s2 = env.kernel.documents().get(d2)->state;
  REQUIRE(s1.layers.size() == s2.layers.size());
  for (std::size_t i = 0; i < s1.layers.size(); ++i) {
    CHECK_EQ(s1.layers[i].name, s2.layers[i].name);
    CHECK_EQ(static_cast<bool>(s1.layers[i].mask), static_cast<bool>(s2.layers[i].mask));
    CHECK_EQ(+s1.layers[i].low.pixel(12, 8)[1], +s2.layers[i].low.pixel(12, 8)[1]);
  }
  CHECK(!env.call("document.export", {{"document_id", doc}, {"format", "psb"}, {"trim", true}}).ok());
}
