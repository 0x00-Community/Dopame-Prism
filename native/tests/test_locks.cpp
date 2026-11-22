#include "harness.hpp"
#include "service_env.hpp"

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

  Json nodes() { return env.call("document.snapshot", {{"document_id", id}}).result()["nodes"]; }

  std::array<int, 4> px(const std::string &layer, int x, int y) {
    Call c = env.call("layer.read",
                      {{"document_id", id}, {"layer_id", layer}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    const std::uint8_t *p = c.binary.bytes();
    return {p[0], p[1], p[2], p[3]};
  }

  std::string new_layer(const char *name) {
    Call c = commit({{{"op", "layer.create"}, {"args", {{"name", name}}}}});
    return nodes().back()["id"];
  }

  Call locks(const std::string &layer, Json args) {
    return commit({{{"op", "layer.locks.set"}, {"target_id", layer}, {"args", std::move(args)}}});
  }
};

Json rect(int x, int y, int w, int h) { return {{"x", x}, {"y", y}, {"w", w}, {"h", h}}; }

Json fill(const std::string &layer, std::array<int, 4> color, Json r = nullptr) {
  Json args{{"color", {color[0], color[1], color[2], color[3]}}};
  if (!r.is_null()) {
    args["rect"] = std::move(r);
  }
  return {{{"op", "fill.apply"}, {"target_id", layer}, {"args", args}}};
}

Json op(const char *name, const std::string &layer, Json args = Json::object()) {
  return {{{"op", name}, {"target_id", layer}, {"args", std::move(args)}}};
}

const std::string kInvalid = "INVALID_ARGUMENT";

}

TEST(locks_transparent_pixels_keep_alpha_exactly) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  const std::string l = d.new_layer("Art");
  REQUIRE(d.commit(fill(l, {200, 0, 0, 255}, rect(10, 10, 20, 20))).ok());
  REQUIRE(d.commit(fill(l, {0, 200, 0, 128}, rect(40, 10, 10, 10))).ok());
  REQUIRE(d.locks(l, {{"transparent", true}}).ok());
  Json n = d.nodes().back();
  CHECK_EQ(n["locks"], Json({{"transparent", true}, {"pixels", false}, {"position", false}, {"all", false}}));

  // An opaque fill of the whole canvas recolours what is there and nothing else.
  REQUIRE(d.commit(fill(l, {0, 0, 255, 255})).ok());
  CHECK(d.px(l, 15, 15) == (std::array<int, 4>{0, 0, 255, 255}));
  CHECK(d.px(l, 45, 15) == (std::array<int, 4>{0, 0, 255, 128}));
  CHECK_EQ(d.px(l, 5, 5)[3], 0);
  CHECK_EQ(d.px(l, 35, 15)[3], 0);
  CHECK_EQ(d.nodes().back()["bounds"], Json({{"x", 10}, {"y", 10}, {"w", 40}, {"h", 20}}));

  // A brush stroke across the edge paints inside only.
  Json dabs = Json::array();
  for (int x = 0; x < 64; x += 2) {
    dabs.push_back(x + 0.5);
    dabs.push_back(20.5);
  }
  REQUIRE(d.commit(op("stroke.apply", l,
                      {{"tool", "brush"}, {"dabs", dabs}, {"size", 6}, {"hardness", 1.0}, {"color", {255, 255, 0}}}))
              .ok());
  CHECK(d.px(l, 20, 20) == (std::array<int, 4>{255, 255, 0, 255}));
  CHECK_EQ(d.px(l, 5, 20)[3], 0);
  CHECK_EQ(d.px(l, 45, 18)[3], 128);

  // A blur may spread colour but not coverage.
  REQUIRE(d.commit(op("filter.apply", l, {{"kind", "gaussian_blur"}, {"radius", 4}})).ok());
  CHECK_EQ(d.px(l, 9, 15)[3], 0);
  CHECK_EQ(d.px(l, 10, 15)[3], 255);
  CHECK_EQ(d.px(l, 45, 15)[3], 128);

  // Erasing and clearing would change transparency.
  CHECK_EQ(d.commit(op("stroke.apply", l, {{"tool", "eraser"}, {"dabs", {15.5, 15.5}}, {"size", 4}})).code(), kInvalid);
  CHECK_EQ(d.commit(op("pixels.clear", l)).code(), kInvalid);

  // Unlocked again, the same fill covers the canvas.
  REQUIRE(d.locks(l, Json::object()).ok());
  REQUIRE(d.commit(fill(l, {9, 9, 9, 255})).ok());
  CHECK(d.px(l, 5, 5) == (std::array<int, 4>{9, 9, 9, 255}));
}

