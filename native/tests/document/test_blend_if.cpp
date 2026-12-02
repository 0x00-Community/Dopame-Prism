#include "harness.hpp"
#include "service_env.hpp"

#include "editor/document/args/blend_if_args.hpp"
#include "editor/operators/composite/blend_if.hpp"

#include <array>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

struct Doc {
  Env &env;
  std::string id;
  std::uint64_t rev = 0;

  Call commit(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }

  Json nodes() { return env.snapshot(id)["nodes"]; }

  std::string add(const std::string &name) {
    CHECK(commit({{{"op", "layer.create"}, {"args", {{"name", name}, {"index", nodes().size()}}}}}).ok());
    return nodes().back()["id"];
  }
};

Json column(const std::string &layer, int x, std::array<int, 4> c) {
  return {{"op", "fill.apply"},
          {"target_id", layer},
          {"args", {{"color", {c[0], c[1], c[2], c[3]}}, {"rect", {{"x", x}, {"y", 0}, {"w", 1}, {"h", 1}}}}}};
}

Json set_blend_if(const std::string &layer, Json spec) {
  return {{"op", "layer.blend_if.set"}, {"target_id", layer}, {"args", {{"blend_if", std::move(spec)}}}};
}

std::vector<std::array<int, 3>> rgb_row(const std::vector<std::uint8_t> &px) {
  std::vector<std::array<int, 3>> out;
  for (std::size_t i = 0; i + 3 < px.size(); i += 4) {
    out.push_back({px[i], px[i + 1], px[i + 2]});
  }
  return out;
}

bool same(const std::vector<std::array<int, 3>> &got, const std::vector<std::array<int, 3>> &want) {
  if (got.size() != want.size()) {
    std::fprintf(stderr, "size %zu want %zu\n", got.size(), want.size());
    return false;
  }
  bool ok = true;
  for (std::size_t i = 0; i < got.size(); ++i) {
    if (got[i] != want[i]) {
      std::fprintf(stderr, "x=%zu got %d %d %d want %d %d %d\n", i, got[i][0], got[i][1], got[i][2], want[i][0],
                   want[i][1], want[i][2]);
      ok = false;
    }
  }
  return ok;
}

}

TEST(blend_if_split_points_count_both_ends_on_8bit_levels) {
  const BlendRange black{10, 19, 255, 255};
  CHECK_EQ(blend_range_weight(black, 9), 0.0f);
  CHECK_EQ(blend_range_weight(black, 10), 0.1f);
  CHECK_EQ(blend_range_weight(black, 14), 0.5f);
  CHECK_EQ(blend_range_weight(black, 19), 1.0f);
  const BlendRange white{0, 0, 140, 160};
  CHECK_EQ(blend_range_weight(white, 152), 9.0f / 21.0f);
  CHECK_EQ(blend_range_weight(white, 140), 1.0f);
  CHECK_EQ(blend_range_weight(white, 160), 1.0f / 21.0f);
  CHECK_EQ(blend_range_weight(white, 161), 0.0f);
  const BlendRange hard{50, 50, 200, 200};
  CHECK_EQ(blend_range_weight(hard, 49), 0.0f);
  CHECK_EQ(blend_range_weight(hard, 50), 1.0f);
  CHECK_EQ(blend_range_weight(hard, 200), 1.0f);
  CHECK_EQ(blend_range_weight(hard, 201), 0.0f);
  CHECK_EQ(blend_range_weight(BlendRange{}, 0), 1.0f);
  CHECK_EQ(blend_range_weight(BlendRange{}, 255), 1.0f);
}

TEST(blend_if_gray_is_photoshops_30_59_11_rounded_half_down) {
  CHECK_EQ(blend_if_gray(66, 0, 0), 20);
  CHECK_EQ(blend_if_gray(65, 0, 0), 19);
  CHECK_EQ(blend_if_gray(0, 0, 251), 28);
  CHECK_EQ(blend_if_gray(0, 0, 250), 27);
  CHECK_EQ(blend_if_gray(123, 126, 151), 128);
  CHECK_EQ(blend_if_gray(120, 129, 149), 128);
  CHECK_EQ(blend_if_gray(255, 255, 255), 255);
  CHECK_EQ(blend_if_gray(7, 7, 7), 7);
}

