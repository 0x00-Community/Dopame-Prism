#include "service_env.hpp"

#include "editor/assets/codecs/png_codec.hpp"

#include <random>

using namespace service_env;

namespace {

std::vector<std::uint8_t> noise_png(int w, int h) {
  std::mt19937 rng(7);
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

double mean_diff(const std::vector<std::uint8_t> &a, const std::vector<std::uint8_t> &b) {
  double sum = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    sum += std::abs(a[i] - b[i]);
  }
  return sum / static_cast<double>(a.size());
}

Json scale(double k) { return Json{{"matrix", {k, 0, 0, k, 0, 0}}, {"resample", "bicubic"}}; }

}

TEST(smart_object_transforms_render_from_the_source) {
  Env env;
  Call opened = env.call("document.open_png", {{"name", "n"}}, noise_png(128, 96));
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  const std::string layer = opened.result()["nodes"][0]["id"];
  std::uint64_t rev = opened.result()["revision"];
  const std::vector<std::uint8_t> original = env.read_layer(doc, layer);

  Call dup = env.commit(doc, rev++, Json::array({{{"op", "layer.duplicate"}, {"target_id", layer}}}));
  REQUIRE(dup.ok());
  const std::string plain = dup.result()["affected"]["created"][0];
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.smart.convert"}, {"target_id", layer}}})).ok());
  Json snap = env.snapshot(doc);
  CHECK_EQ(snap["nodes"][0]["kind"].get<std::string>(), std::string("smart"));
  CHECK_EQ(snap["nodes"][0]["smart"]["w"].get<int>(), 128);
  CHECK(env.read_layer(doc, layer) == original);

  for (const std::string &id : {layer, plain}) {
    Call down =
        env.commit(doc, rev++, Json::array({{{"op", "layer.transform"}, {"target_id", id}, {"args", scale(0.25)}}}));
    REQUIRE(down.ok());
    REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.transform"}, {"target_id", id}, {"args", scale(4.0)}}}))
                .ok());
  }
  const double smart_err = mean_diff(env.read_layer(doc, layer), original);
  const double plain_err = mean_diff(env.read_layer(doc, plain), original);
  CHECK(smart_err < 1.0);
  CHECK(plain_err > 20.0);

  Call paint = env.commit(
      doc, rev, Json::array({{{"op", "fill.apply"}, {"target_id", layer}, {"args", {{"color", {0, 0, 0, 255}}}}}}));
  CHECK_EQ(paint.code(), std::string("INVALID_ARGUMENT"));
  CHECK(paint.response["error"]["message"].get<std::string>().find("smart object") != std::string::npos);

  REQUIRE(
      env.commit(doc, rev++,
                 Json::array({{{"op", "layer.translate"}, {"target_id", layer}, {"args", {{"dx", 200}, {"dy", 0}}}}}))
          .ok());
  REQUIRE(
      env.commit(doc, rev++,
                 Json::array({{{"op", "layer.translate"}, {"target_id", layer}, {"args", {{"dx", -200}, {"dy", 0}}}}}))
          .ok());
  CHECK(mean_diff(env.read_layer(doc, layer), original) < 1.0);

  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "image.resize"},
                                   {"args", {{"width", 64}, {"height", 48}, {"resample", "bicubic"}}}}}))
              .ok());
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "image.resize"},
                                   {"args", {{"width", 128}, {"height", 96}, {"resample", "bicubic"}}}}}))
              .ok());
  CHECK(mean_diff(env.read_layer(doc, layer), original) < 1.0);

  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  ++rev;
  CHECK_EQ(env.snapshot(doc)["width"].get<int>(), 64);

  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.rasterize"}, {"target_id", layer}}})).ok());
  CHECK_EQ(env.snapshot(doc)["nodes"][0]["kind"].get<std::string>(), std::string("raster"));
}

