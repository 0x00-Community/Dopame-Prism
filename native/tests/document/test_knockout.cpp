#include "harness.hpp"
#include "journal_stack.hpp"
#include "service_env.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <array>
#include <cstdlib>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;
using Rgba = std::array<int, 4>;

PsdRows solid(int w, Rgba c) {
  return [w, c](int, int rows, std::uint8_t *dst, std::size_t stride) {
    for (int r = 0; r < rows; ++r) {
      for (int x = 0; x < w; ++x) {
        for (int k = 0; k < 4; ++k) {
          dst[static_cast<std::size_t>(r) * stride + static_cast<std::size_t>(x) * 4 + static_cast<std::size_t>(k)] =
              static_cast<std::uint8_t>(c[static_cast<std::size_t>(k)]);
        }
      }
    }
  };
}

// Background (cyan, no transparency channel), Red, and Blue at Fill 128 with deep knockout.
Bytes knockout_psd(int side) {
  ThreadPool pool{2};
  PsdOutLayer bg;
  bg.name = "Background";
  bg.rect = IRect{0, 0, side, side};
  bg.rgba = solid(side, {0, 255, 255, 255});
  bg.background = true;
  PsdOutLayer red;
  red.name = "Red";
  red.rect = bg.rect;
  red.rgba = solid(side, {255, 0, 0, 255});
  PsdOutLayer blue;
  blue.name = "Blue";
  blue.rect = bg.rect;
  blue.rgba = solid(side, {0, 0, 255, 255});
  blue.fill = 128;
  blue.blocks.push_back({"knko", {2, 0, 0, 0}});
  Bytes out;
  write_psd(side, side, {bg, red, blue}, solid(side, {0, 127, 255, 255}),
            [&out](const std::uint8_t *data, std::size_t size) { out.insert(out.end(), data, data + size); }, pool);
  return out;
}

bool near(const std::vector<std::uint8_t> &px, Rgba want) {
  if (px.size() < 4) {
    return false;
  }
  for (std::size_t k = 0; k < 4; ++k) {
    if (std::abs(int(px[k]) - want[k]) > 1) {
      std::fprintf(stderr, "  got %d %d %d %d want %d %d %d %d\n", px[0], px[1], px[2], px[3], want[0], want[1],
                   want[2], want[3]);
      return false;
    }
  }
  return true;
}

struct Doc {
  Env &env;
  std::string id;
  std::uint64_t rev = 0;

  bool commit(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  }

  std::string code(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    return c.ok() ? "OK" : c.code();
  }

  Json nodes() { return env.snapshot(id)["nodes"]; }

  std::vector<std::uint8_t> pixel() { return env.read_composite(id); }
};

Json op(const std::string &name, const std::string &target, Json args) {
  return Json::array({{{"op", name}, {"target_id", target}, {"args", std::move(args)}}});
}

}