TEST(blend_if_underlying_gray_split_handles_fade_the_layer_exactly) {
  Env env;
  Doc d{env, env.create(9, 1)["document_id"]};
  const std::string under = d.add("Under");
  const std::string top = d.add("Top");
  const int values[9] = {99, 100, 110, 120, 150, 200, 205, 210, 211};
  Json ops = Json::array();
  for (int x = 0; x < 9; ++x) {
    ops.push_back(column(under, x, {values[x], values[x], values[x], 255}));
    ops.push_back(column(top, x, {0, 0, 0, 255}));
  }
  ops.push_back(set_blend_if(top, {{"gray", {{"under", {100, 120, 200, 210}}}}}));
  REQUIRE(d.commit(ops).ok());
  const std::vector<int> want = {99, 95, 52, 0, 0, 0, 93, 191, 211};
  std::vector<std::array<int, 3>> rows;
  for (int v : want) {
    rows.push_back({v, v, v});
  }
  CHECK(same(rgb_row(env.read_composite(d.id)), rows));
  CHECK_EQ(d.nodes()[2]["blend_if"]["gray"]["under"].dump(), std::string("[100,120,200,210]"));
  CHECK(!d.nodes()[1].contains("blend_if"));

  REQUIRE(d.commit({{{"op", "layer.opacity.set"}, {"target_id", top}, {"args", {{"opacity", 0.5}}}}}).ok());
  const std::vector<int> half = {99, 98, 81, 60, 75, 100, 149, 200, 211};
  rows.clear();
  for (int v : half) {
    rows.push_back({v, v, v});
  }
  CHECK(same(rgb_row(env.read_composite(d.id)), rows));

  REQUIRE(d.commit({set_blend_if(top, nullptr)}).ok());
  CHECK(!d.nodes()[2].contains("blend_if"));
}

TEST(blend_if_this_layer_channels_and_gray) {
  Env env;
  Doc d{env, env.create(7, 1)["document_id"]};
  const std::string top = d.add("Top");
  REQUIRE(d.commit({column(top, 0, {49, 0, 0, 255}), column(top, 1, {55, 0, 0, 255}),
                    column(top, 2, {60, 0, 0, 255}), column(top, 3, {0, 0, 250, 255}),
                    column(top, 4, {0, 0, 251, 255}), column(top, 5, {80, 200, 0, 255}),
                    column(top, 6, {80, 201, 0, 255}),
                    set_blend_if(top, {{"red", {{"this", {50, 60, 255, 255}}}}})})
              .ok());
  CHECK(same(rgb_row(env.read_composite(d.id)),
             {{255, 255, 255}, {146, 116, 116}, {60, 0, 0}, {255, 255, 255}, {255, 255, 255}, {80, 200, 0},
              {80, 201, 0}}));
  REQUIRE(d.commit({set_blend_if(top, {{"gray", {{"this", {28, 28, 255, 255}}}}})}).ok());
  const auto gray = rgb_row(env.read_composite(d.id));
  CHECK((gray[3] == std::array<int, 3>{255, 255, 255}));
  CHECK((gray[4] == std::array<int, 3>{0, 0, 251}));
  REQUIRE(d.commit({set_blend_if(top, {{"green", {{"this", {0, 0, 200, 200}}}}, {"blue", {{"this", {0, 0, 250, 250}}}}})})
              .ok());
  const auto gb = rgb_row(env.read_composite(d.id));
  CHECK((gb[3] == std::array<int, 3>{0, 0, 250}));
  CHECK((gb[4] == std::array<int, 3>{255, 255, 255}));
  CHECK((gb[5] == std::array<int, 3>{80, 200, 0}));
  CHECK((gb[6] == std::array<int, 3>{255, 255, 255}));
}