TEST(smart_object_source_survives_recovery) {
  Env env;
  Call opened = env.call("document.open_png", {{"name", "n"}}, noise_png(96, 64));
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  const std::string layer = opened.result()["nodes"][0]["id"];
  std::uint64_t rev = opened.result()["revision"];
  const std::vector<std::uint8_t> original = env.read_layer(doc, layer);
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.smart.convert"}, {"target_id", layer}}})).ok());
  REQUIRE(
      env.commit(doc, rev++, Json::array({{{"op", "layer.transform"}, {"target_id", layer}, {"args", scale(0.25)}}}))
          .ok());
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "filter.apply"},
                                   {"target_id", layer},
                                   {"args", {{"kind", "gaussian_blur"}, {"radius", 2.0}}}}}))
              .ok());
  REQUIRE(env.commit(doc, rev++,
                     Json::array({{{"op", "layer.smart.filter.set"},
                                   {"target_id", layer},
                                   {"args", {{"index", 0}, {"enabled", false}}}}}))
              .ok());
  env.journal.close_all();
  ThreadPool pool{2};
  Journal journal{env.dir};
  AssetStore assets{env.dir};
  Kernel kernel{pool, journal, assets};
  Service service{kernel};
  int counter = 0;
  auto call = [&](const std::string &method, const Json &payload) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "q" + std::to_string(++counter)},
             {"method", method},
             {"payload", payload}};
    InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    OutFrame out = service.handle(in);
    return std::make_pair(Json::parse(out.json), out.binary);
  };
  auto [rec, unused] = call("document.recover", {{"journal_id", doc}});
  (void)unused;
  REQUIRE(rec.value("ok", false));
  const std::string doc2 = rec["result"]["document_id"];
  const std::string layer2 = rec["result"]["nodes"][0]["id"];
  CHECK_EQ(rec["result"]["nodes"][0]["kind"].get<std::string>(), std::string("smart"));
  REQUIRE(rec["result"]["nodes"][0]["smart"]["filters"].size() == 1);
  CHECK(!rec["result"]["nodes"][0]["smart"]["filters"][0]["enabled"].get<bool>());
  CHECK_EQ(rec["result"]["nodes"][0]["smart"]["filters"][0]["args"]["kind"].get<std::string>(),
           std::string("gaussian_blur"));
  Json tx{{"schema_version", "1.0"},
          {"transaction_id", "up"},
          {"document_id", doc2},
          {"expected_revision", rec["result"]["revision"]},
          {"origin", "human"},
          {"label", "test"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations", Json::array({{{"op", "layer.transform"}, {"target_id", layer2}, {"args", scale(4.0)}}})}};
  auto [up, unused2] = call("edit.commit", {{"document_id", doc2}, {"transaction", tx}});
  (void)unused2;
  REQUIRE(up.value("ok", false));
  auto [read, bin] =
      call("layer.read",
           {{"document_id", doc2}, {"layer_id", layer2}, {"rect", {{"x", 0}, {"y", 0}, {"w", 96}, {"h", 64}}}});
  REQUIRE(read.value("ok", false));
  const std::vector<std::uint8_t> px(bin.bytes(), bin.bytes() + bin.size);
  CHECK(mean_diff(px, original) < 1.0);
  journal.close_all();
}

TEST(smart_filters_render_after_the_transform_and_toggle_without_loss) {
  Env env;
  Call opened = env.call("document.open_png", {{"name", "n"}}, noise_png(80, 60));
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  const std::string layer = opened.result()["nodes"][0]["id"];
  std::uint64_t rev = opened.result()["revision"];
  const std::vector<std::uint8_t> original = env.read_layer(doc, layer);
  auto edit = [&](const char *name, const Json &args) {
    Call out = env.commit(doc, rev, Json::array({{{"op", name}, {"target_id", layer}, {"args", args}}}));
    rev += out.ok() ? 1 : 0;
    return out;
  };
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.smart.convert"}, {"target_id", layer}}})).ok());
  REQUIRE(edit("filter.apply", {{"kind", "gaussian_blur"}, {"radius", 3.0}}).ok());
  const std::vector<std::uint8_t> blurred = env.read_layer(doc, layer);
  CHECK(mean_diff(original, blurred) > 10.0);
  Json node = env.snapshot(doc)["nodes"][0];
  REQUIRE(node["smart"]["filters"].size() == 1);
  CHECK(node["smart"]["filters"][0]["enabled"].get<bool>());
  REQUIRE(edit("layer.smart.filter.set", {{"index", 0}, {"enabled", false}}).ok());
  CHECK(env.read_layer(doc, layer) == original);
  REQUIRE(edit("layer.smart.filter.set", {{"index", -1}, {"enabled", true}}).ok());
  CHECK(env.read_layer(doc, layer) == blurred);
  REQUIRE(edit("layer.transform", scale(0.5)).ok());
  REQUIRE(edit("layer.transform", scale(2.0)).ok());
  CHECK(env.read_layer(doc, layer) == blurred);
  REQUIRE(
      edit("layer.smart.filter.set",
           {{"index", 0}, {"args", {{"kind", "gaussian_blur"}, {"radius", 1.0}, {"ui", {{"dialog", "gaussianBlur"}}}}}})
          .ok());
  const std::vector<std::uint8_t> lighter = env.read_layer(doc, layer);
  CHECK(mean_diff(original, lighter) > 0.5);
  CHECK(mean_diff(original, lighter) < mean_diff(original, blurred));
  CHECK_EQ(env.snapshot(doc)["nodes"][0]["smart"]["filters"][0]["args"]["ui"]["dialog"].get<std::string>(),
           std::string("gaussianBlur"));
  CHECK_EQ(edit("layer.smart.filter.set", {{"index", 0}, {"args", {{"kind", "nope"}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(edit("layer.smart.filter.delete", {{"index", 1}}).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(edit("layer.smart.filter.delete", {{"index", 0}}).ok());
  CHECK(env.read_layer(doc, layer) == original);
  CHECK(env.snapshot(doc)["nodes"][0]["smart"]["filters"].empty());
}

TEST(smart_convert_keeps_hidden_pixels_and_takes_shapes) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  const std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(commit(Json::array({{{"op", "layer.create"}, {"args", {{"name", "Block"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(
      commit(Json::array(
                 {{{"op", "fill.apply"},
                   {"target_id", layer},
                   {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 40}, {"y", 8}, {"w", 16}, {"h", 16}}}}}}}))
          .ok());
  const auto original = env.read_layer(doc, layer);
  auto move = [&](int dx) {
    return commit(Json::array({{{"op", "layer.translate"}, {"target_id", layer}, {"args", {{"dx", dx}, {"dy", 0}}}}}));
  };
  REQUIRE(move(16).ok());
  REQUIRE(commit(Json::array({{{"op", "layer.smart.convert"}, {"target_id", layer}}})).ok());
  CHECK_EQ(env.snapshot(doc)["nodes"][1]["kind"].get<std::string>(), std::string("smart"));
  REQUIRE(move(-16).ok());
  CHECK(env.read_layer(doc, layer) == original);
  Json rect{{"kind", "rect"}, {"x", 4}, {"y", 4}, {"w", 10}, {"h", 10}, {"fill", {0, 0, 255}}};
  REQUIRE(commit(Json::array({{{"op", "shape.create"}, {"args", {{"shape", rect}}}}})).ok());
  const Json shape = env.snapshot(doc)["nodes"][2];
  CHECK_EQ(shape["kind"].get<std::string>(), std::string("shape"));
  REQUIRE(commit(Json::array({{{"op", "layer.smart.convert"}, {"target_id", shape["id"]}}})).ok());
  CHECK_EQ(env.snapshot(doc)["nodes"][2]["kind"].get<std::string>(), std::string("smart"));
}

TEST(smart_object_contents_read_back_and_replace) {
  Env env;
  Json snap = env.create(32, 16);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0, Json::array({{{"op", "layer.smart.convert"}, {"target_id", bg}, {"args", Json::object()}}})).ok());
  Call src = env.call("layer.read", {{"document_id", doc}, {"layer_id", bg}, {"channel", "smart_source"}});
  REQUIRE(src.ok());
  CHECK_EQ(src.result()["rect"]["w"].get<int>(), 32);
  CHECK_EQ(src.binary.size, static_cast<std::size_t>(32 * 16 * 4));
  std::vector<std::uint8_t> red(4 * 4 * 4, 0);
  for (std::size_t i = 0; i < red.size(); i += 4) {
    red[i] = 255;
    red[i + 3] = 255;
  }
  const Json replace{{"op", "layer.smart.replace"}, {"target_id", bg}, {"args", {{"w", 4}, {"h", 4}, {"binary_index", 0}}}};
  REQUIRE(env.commit(doc, 1, Json::array({replace}), Json::object(), red).ok());
  const std::vector<std::uint8_t> px = env.read_layer(doc, bg);
  CHECK_EQ(+px[(1 * 32 + 1) * 4 + 0], 255);
  CHECK_EQ(+px[(1 * 32 + 1) * 4 + 1], 0);
  CHECK_EQ(+px[(10 * 32 + 20) * 4 + 3], 0);
  CHECK_EQ(env.commit(doc, 2, Json::array({replace}), Json::object(), std::vector<std::uint8_t>(7, 0)).code(), std::string("INVALID_ARGUMENT"));
  Call raster = env.call("layer.read", {{"document_id", doc}, {"layer_id", "nope"}, {"channel", "smart_source"}});
  CHECK(!raster.ok());
}