TEST(locks_pixels_position_and_all_refuse_their_ops) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  const std::string l = d.new_layer("A");
  REQUIRE(d.commit(fill(l, {200, 0, 0, 255}, rect(10, 10, 20, 20))).ok());

  REQUIRE(d.locks(l, {{"pixels", true}}).ok());
  CHECK_EQ(d.commit(fill(l, {0, 0, 0, 255})).code(), kInvalid);
  CHECK_EQ(
      d.commit(op("stroke.apply", l, {{"tool", "brush"}, {"dabs", {15.5, 15.5}}, {"size", 4}, {"color", {0, 0, 0}}}))
          .code(),
      kInvalid);
  CHECK_EQ(d.commit(op("filter.apply", l, {{"kind", "gaussian_blur"}, {"radius", 2}})).code(), kInvalid);
  CHECK_EQ(d.commit(op("adjust.apply", l, {{"kind", "invert"}})).code(), kInvalid);
  CHECK(d.commit(op("layer.translate", l, {{"dx", 1}, {"dy", 0}})).ok());
  CHECK(d.commit(op("layer.opacity.set", l, {{"opacity", 0.5}})).ok());
  CHECK(d.px(l, 11, 10)[3] == 255);

  REQUIRE(d.locks(l, {{"position", true}}).ok());
  CHECK_EQ(d.commit(op("layer.translate", l, {{"dx", 1}, {"dy", 0}})).code(), kInvalid);
  CHECK_EQ(d.commit(op("layer.transform", l, {{"matrix", {2, 0, 0, 2, 0, 0}}, {"resample", "bilinear"}})).code(),
           kInvalid);
  CHECK(d.commit(fill(l, {0, 0, 200, 255}, rect(0, 0, 4, 4))).ok());

  REQUIRE(d.locks(l, {{"all", true}, {"pixels", true}}).ok());
  CHECK_EQ(d.nodes().back()["locks"],
           Json({{"transparent", false}, {"pixels", true}, {"position", false}, {"all", true}}));
  CHECK_EQ(d.commit(op("layer.opacity.set", l, {{"opacity", 1.0}})).code(), kInvalid);
  CHECK_EQ(d.commit(op("layer.blend.set", l, {{"mode", "multiply"}})).code(), kInvalid);
  CHECK_EQ(d.commit(op("layer.fill.set", l, {{"fill", 0.5}})).code(), kInvalid);
  CHECK_EQ(d.commit(op("layer.style.set", l, {{"style", {{"stroke", {{"size", 2}}}}}})).code(), kInvalid);
  CHECK_EQ(d.commit(op("mask.add", l)).code(), kInvalid);
  CHECK_EQ(d.commit(op("layer.translate", l, {{"dx", 1}, {"dy", 0}})).code(), kInvalid);
  CHECK_EQ(d.commit(fill(l, {0, 0, 0, 255})).code(), kInvalid);
  CHECK(d.commit(op("layer.rename", l, {{"name", "Locked"}})).ok());
  CHECK(d.commit(op("layer.visibility.set", l, {{"visible", false}})).ok());
  CHECK_EQ(d.commit(op("layer.locks.set", l, {{"all", "yes"}})).code(), kInvalid);

  // A refused op in a batch rolls back the ops before it.
  const std::uint64_t rev = d.rev;
  CHECK_EQ(d.commit({{{"op", "layer.rename"}, {"target_id", l}, {"args", {{"name", "X"}}}},
                     {{"op", "layer.opacity.set"}, {"target_id", l}, {"args", {{"opacity", 0.2}}}}})
               .code(),
           kInvalid);
  CHECK_EQ(d.rev, rev);
  CHECK_EQ(d.nodes().back()["name"].get<std::string>(), std::string("Locked"));

  // Locking is undoable like any other change.
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  REQUIRE(env.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.rev}}).ok());
  ++d.rev;
  CHECK_EQ(d.nodes().back()["locks"]["all"].get<bool>(), false);
  CHECK_EQ(d.nodes().back()["locks"]["position"].get<bool>(), true);
}