TEST(blend_if_underlying_channels_groups_and_merge_down) {
  Env env;
  Doc d{env, env.create(4, 1)["document_id"]};
  const std::string under = d.add("Under");
  const std::string top = d.add("Top");
  REQUIRE(d.commit({column(under, 0, {255, 0, 0, 255}), column(under, 1, {0, 255, 0, 255}),
                    column(under, 2, {0, 0, 255, 255}), column(under, 3, {255, 255, 255, 255}),
                    column(top, 0, {0, 0, 0, 255}), column(top, 1, {0, 0, 0, 255}), column(top, 2, {0, 0, 0, 255}),
                    column(top, 3, {0, 0, 0, 255}),
                    set_blend_if(top, {{"green", {{"under", {0, 0, 128, 128}}}}})})
              .ok());
  const std::vector<std::array<int, 3>> want = {{0, 0, 0}, {0, 255, 0}, {0, 0, 0}, {255, 255, 255}};
  CHECK(same(rgb_row(env.read_composite(d.id)), want));

  REQUIRE(d.commit({set_blend_if(top, nullptr)}).ok());
  REQUIRE(d.commit({{{"op", "layer.group"}, {"target_id", top}, {"args", {{"name", "G"}}}}}).ok());
  std::string g;
  for (const Json &n : d.nodes()) {
    if (n["kind"] == "group") {
      g = n["id"];
    }
  }
  REQUIRE(!g.empty());
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", g}, {"args", {{"mode", "normal"}}}},
                    set_blend_if(g, {{"green", {{"under", {0, 0, 128, 128}}}}})})
              .ok());
  CHECK(same(rgb_row(env.read_composite(d.id)), want));
  REQUIRE(d.commit({{{"op", "layer.blend.set"}, {"target_id", g}, {"args", {{"mode", "pass-through"}}}}}).ok());
  CHECK(same(rgb_row(env.read_composite(d.id)), want));
  REQUIRE(d.commit({{{"op", "layer.ungroup"}, {"target_id", g}}}).ok());

  REQUIRE(d.commit({set_blend_if(top, {{"blue", {{"under", {0, 0, 128, 128}}}}})}).ok());
  const auto before = env.read_composite(d.id);
  CHECK(same(rgb_row(before), {{0, 0, 0}, {0, 0, 0}, {0, 0, 255}, {255, 255, 255}}));
  REQUIRE(d.commit({{{"op", "layer.merge_down"}, {"target_id", top}}}).ok());
  CHECK(env.read_composite(d.id) == before);
}

TEST(blend_if_rejects_bad_ranges_and_round_trips_psd_and_journal) {
  Env env;
  Doc d{env, env.create(4, 1)["document_id"]};
  const std::string top = d.add("Top");
  CHECK_EQ(d.commit({set_blend_if(top, {{"gray", {{"this", {20, 10, 255, 255}}}}})}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({set_blend_if(top, {{"grey", {{"this", {0, 0, 255, 255}}}}})}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(d.commit({set_blend_if(top, {{"red", {{"this", {0, 0, 255, 256}}}}})}).code(),
           std::string("INVALID_ARGUMENT"));
  Json spec{{"gray", {{"this", {0, 30, 200, 255}}, {"under", {5, 5, 240, 250}}}},
            {"red", {{"under", {10, 20, 255, 255}}}},
            {"blue", {{"this", {0, 0, 100, 140}}}}};
  REQUIRE(d.commit({column(top, 0, {10, 120, 230, 255}), column(top, 1, {120, 60, 30, 200}), set_blend_if(top, spec)})
              .ok());
  const Json stored = d.nodes()[1]["blend_if"];
  CHECK_EQ(stored, blend_if_json(parse_blend_if(spec)));

  std::uint8_t bytes[40];
  blend_if_to_psd(parse_blend_if(spec), bytes);
  CHECK_EQ(int(bytes[0]), 0);
  CHECK_EQ(int(bytes[1]), 30);
  CHECK_EQ(int(bytes[2]), 200);
  CHECK_EQ(int(bytes[3]), 255);
  CHECK_EQ(int(bytes[4]), 5);
  CHECK_EQ(int(bytes[8 + 4 + 1]), 20);
  CHECK_EQ(int(bytes[24 + 3]), 140);
  CHECK_EQ(int(bytes[32 + 3]), 255);
  CHECK(blend_if_from_psd(bytes, 40) == parse_blend_if(spec));

  Call out = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(out.ok());
  Call back = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(back.ok());
  CHECK_EQ(back.result()["nodes"][1]["blend_if"], stored);
  CHECK(env.read_composite(back.result()["document_id"]) == env.read_composite(d.id));
}