TEST(knockout_reads_writes_and_knocks_out_to_the_background_layer) {
  Env env;
  const Bytes psd = knockout_psd(8);
  const std::string asset = env.upload(psd);
  REQUIRE(!asset.empty());
  Call opened = env.call("document.open", {{"asset_id", asset}});
  REQUIRE(opened.ok());
  Doc d{env, opened.result()["document_id"], opened.result()["revision"]};
  Json nodes = d.nodes();
  REQUIRE(nodes.size() == 3);
  CHECK(nodes[0].value("background", false));
  CHECK(!nodes[1].contains("knockout"));
  CHECK_EQ(nodes[2]["knockout"].get<std::string>(), std::string("deep"));
  // Deep at the top level knocks out to the Background: cyan, then blue at Fill 128 over it; the red layer is gone.
  const Rgba knocked{0, 127, 255, 255};
  CHECK(near(d.pixel(), knocked));
  const std::string blue = nodes[2]["id"];
  REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "none"}})));
  CHECK(near(d.pixel(), {127, 0, 128, 255}));
  CHECK(!d.nodes()[2].contains("knockout"));
  REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "shallow"}})));
  CHECK(near(d.pixel(), knocked));
  CHECK_EQ(d.code(op("layer.knockout.set", blue, {{"knockout", "medium"}})), std::string("INVALID_ARGUMENT"));
  REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "deep"}})));

  Call out = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(out.ok());
  CHECK(out.result()["export_report"]["degraded"].empty());
  const Bytes file = env.download(out.result());
  ThreadPool pool{2};
  PsdDocument back;
  std::string error;
  REQUIRE(read_psd(file.data(), file.size(), back, error, pool));
  REQUIRE(back.layers.size() == 3);
  CHECK(!back.layers[0].transparency);
  CHECK(back.layers[1].transparency);
  int knko = -1;
  for (const PsdBlock &b : back.layers[2].kept) {
    if (b.key == "knko" && !b.data.empty()) {
      knko = b.data[0];
    }
  }
  CHECK_EQ(knko, 2);
  Call again = env.call("document.open", {{"asset_id", out.result()["asset_id"]}});
  REQUIRE(again.ok());
  CHECK(again.result()["nodes"][0].value("background", false));
  CHECK(near(env.read_composite(again.result()["document_id"]), knocked));

  // After a restart the journal brings back both the Background flag and the knockout.
  test_support::JournalStack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", d.id}});
  REQUIRE(rec.ok());
  CHECK(rec.result()["nodes"][0].value("background", false));
  CHECK_EQ(rec.result()["nodes"][2]["knockout"].get<std::string>(), std::string("deep"));
  Call px = second.call("composite.read", {{"document_id", rec.result()["document_id"]}});
  CHECK(near(std::vector<std::uint8_t>(px.binary.bytes(), px.binary.bytes() + px.binary.size), knocked));

  // A Background at 50 % opacity is written as a normal layer; the export says the knockout target changes.
  REQUIRE(d.commit(op("layer.opacity.set", nodes[0]["id"], {{"opacity", 0.5}})));
  Call changed = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(changed.ok());
  bool told = false;
  for (const Json &line : changed.result()["export_report"]["degraded"]) {
    told = told || line.get<std::string>().find("Background layer") != std::string::npos;
  }
  CHECK(told);
}

TEST(knockout_targets_follow_the_parent_and_the_nearest_isolated_group) {
  Env env;
  Json snap = env.create(8, 8);
  Doc d{env, snap["document_id"]};
  auto add = [&](const std::string &name, Rgba c) -> std::string {
    const bool made = d.commit(Json::array(
        {{{"op", "layer.create"}, {"args", {{"name", name}, {"fill", {c[0], c[1], c[2], c[3]}}, {"index", d.nodes().size()}}}}}));
    CHECK(made);
    return made ? d.nodes().back()["id"].get<std::string>() : std::string();
  };
  add("Red", {255, 0, 0, 255});
  const std::string green = add("Green", {0, 255, 0, 255});
  const std::string blue = add("Blue", {0, 0, 255, 255});
  REQUIRE(d.commit(op("layer.group", green, {{"name", "G"}})));
  std::string g;
  for (const Json &n : d.nodes()) {
    if (n["kind"] == "group") {
      g = n["id"];
    }
  }
  REQUIRE(!g.empty());
  REQUIRE(d.commit(op("layer.move", blue, {{"parent", g}, {"index", 1}})));
  REQUIRE(d.commit(op("layer.fill.set", blue, {{"fill", 0.5}})));
  // No knockout: blue at Fill 50 % over green.
  CHECK(near(d.pixel(), {0, 127, 127, 255}));
  // Shallow in a pass-through group: the target is the backdrop where the group starts (red).
  REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "shallow"}})));
  CHECK(near(d.pixel(), {127, 0, 127, 255}));
  // Deep with no isolated group above and no Background layer: the target is transparency.
  REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "deep"}})));
  CHECK(near(d.pixel(), {0, 0, 255, 128}));
  // In an isolated group both knock out to the group's (empty) start; the group then lands on red.
  REQUIRE(d.commit(op("layer.blend.set", g, {{"mode", "normal"}})));
  CHECK(near(d.pixel(), {127, 0, 127, 255}));
  REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "shallow"}})));
  CHECK(near(d.pixel(), {127, 0, 127, 255}));
  // A knockout group: its content replaces everything below it down to the target.
  REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "none"}})));
  REQUIRE(d.commit(op("layer.knockout.set", g, {{"knockout", "deep"}})));
  CHECK(near(d.pixel(), {0, 127, 127, 255}));
  REQUIRE(d.commit(op("layer.fill.set", g, {{"fill", 0.5}})));
  CHECK(near(d.pixel(), {0, 127, 127, 128}));
}

