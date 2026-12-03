#include "service_env.hpp"

#include "editor/assets/codecs/png_codec.hpp"
#include "editor/operators/composite/raster_ops.hpp"

#include <random>

using namespace service_env;

namespace {

std::vector<std::uint8_t> noise_png(int w, int h) {
  std::mt19937 rng(11);
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    px[i] = static_cast<std::uint8_t>(rng());
    px[i + 1] = static_cast<std::uint8_t>(rng());
    px[i + 2] = static_cast<std::uint8_t>(rng());
    px[i + 3] = 255;
  }
  ThreadPool pool{2};
  ByteBuffer png = encode_png(px.data(), w, h, static_cast<std::size_t>(w) * 4, &pool);
  return std::vector<std::uint8_t>(png.begin(), png.end());
}

std::vector<std::uint8_t> faded(const std::vector<std::uint8_t> &before, const std::vector<std::uint8_t> &after, int w,
                                int h, float opacity, BlendMode mode) {
  ThreadPool pool{2};
  Raster a(w, h);
  Raster b(w, h);
  write_pixels(a, 0, 0, before.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  write_pixels(b, 0, 0, after.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  Raster out = b;
  fade_raster(out, a, b, {0, 0, w, h}, opacity, mode, pool);
  std::vector<std::uint8_t> px(before.size());
  read_pixels(out, {0, 0, w, h}, px.data(), static_cast<std::size_t>(w) * 4, pool);
  return px;
}

struct Smart {
  Env env;
  std::string doc;
  std::string layer;
  std::uint64_t rev = 0;

  Smart(int w, int h) {
    Call opened = env.call("document.open_png", {{"name", "n"}}, noise_png(w, h));
    doc = opened.result()["document_id"];
    layer = opened.result()["nodes"][0]["id"];
    rev = opened.result()["revision"];
    edit("layer.smart.convert", Json::object());
  }

  Call edit(const char *name, const Json &args) {
    Call out = env.commit(doc, rev, Json::array({{{"op", name}, {"target_id", layer}, {"args", args}}}));
    rev += out.ok() ? 1 : 0;
    return out;
  }

  Json filters() { return env.snapshot(doc)["nodes"][0]["smart"]["filters"]; }
};

}

TEST(smart_filter_blending_options_mix_the_filter_with_its_input) {
  Smart s(64, 48);
  const std::vector<std::uint8_t> original = s.env.read_layer(s.doc, s.layer);
  REQUIRE(s.edit("filter.apply", {{"kind", "gaussian_blur"}, {"radius", 3.0}}).ok());
  const std::vector<std::uint8_t> blurred = s.env.read_layer(s.doc, s.layer);
  CHECK_EQ(s.filters()[0]["blend"].get<std::string>(), std::string("normal"));
  CHECK_EQ(s.filters()[0]["opacity"].get<double>(), 1.0);

  REQUIRE(s.edit("layer.smart.filter.set", {{"index", 0}, {"blend", "multiply"}, {"opacity", 0.5}}).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == faded(original, blurred, 64, 48, 0.5f, BlendMode::Multiply));
  CHECK_EQ(s.filters()[0]["blend"].get<std::string>(), std::string("multiply"));
  CHECK_EQ(s.filters()[0]["opacity"].get<double>(), 0.5);

  REQUIRE(s.edit("layer.smart.filter.set", {{"index", 0}, {"blend", "normal"}, {"opacity", 0.25}}).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == faded(original, blurred, 64, 48, 0.25f, BlendMode::Normal));

  REQUIRE(s.edit("layer.smart.filter.set", {{"index", 0}, {"args", {{"kind", "gaussian_blur"}, {"radius", 3.0}}}}).ok());
  CHECK_EQ(s.filters()[0]["opacity"].get<double>(), 0.25);
  REQUIRE(s.edit("layer.smart.filter.set", {{"index", 0}, {"opacity", 1.0}}).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == blurred);

  CHECK_EQ(s.edit("layer.smart.filter.set", {{"index", -1}, {"blend", "screen"}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(s.edit("layer.smart.filter.set", {{"index", 0}, {"blend", "nope"}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(s.edit("layer.smart.filter.set", {{"index", 0}, {"opacity", 1.5}}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(smart_filter_blending_options_survive_recovery) {
  Smart s(48, 32);
  REQUIRE(s.edit("filter.apply", {{"kind", "gaussian_blur"}, {"radius", 2.0}}).ok());
  REQUIRE(s.edit("filter.apply", {{"kind", "find_edges"}}).ok());
  REQUIRE(s.edit("layer.smart.filter.set", {{"index", 1}, {"blend", "screen"}, {"opacity", 0.4}}).ok());
  const std::vector<std::uint8_t> before = s.env.read_layer(s.doc, s.layer);
  s.env.journal.close_all();
  ThreadPool pool{2};
  Journal journal{s.env.dir};
  AssetStore assets{s.env.dir};
  Kernel kernel{pool, journal, assets};
  Service service{kernel};
  auto call = [&](const std::string &method, const Json &payload) {
    Json req{{"protocol_version", "1.0"}, {"request_id", "q"}, {"method", method}, {"payload", payload}};
    InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    OutFrame out = service.handle(in);
    return std::make_pair(Json::parse(out.json), out.binary);
  };
  auto [rec, unused] = call("document.recover", {{"journal_id", s.doc}});
  (void)unused;
  REQUIRE(rec.value("ok", false));
  const Json filters = rec["result"]["nodes"][0]["smart"]["filters"];
  REQUIRE(filters.size() == 2);
  CHECK_EQ(filters[0]["blend"].get<std::string>(), std::string("normal"));
  CHECK_EQ(filters[1]["blend"].get<std::string>(), std::string("screen"));
  CHECK_EQ(filters[1]["opacity"].get<double>(), 0.4);
  auto [read, bin] = call("layer.read", {{"document_id", rec["result"]["document_id"]},
                                         {"layer_id", rec["result"]["nodes"][0]["id"]},
                                         {"rect", {{"x", 0}, {"y", 0}, {"w", 48}, {"h", 32}}}});
  REQUIRE(read.value("ok", false));
  CHECK(std::vector<std::uint8_t>(bin.bytes(), bin.bytes() + bin.size) == before);
  journal.close_all();
}

namespace {

std::vector<std::uint8_t> read_filter_mask(Env &env, const std::string &doc, const std::string &layer, int w, int h) {
  Call c = env.call("mask.read", {{"document_id", doc},
                                  {"layer_id", layer},
                                  {"filter", true},
                                  {"rect", {{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}}});
  return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
}

std::vector<std::uint8_t> rows(const std::vector<std::uint8_t> &px, int w, int y0, int y1) {
  return std::vector<std::uint8_t>(px.begin() + static_cast<std::ptrdiff_t>(y0) * w * 4,
                                   px.begin() + static_cast<std::ptrdiff_t>(y1) * w * 4);
}

}

TEST(smart_filter_mask_limits_the_whole_filter_stack) {
  Smart s(64, 48);
  const std::vector<std::uint8_t> original = s.env.read_layer(s.doc, s.layer);
  REQUIRE(s.edit("filter.apply", {{"kind", "gaussian_blur"}, {"radius", 3.0}}).ok());
  REQUIRE(s.edit("filter.apply", {{"kind", "find_edges"}}).ok());
  const std::vector<std::uint8_t> filtered = s.env.read_layer(s.doc, s.layer);
  CHECK_EQ(s.edit("layer.smart.mask.set", {{"enabled", false}}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(s.edit("fill.apply", {{"channel", "filter_mask"}, {"color", {0, 0, 0, 255}}}).code(),
           std::string("NOT_FOUND"));

  REQUIRE(s.edit("layer.smart.mask.add", Json::object()).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == filtered);
  Json mask = s.env.snapshot(s.doc)["nodes"][0]["smart"]["mask"];
  CHECK(mask["enabled"].get<bool>());
  CHECK(!mask["linked"].get<bool>());
  CHECK_EQ(mask["default"].get<int>(), 255);
  CHECK_EQ(s.edit("layer.smart.mask.add", Json::object()).code(), std::string("INVALID_ARGUMENT"));

  REQUIRE(s.edit("fill.apply", {{"channel", "filter_mask"},
                                {"color", {0, 0, 0, 255}},
                                {"rect", {{"x", 0}, {"y", 0}, {"w", 64}, {"h", 24}}}})
              .ok());
  const std::vector<std::uint8_t> half = s.env.read_layer(s.doc, s.layer);
  CHECK(rows(half, 64, 0, 24) == rows(original, 64, 0, 24));
  CHECK(rows(half, 64, 24, 48) == rows(filtered, 64, 24, 48));
  const std::vector<std::uint8_t> m = read_filter_mask(s.env, s.doc, s.layer, 64, 48);
  REQUIRE(m.size() == 64u * 48u);
  CHECK_EQ(int(m[0]), 0);
  CHECK_EQ(int(m[64 * 47]), 255);
  CHECK(s.env.snapshot(s.doc)["nodes"][0]["smart"]["mask"]["generation"].get<std::uint64_t>() >
        mask["generation"].get<std::uint64_t>());

  REQUIRE(s.edit("fill.apply", {{"channel", "filter_mask"},
                                {"color", {128, 128, 128, 255}},
                                {"rect", {{"x", 0}, {"y", 0}, {"w", 64}, {"h", 24}}}})
              .ok());
  const std::vector<std::uint8_t> gray = s.env.read_layer(s.doc, s.layer);
  const std::vector<std::uint8_t> expected = faded(original, filtered, 64, 48, 128.0f / 255.0f, BlendMode::Normal);
  CHECK(rows(gray, 64, 0, 24) == rows(expected, 64, 0, 24));

  REQUIRE(s.edit("layer.smart.mask.set", {{"enabled", false}}).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == filtered);
  CHECK(!s.env.snapshot(s.doc)["nodes"][0]["smart"]["mask"]["enabled"].get<bool>());
  REQUIRE(s.edit("layer.smart.mask.set", {{"enabled", true}}).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == gray);
  REQUIRE(s.edit("layer.smart.filter.set", {{"index", -1}, {"enabled", false}}).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == original);
  REQUIRE(s.edit("layer.smart.filter.set", {{"index", -1}, {"enabled", true}}).ok());
  REQUIRE(s.edit("layer.smart.mask.delete", Json::object()).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == filtered);
  CHECK(!s.env.snapshot(s.doc)["nodes"][0]["smart"].contains("mask"));
  CHECK_EQ(s.env.call("mask.read", {{"document_id", s.doc}, {"layer_id", s.layer}, {"filter", true}}).code(),
           std::string("NOT_FOUND"));

  REQUIRE(s.edit("layer.smart.mask.add", {{"from", "hide_all"}}).ok());
  CHECK(s.env.read_layer(s.doc, s.layer) == original);
  REQUIRE(s.edit("layer.smart.filter.delete", {{"index", -1}}).ok());
  CHECK(!s.env.snapshot(s.doc)["nodes"][0]["smart"].contains("mask"));
  CHECK_EQ(s.edit("layer.smart.mask.add", Json::object()).code(), std::string("INVALID_ARGUMENT"));
}

TEST(smart_filter_mask_follows_links_canvas_changes_and_recovery) {
  Smart s(64, 48);
  REQUIRE(s.edit("filter.apply", {{"kind", "find_edges"}}).ok());
  REQUIRE(s.edit("layer.smart.mask.add", Json::object()).ok());
  REQUIRE(s.edit("fill.apply", {{"channel", "filter_mask"},
                                {"color", {0, 0, 0, 255}},
                                {"rect", {{"x", 0}, {"y", 0}, {"w", 32}, {"h", 48}}}})
              .ok());
  const std::vector<std::uint8_t> before = read_filter_mask(s.env, s.doc, s.layer, 64, 48);
  REQUIRE(s.edit("layer.translate", {{"dx", 8}, {"dy", 0}}).ok());
  CHECK(read_filter_mask(s.env, s.doc, s.layer, 64, 48) == before);
  REQUIRE(s.edit("layer.translate", {{"dx", -8}, {"dy", 0}}).ok());
  REQUIRE(s.edit("layer.smart.mask.set", {{"linked", true}}).ok());
  REQUIRE(s.edit("layer.translate", {{"dx", 8}, {"dy", 0}}).ok());
  const std::vector<std::uint8_t> moved = read_filter_mask(s.env, s.doc, s.layer, 64, 48);
  CHECK_EQ(int(moved[39]), 0);
  CHECK_EQ(int(moved[41]), 255);
  CHECK_EQ(int(moved[64 * 10 + 39]), 0);

  Call resized = s.env.commit(s.doc, s.rev,
                              Json::array({{{"op", "canvas.resize"},
                                            {"target_id", ""},
                                            {"args", {{"width", 80}, {"height", 48}, {"anchor", {1.0, 0.5}}}}}}));
  if (resized.ok()) {
    ++s.rev;
    const std::vector<std::uint8_t> wide = read_filter_mask(s.env, s.doc, s.layer, 80, 48);
    REQUIRE(wide.size() == 80u * 48u);
    CHECK_EQ(int(wide[16 + 39]), 0);
    CHECK_EQ(int(wide[16 + 41]), 255);
  } else {
    CHECK_EQ(resized.code(), std::string("ok"));
  }
  const Json snap = s.env.snapshot(s.doc);
  const int width = snap["width"].get<int>();
  const std::vector<std::uint8_t> mask_now = read_filter_mask(s.env, s.doc, s.layer, width, 48);
  const std::vector<std::uint8_t> layer_now = s.env.read_layer(s.doc, s.layer);
  s.env.journal.close_all();
  ThreadPool pool{2};
  Journal journal{s.env.dir};
  AssetStore assets{s.env.dir};
  Kernel kernel{pool, journal, assets};
  Service service{kernel};
  auto call = [&](const std::string &method, const Json &payload) {
    Json req{{"protocol_version", "1.0"}, {"request_id", "q"}, {"method", method}, {"payload", payload}};
    InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    OutFrame out = service.handle(in);
    return std::make_pair(Json::parse(out.json), out.binary);
  };
  auto [rec, unused] = call("document.recover", {{"journal_id", s.doc}});
  (void)unused;
  REQUIRE(rec.value("ok", false));
  const Json node = rec["result"]["nodes"][0];
  REQUIRE(node["smart"].contains("mask"));
  CHECK(node["smart"]["mask"]["linked"].get<bool>());
  auto [read, bin] = call("mask.read", {{"document_id", rec["result"]["document_id"]},
                                        {"layer_id", node["id"]},
                                        {"filter", true},
                                        {"rect", {{"x", 0}, {"y", 0}, {"w", width}, {"h", 48}}}});
  REQUIRE(read.value("ok", false));
  CHECK(std::vector<std::uint8_t>(bin.bytes(), bin.bytes() + bin.size) == mask_now);
  Json tx{{"schema_version", "1.0"},
          {"transaction_id", "up"},
          {"document_id", rec["result"]["document_id"]},
          {"expected_revision", rec["result"]["revision"]},
          {"origin", "human"},
          {"label", "test"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations", Json::array({{{"op", "layer.smart.filter.set"},
                                       {"target_id", node["id"]},
                                       {"args", {{"index", 0}, {"enabled", true}}}}})}};
  auto [up, unused2] = call("edit.commit", {{"document_id", rec["result"]["document_id"]}, {"transaction", tx}});
  (void)unused2;
  REQUIRE(up.value("ok", false));
  auto [again, px] = call("layer.read", {{"document_id", rec["result"]["document_id"]},
                                         {"layer_id", node["id"]},
                                         {"rect", {{"x", 0}, {"y", 0}, {"w", width}, {"h", 48}}}});
  REQUIRE(again.value("ok", false));
  CHECK(std::vector<std::uint8_t>(px.bytes(), px.bytes() + px.size) == layer_now);
  journal.close_all();
}

TEST(smart_filter_mask_has_a_thumbnail) {
  Smart s(64, 48);
  REQUIRE(s.edit("filter.apply", {{"kind", "find_edges"}}).ok());
  CHECK_EQ(s.env.call("layer.thumbnail", {{"document_id", s.doc}, {"layer_id", s.layer}, {"channel", "filter_mask"}}).code(),
           std::string("NOT_FOUND"));
  REQUIRE(s.edit("layer.smart.mask.add", {{"from", "hide_all"}}).ok());
  Call thumb = s.env.call("layer.thumbnail",
                          {{"document_id", s.doc}, {"layer_id", s.layer}, {"max", 16}, {"channel", "filter_mask"}});
  REQUIRE(thumb.ok());
  CHECK_EQ(thumb.result()["width"].get<int>(), 16);
  CHECK_EQ(thumb.result()["height"].get<int>(), 12);
  REQUIRE(thumb.binary.size == 16u * 12u * 4u);
  CHECK_EQ(int(thumb.binary.bytes()[0]), 0);
}
