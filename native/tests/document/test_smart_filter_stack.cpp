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