TEST(knockout_keeps_out_of_pass_through_clipping_bases_at_any_depth) {
  Env env;
  Json snap = env.create(8, 8);
  Doc d{env, snap["document_id"]};
  auto add = [&](const std::string &name, Json fill) -> std::string {
    Json args{{"name", name}, {"index", d.nodes().size()}};
    if (!fill.is_null()) {
      args["fill"] = fill;
    }
    const bool made = d.commit(Json::array({{{"op", "layer.create"}, {"args", args}}}));
    CHECK(made);
    return made ? d.nodes().back()["id"].get<std::string>() : std::string();
  };
  const std::string red = add("Red", {255, 0, 0, 255});
  const std::string blue = add("Blue", {0, 0, 255, 255});
  auto group_of = [&](const std::string &child) {
    for (const Json &n : d.nodes()) {
      if (n["id"] == child) {
        return n.value("parent_id", std::string());
      }
    }
    return std::string();
  };
  REQUIRE(d.commit(op("layer.group", red, {{"name", "I"}, {"with", Json::array({blue})}})));
  const std::string inner = group_of(red);
  REQUIRE(!inner.empty());
  REQUIRE(d.commit(op("layer.move", blue, {{"parent", inner}, {"index", 1}})));
  REQUIRE(d.commit(op("layer.blend.set", inner, {{"mode", "normal"}})));
  REQUIRE(d.commit(op("layer.group", inner, {{"name", "P"}})));
  REQUIRE(!group_of(inner).empty());
  REQUIRE(d.commit(op("layer.fill.set", blue, {{"fill", 0.0}})));
  REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "deep"}})));
  // P is an ordinary pass-through group: deep in the isolated group I knocks a hole through red (white shows).
  CHECK(near(d.pixel(), {255, 255, 255, 255}));
  // An empty clipped layer above P makes P a pass-through clipping base: nothing inside it knocks out.
  const std::string clip = add("Clip", nullptr);
  REQUIRE(d.commit(op("layer.clip.set", clip, {{"clipped", true}})));
  CHECK(near(d.pixel(), {255, 0, 0, 255}));
}

TEST(knockout_is_baked_as_none_by_merge_down_at_both_depths) {
  for (const int depth : {8, 16}) {
    Env env;
    Json snap = env.create(8, 8);
    Doc d{env, snap["document_id"]};
    if (depth == 16) {
      REQUIRE(d.commit(op("image.mode", "", {{"depth", 16}})));
    }
    REQUIRE(d.commit(Json::array(
        {{{"op", "layer.create"}, {"args", {{"name", "Blue"}, {"fill", {0, 0, 255, 255}}, {"index", 1}}}}})));
    const std::string blue = d.nodes().back()["id"];
    REQUIRE(d.commit(op("layer.fill.set", blue, {{"fill", 0.0}})));
    REQUIRE(d.commit(op("layer.knockout.set", blue, {{"knockout", "deep"}})));
    // Deep with no Background layer knocks a hole through the white layer.
    CHECK(near(d.pixel(), {0, 0, 0, 0}));
    // Merging cannot keep a target that lies outside the pair, so the merge bakes the knockout as none: white.
    REQUIRE(d.commit(op("layer.merge_down", blue, Json::object())));
    std::printf("    %d-bit merge down: %d %d %d %d\n", depth, d.pixel()[0], d.pixel()[1], d.pixel()[2], d.pixel()[3]);
    CHECK(near(d.pixel(), {255, 255, 255, 255}));
  }
}