TEST(locks_on_a_group_cover_its_layers_and_merge_down_respects_the_target) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  const std::string a = d.new_layer("A");
  const std::string b = d.new_layer("B");
  REQUIRE(d.commit(fill(a, {200, 0, 0, 255}, rect(0, 0, 8, 8))).ok());
  REQUIRE(d.commit(fill(b, {0, 200, 0, 255}, rect(4, 4, 8, 8))).ok());

  REQUIRE(d.locks(a, {{"pixels", true}}).ok());
  CHECK_EQ(d.commit(op("layer.merge_down", b)).code(), kInvalid);
  REQUIRE(d.locks(a, Json::object()).ok());

  REQUIRE(d.commit(op("layer.group", b, {{"name", "G"}})).ok());
  const std::string g = d.nodes().back()["id"];
  REQUIRE(d.locks(g, {{"position", true}, {"pixels", true}}).ok());
  CHECK_EQ(d.commit(op("layer.translate", b, {{"dx", 1}, {"dy", 0}})).code(), kInvalid);
  CHECK_EQ(d.commit(fill(b, {0, 0, 0, 255})).code(), kInvalid);
  CHECK(d.commit(op("layer.translate", a, {{"dx", 1}, {"dy", 0}})).ok());

  // Moving the group checks the locks of everything inside it.
  REQUIRE(d.locks(g, Json::object()).ok());
  REQUIRE(d.locks(b, {{"position", true}}).ok());
  CHECK_EQ(d.commit(op("layer.translate", g, {{"dx", 1}, {"dy", 0}})).code(), kInvalid);
  REQUIRE(d.commit(op("mask.add", b)).ok());
  REQUIRE(d.locks(b, {{"all", true}}).ok());
  CHECK_EQ(d.commit(op("mask.enable", b, {{"enabled", false}})).code(), kInvalid);
  CHECK_EQ(
      d.commit({{{"op", "fill.apply"}, {"target_id", b}, {"args", {{"channel", "mask"}, {"color", {0, 0, 0, 255}}}}}})
          .code(),
      kInvalid);
}

TEST(locks_round_trip_through_psd) {
  Env env;
  Json snap = env.create(32, 32);
  Doc d{env, snap["document_id"]};
  const std::string a = d.new_layer("A");
  const std::string b = d.new_layer("B");
  REQUIRE(d.commit(fill(a, {200, 0, 0, 255}, rect(0, 0, 8, 8))).ok());
  REQUIRE(d.commit(fill(b, {0, 200, 0, 255}, rect(4, 4, 8, 8))).ok());
  REQUIRE(d.locks(a, {{"transparent", true}, {"position", true}}).ok());
  REQUIRE(d.locks(b, {{"all", true}}).ok());
  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "psd"}});
  REQUIRE(exported.ok());
  std::vector<std::uint8_t> file;
  const std::size_t size = exported.result()["size"];
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", exported.result()["asset_id"]}, {"offset", at}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  Call begun = env.call("asset.begin", {{"name", "l.psd"}, {"size", file.size()}});
  const std::string asset = begun.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", asset}, {"offset", 0}}, file);
  env.call("asset.commit", {{"asset_id", asset}});
  Call opened = env.call("document.open", {{"asset_id", asset}});
  REQUIRE(opened.ok());
  const Json nodes = opened.result()["nodes"];
  REQUIRE(nodes.size() == 3);
  CHECK_EQ(nodes[0]["locks"]["pixels"].get<bool>(), false);
  CHECK_EQ(nodes[1]["locks"], Json({{"transparent", true}, {"pixels", false}, {"position", true}, {"all", false}}));
  CHECK_EQ(nodes[2]["locks"], Json({{"transparent", false}, {"pixels", false}, {"position", false}, {"all", true}}));
}
