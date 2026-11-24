#include "harness.hpp"
#include "service_env.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

struct Doc {
  Env &env;
  std::string id;
  std::uint64_t rev = 0;
  std::string layer = "";

  Call commit(Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }

  Call undo() {
    Call c = env.call("edit.undo", {{"document_id", id}, {"expected_revision", rev}});
    if (c.ok()) {
      ++rev;
    }
    return c;
  }

  Json snapshot() { return env.call("document.snapshot", {{"document_id", id}}).result(); }

  // The whole canvas, one byte per pixel: the selection (0 when there is none) or a channel.
  Bytes selection() {
    Json snap = snapshot();
    const int w = snap["width"];
    const int h = snap["height"];
    Bytes out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    Call c = env.call("selection.read", {{"document_id", id}, {"rect", {{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}}});
    if (c.binary.size == out.size()) {
      out.assign(c.binary.bytes(), c.binary.bytes() + c.binary.size);
    }
    return out;
  }

  Bytes channel(const std::string &channel_id) {
    Call c = env.call("channel.read", {{"document_id", id}, {"channel_id", channel_id}});
    return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  }
};

Json op(const char *name, Json args = Json::object(), const std::string &target = "") {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Json rect_sel(const char *mode, int x, int y, int w, int h) {
  return op("selection.set", {{"mode", mode},
                              {"shape", {{"kind", "rect"}, {"x", x}, {"y", y}, {"w", w}, {"h", h}}},
                              {"antialias", false},
                              {"feather", 0}});
}

std::size_t count(const Bytes &b, std::uint8_t v) {
  std::size_t n = 0;
  for (std::uint8_t x : b) {
    n += x == v ? 1 : 0;
  }
  return n;
}

const std::string kInvalid = "INVALID_ARGUMENT";

}

TEST(channels_reselect_restores_what_deselect_removed) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  CHECK_EQ(d.commit({op("selection.reselect")}).code(), kInvalid);
  CHECK_EQ(d.snapshot()["can_reselect"].get<bool>(), false);
  REQUIRE(d.commit({rect_sel("replace", 5, 6, 20, 10)}).ok());
  const Bytes before = d.selection();
  REQUIRE(d.commit({op("selection.clear")}).ok());
  CHECK_EQ(count(d.selection(), 0), before.size());
  CHECK_EQ(d.snapshot()["can_reselect"].get<bool>(), true);
  Call re = d.commit({op("selection.reselect")});
  REQUIRE(re.ok());
  CHECK(re.result()["affected"]["selection"].get<bool>());
  CHECK(d.selection() == before);
}

TEST(channels_save_load_combine_rename_delete) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  CHECK_EQ(d.commit({op("channel.save")}).code(), kInvalid);
  REQUIRE(d.commit({rect_sel("replace", 0, 0, 16, 16)}).ok());
  const Bytes a = d.selection();
  Call saved = d.commit({op("channel.save")});
  REQUIRE(saved.ok());
  CHECK(saved.result()["affected"]["channels"].get<bool>());
  Json channels = d.snapshot()["channels"];
  REQUIRE(channels.size() == 1);
  CHECK_EQ(channels[0]["name"].get<std::string>(), std::string("Alpha 1"));
  CHECK_EQ(channels[0]["quick_mask"].get<bool>(), false);
  const std::string c1 = channels[0]["id"];
  CHECK(d.channel(c1) == a);

  // A second channel, then the second rect added into the first.
  REQUIRE(d.commit({rect_sel("replace", 32, 16, 16, 16)}).ok());
  REQUIRE(d.commit({op("channel.save", {{"name", "Box"}})}).ok());
  CHECK_EQ(d.snapshot()["channels"][1]["name"].get<std::string>(), std::string("Box"));
  REQUIRE(d.commit({op("channel.save", {{"channel_id", c1}, {"mode", "add"}})}).ok());
  CHECK_EQ(count(d.channel(c1), 255), static_cast<std::size_t>(2 * 16 * 16));
  CHECK_EQ(d.commit({op("channel.save", {{"mode", "add"}})}).code(), kInvalid);

  // Load: replace, then intersect with the inverse of Box.
  REQUIRE(d.commit({op("selection.clear")}).ok());
  REQUIRE(d.commit({op("selection.load", {{"channel_id", c1}})}).ok());
  CHECK_EQ(count(d.selection(), 255), static_cast<std::size_t>(2 * 16 * 16));
  const std::string box = d.snapshot()["channels"][1]["id"];
  REQUIRE(d.commit({op("selection.load", {{"channel_id", box}, {"invert", true}, {"mode", "intersect"}})}).ok());
  CHECK(d.selection() == a);
  CHECK_EQ(d.commit({op("selection.load", {{"channel_id", "C99"}})}).code(), std::string("NOT_FOUND"));

  REQUIRE(d.commit({op("channel.rename", {{"channel_id", box}, {"name", "Square"}})}).ok());
  CHECK_EQ(d.snapshot()["channels"][1]["name"].get<std::string>(), std::string("Square"));
  CHECK_EQ(d.commit({op("channel.rename", {{"channel_id", box}, {"name", ""}})}).code(), kInvalid);
  REQUIRE(d.commit({op("channel.delete", {{"channel_id", c1}})}).ok());
  CHECK_EQ(d.snapshot()["channels"].size(), static_cast<std::size_t>(1));
  REQUIRE(d.undo().ok());
  REQUIRE(d.snapshot()["channels"].size() == 2);
  CHECK_EQ(count(d.channel(c1), 255), static_cast<std::size_t>(2 * 16 * 16));
  // A new channel takes the first free default name.
  REQUIRE(d.commit({op("channel.delete", {{"channel_id", c1}})}).ok());
  REQUIRE(d.commit({op("channel.save")}).ok());
  CHECK_EQ(d.snapshot()["channels"][1]["name"].get<std::string>(), std::string("Alpha 1"));
}

TEST(channels_quick_mask_paints_the_selection) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  d.layer = snap["nodes"][0]["id"];

  // No selection: the quick mask starts as everything selected; black paint masks.
  REQUIRE(d.commit({op("quickmask.enter")}).ok());
  Json q = d.snapshot()["channels"];
  REQUIRE(q.size() == 1);
  CHECK(q[0]["quick_mask"].get<bool>());
  CHECK_EQ(q[0]["name"].get<std::string>(), std::string("Quick Mask"));
  CHECK_EQ(q[0]["default"].get<int>(), 255);
  CHECK_EQ(d.commit({op("quickmask.enter")}).code(), kInvalid);
  CHECK_EQ(d.commit({op("channel.save")}).code(), kInvalid);
  Call painted = d.commit({op("fill.apply",
                              {{"channel", "alpha"},
                               {"channel_id", "Q"},
                               {"color", {0, 0, 0, 255}},
                               {"rect", {{"x", 0}, {"y", 0}, {"w", 32}, {"h", 48}}}},
                              d.layer)});
  REQUIRE(painted.ok());
  CHECK_EQ(painted.result()["affected"]["channel_rects"][0]["channel_id"].get<std::string>(), std::string("Q"));
  CHECK_EQ(painted.result()["affected"]["channel_rects"][0]["w"].get<int>(), 32);
  // A grey brush dab: half selected where it lands.
  REQUIRE(d.commit({op("stroke.apply",
                       {{"channel", "alpha"},
                        {"channel_id", "Q"},
                        {"tool", "brush"},
                        {"color", {128, 128, 128}},
                        {"size", 6},
                        {"hardness", 1},
                        {"dabs", {48.5, 24.5}}},
                       d.layer)})
              .ok());
  REQUIRE(d.commit({op("quickmask.exit")}).ok());
  CHECK_EQ(d.snapshot()["channels"].size(), static_cast<std::size_t>(0));
  Bytes sel = d.selection();
  CHECK_EQ(sel[10 * 64 + 5], 0);
  CHECK_EQ(sel[10 * 64 + 40], 255);
  CHECK_EQ(sel[24 * 64 + 48], 128);
  CHECK_EQ(d.commit({op("quickmask.exit")}).code(), kInvalid);

  // With a selection: it carries over exactly, and comes back unchanged.
  REQUIRE(d.commit({rect_sel("replace", 8, 8, 20, 20)}).ok());
  const Bytes rect = d.selection();
  REQUIRE(d.commit({op("quickmask.enter")}).ok());
  CHECK_EQ(count(d.selection(), 0), rect.size());
  CHECK(d.channel("Q") == rect);
  CHECK_EQ(d.commit({op("selection.reselect")}).code(), kInvalid);
  REQUIRE(d.commit({op("quickmask.exit")}).ok());
  CHECK(d.selection() == rect);

  // Painting everything black leaves no selection.
  REQUIRE(d.commit({op("quickmask.enter")}).ok());
  REQUIRE(d.commit({op("fill.apply", {{"channel", "alpha"}, {"channel_id", "Q"}, {"color", {0, 0, 0, 255}}}, d.layer)})
              .ok());
  Call none = d.commit({op("quickmask.exit")});
  REQUIRE(none.ok());
  CHECK(none.result()["snapshot"]["selection"].is_null());

  // Ops without an alpha-channel form refuse it.
  REQUIRE(d.commit({op("quickmask.enter")}).ok());
  CHECK_EQ(d.commit({op("pixels.clear", {{"channel", "alpha"}, {"channel_id", "Q"}}, d.layer)}).code(),
           std::string("UNSUPPORTED"));
}

TEST(channels_follow_canvas_and_image_size) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({rect_sel("replace", 0, 0, 16, 16)}).ok());
  REQUIRE(d.commit({op("channel.save")}).ok());
  const std::string c1 = d.snapshot()["channels"][0]["id"];
  REQUIRE(d.commit({op("canvas.resize", {{"width", 80}, {"height", 64}, {"anchor", {1, 1}}})}).ok());
  Bytes ch = d.channel(c1);
  REQUIRE(ch.size() == static_cast<std::size_t>(80 * 64));
  CHECK_EQ(ch[16 * 80 + 16], 255);
  CHECK_EQ(ch[15 * 80 + 15], 0);
  CHECK_EQ(d.selection()[16 * 80 + 16], 255);
  REQUIRE(d.commit({op("image.resize", {{"width", 160}, {"height", 128}, {"resample", "nearest"}})}).ok());
  ch = d.channel(c1);
  REQUIRE(ch.size() == static_cast<std::size_t>(160 * 128));
  CHECK_EQ(count(ch, 255), static_cast<std::size_t>(32 * 32));
}

TEST(channels_create_duplicate_and_paint_an_alpha_channel) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  d.layer = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("channel.create", {{"name", "Spot"}})}).ok());
  Json chs = d.snapshot()["channels"];
  REQUIRE(chs.size() == 1);
  const std::string id = chs[0]["id"];
  CHECK_EQ(chs[0]["name"].get<std::string>(), std::string("Spot"));
  CHECK_EQ(count(d.channel(id), 0), static_cast<std::size_t>(64 * 48));
  REQUIRE(d.commit({op("fill.apply",
                       {{"channel", "alpha"},
                        {"channel_id", id},
                        {"color", {255, 255, 255, 255}},
                        {"rect", {{"x", 0}, {"y", 0}, {"w", 16}, {"h", 48}}}},
                       d.layer)})
              .ok());
  CHECK_EQ(count(d.channel(id), 255), static_cast<std::size_t>(16 * 48));
  REQUIRE(d.commit({op("channel.duplicate", {{"channel_id", id}})}).ok());
  chs = d.snapshot()["channels"];
  REQUIRE(chs.size() == 2);
  CHECK_EQ(chs[1]["name"].get<std::string>(), std::string("Spot copy"));
  CHECK(d.channel(chs[1]["id"]) == d.channel(id));
  REQUIRE(d.commit({op("channel.create", {{"fill", "white"}})}).ok());
  CHECK_EQ(count(d.channel(d.snapshot()["channels"][2]["id"]), 255), static_cast<std::size_t>(64 * 48));
  CHECK_EQ(d.commit({op("channel.create", {{"fill", "grey"}})}).code(), kInvalid);
  REQUIRE(d.undo().ok());
  CHECK_EQ(d.snapshot()["channels"].size(), static_cast<std::size_t>(2));
}

TEST(calculations_blend_two_channels_into_a_channel_or_selection) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  d.layer = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("channel.create", {{"name", "A"}})}).ok());
  const std::string a = d.snapshot()["channels"][0]["id"];
  REQUIRE(d.commit({op("fill.apply",
                       {{"channel", "alpha"},
                        {"channel_id", a},
                        {"color", {255, 255, 255, 255}},
                        {"rect", {{"x", 0}, {"y", 0}, {"w", 32}, {"h", 48}}}},
                       d.layer)})
              .ok());
  REQUIRE(d.commit({rect_sel("replace", 0, 0, 64, 24)}).ok());
  const Json alpha{{"channel", "#" + a}};
  const Json sel{{"channel", "selection"}};
  REQUIRE(d.commit({op("image.calculations", {{"source1", alpha}, {"source2", sel}, {"mode", "multiply"}})}).ok());
  Json chs = d.snapshot()["channels"];
  REQUIRE(chs.size() == 2);
  CHECK_EQ(chs[1]["name"].get<std::string>(), std::string("Alpha 1"));
  CHECK_EQ(count(d.channel(chs[1]["id"]), 255), static_cast<std::size_t>(32 * 24));
  REQUIRE(d.commit({op("image.calculations", {{"source1", alpha}, {"source2", sel}, {"mode", "add"}, {"name", "Union"}})})
              .ok());
  chs = d.snapshot()["channels"];
  CHECK_EQ(chs[2]["name"].get<std::string>(), std::string("Union"));
  CHECK_EQ(count(d.channel(chs[2]["id"]), 255), static_cast<std::size_t>(64 * 48 - 32 * 24));
  const Json gray{{"source_id", "merged"}, {"channel", "gray"}};
  REQUIRE(d.commit({op("image.calculations",
                       {{"source1", gray}, {"source2", alpha}, {"mode", "normal"}, {"mask", sel}})})
              .ok());
  CHECK_EQ(count(d.channel(d.snapshot()["channels"][3]["id"]), 255), static_cast<std::size_t>(64 * 24 + 32 * 24));
  REQUIRE(d.commit({op("image.calculations",
                       {{"source1", alpha}, {"source2", sel}, {"mode", "subtract"}, {"result", "selection"}})})
              .ok());
  CHECK_EQ(d.snapshot()["channels"].size(), static_cast<std::size_t>(4));
  const Bytes cut = d.selection();
  CHECK_EQ(count(cut, 255), static_cast<std::size_t>(32 * 24));
  CHECK_EQ(+cut[10 * 64 + 40], 255);
  CHECK_EQ(+cut[10 * 64 + 10], 0);
  const Json masked{{"source_id", "merged"}, {"channel", "mask"}};
  CHECK_EQ(d.commit({op("image.calculations", {{"source1", masked}, {"source2", sel}})}).code(), kInvalid);
  CHECK_EQ(d.commit({op("image.calculations", {{"source1", alpha}, {"source2", sel}, {"result", "document"}})}).code(),
           kInvalid);
}

TEST(apply_image_reads_alpha_channels_and_honours_its_mask) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  d.layer = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("channel.create", {{"name", "A"}})}).ok());
  const std::string a = d.snapshot()["channels"][0]["id"];
  REQUIRE(d.commit({op("fill.apply",
                       {{"channel", "alpha"},
                        {"channel_id", a},
                        {"color", {255, 255, 255, 255}},
                        {"rect", {{"x", 0}, {"y", 0}, {"w", 32}, {"h", 48}}}},
                       d.layer)})
              .ok());
  REQUIRE(d.commit({rect_sel("replace", 0, 0, 64, 24)}).ok());
  REQUIRE(d.commit({op("image.apply", {{"source_id", "merged"}, {"channel", "#" + a}, {"mode", "multiply"}}, d.layer)})
              .ok());
  Bytes px = env.read_layer(d.id, d.layer);
  auto at = [&](int x, int y) { return +px[(static_cast<std::size_t>(y) * 64 + x) * 4]; };
  CHECK_EQ(at(40, 10), 0);
  CHECK_EQ(at(10, 10), 255);
  CHECK_EQ(at(40, 40), 255);
  REQUIRE(d.commit({op("selection.clear")}).ok());
  REQUIRE(d.commit({op("image.apply",
                       {{"source_id", "merged"},
                        {"channel", "rgb"},
                        {"invert", true},
                        {"mode", "normal"},
                        {"mask", {{"channel", "#" + a}, {"invert", true}}}},
                       d.layer)})
              .ok());
  px = env.read_layer(d.id, d.layer);
  CHECK_EQ(at(10, 40), 255);
  CHECK_EQ(at(40, 40), 0);
  CHECK_EQ(at(40, 10), 255);
}

TEST(a_transaction_limited_to_one_colour_channel_keeps_the_others) {
  Env env;
  Json snap = env.create(32, 16);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  const Json fill = op("fill.apply", {{"color", {0, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 8}, {"h", 16}}}}, bg);
  REQUIRE(env.commit(doc, 0, Json::array({fill}), {{"channel", "red"}}).ok());
  Bytes px = env.read_layer(doc, bg);
  CHECK_EQ(+px[(2 * 32 + 3) * 4 + 0], 0);
  CHECK_EQ(+px[(2 * 32 + 3) * 4 + 1], 255);
  CHECK_EQ(+px[(2 * 32 + 3) * 4 + 2], 255);
  CHECK_EQ(+px[(2 * 32 + 3) * 4 + 3], 255);
  CHECK_EQ(+px[(2 * 32 + 20) * 4 + 0], 255);
  const Json blur = op("filter.apply", {{"kind", "gaussian_blur"}, {"radius", 3}}, bg);
  REQUIRE(env.commit(doc, 1, Json::array({blur}), {{"channel", "red"}}).ok());
  px = env.read_layer(doc, bg);
  CHECK(px[(8 * 32 + 8) * 4 + 0] > 0 && px[(8 * 32 + 8) * 4 + 0] < 255);
  CHECK_EQ(+px[(8 * 32 + 8) * 4 + 1], 255);
  CHECK_EQ(+px[(8 * 32 + 8) * 4 + 2], 255);
  CHECK_EQ(env.commit(doc, 2, Json::array({blur}), {{"channel", "alpha"}}).code(), kInvalid);
}

TEST(channel_options_set_overlay_colour_and_quick_mask_selected_areas) {
  Env env;
  Json snap = env.create(64, 48);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({op("channel.create")}).ok());
  const std::string id = d.snapshot()["channels"][0]["id"];
  REQUIRE(d.commit({op("channel.options",
                       {{"channel_id", id}, {"name", "Spot"}, {"color", {0, 0, 255}}, {"opacity", 0.3}, {"selected_areas", true}})})
              .ok());
  Json ch = d.snapshot()["channels"][0];
  CHECK_EQ(ch["name"].get<std::string>(), std::string("Spot"));
  CHECK_EQ(ch["color"][2].get<int>(), 255);
  CHECK_NEAR(ch["opacity"].get<double>(), 0.3, 1e-9);
  CHECK(ch["selected_areas"].get<bool>());
  CHECK_EQ(count(d.channel(id), 255), static_cast<std::size_t>(64 * 48));
  REQUIRE(d.undo().ok());
  CHECK(!d.snapshot()["channels"][0]["selected_areas"].get<bool>());
  REQUIRE(d.commit({rect_sel("replace", 0, 0, 16, 48)}).ok());
  REQUIRE(d.commit({op("quickmask.enter", {{"selected_areas", true}})}).ok());
  CHECK_EQ(count(d.channel("Q"), 0), static_cast<std::size_t>(16 * 48));
  REQUIRE(d.commit({op("channel.options", {{"channel_id", "Q"}, {"selected_areas", false}})}).ok());
  CHECK_EQ(count(d.channel("Q"), 255), static_cast<std::size_t>(16 * 48));
  CHECK_EQ(d.commit({op("channel.options", {{"channel_id", "Q"}, {"name", "X"}})}).code(), kInvalid);
  REQUIRE(d.commit({op("channel.options", {{"channel_id", "Q"}, {"selected_areas", true}})}).ok());
  REQUIRE(d.commit({op("quickmask.exit")}).ok());
  CHECK_EQ(count(d.selection(), 255), static_cast<std::size_t>(16 * 48));
}

TEST(selection_from_bitmap_takes_the_alpha_of_rgba_pixels) {
  Env env;
  Json snap = env.create(16, 8);
  Doc d{env, snap["document_id"]};
  Bytes rgba(4 * 2 * 4, 0);
  for (std::size_t i = 3; i < rgba.size(); i += 4) {
    rgba[i] = 255;
  }
  rgba[3] = 0;
  const Json pick = op("selection.from_bitmap", {{"mode", "replace"}, {"rect", {{"x", -2}, {"y", 1}, {"w", 4}, {"h", 2}}}, {"binary_index", 0}});
  REQUIRE(env.commit(d.id, 0, Json::array({pick}), Json::object(), rgba).ok());
  const Bytes sel = d.selection();
  CHECK_EQ(count(sel, 255), static_cast<std::size_t>(4));
  CHECK_EQ(+sel[1 * 16 + 0], 255);
  CHECK_EQ(+sel[2 * 16 + 1], 255);
  CHECK_EQ(+sel[0 * 16 + 0], 0);
  CHECK_EQ(env.commit(d.id, 1, Json::array({pick}), Json::object(), Bytes(3, 0)).code(), kInvalid);
}

TEST(layer_links_merge_split_and_follow_deletes) {
  Env env;
  Json snap = env.create(16, 16);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("layer.create", {{"name", "A"}}), op("layer.create", {{"name", "B"}})}).ok());
  std::string a, b;
  const Json created = d.snapshot();
  for (const Json &n : created["nodes"]) {
    const std::string id = n["id"];
    if (id == bg) continue;
    if (a.empty()) a = id;
    else b = id;
  }
  auto link_of = [&](const std::string &id) {
    const Json now = d.snapshot();
    for (const Json &n : now["nodes"]) {
      if (n["id"] == id) return n.value("link", std::string());
    }
    return std::string("?");
  };
  REQUIRE(d.commit({op("layer.link", {{"ids", Json::array({bg, a})}})}).ok());
  CHECK(!link_of(bg).empty());
  CHECK_EQ(link_of(bg), link_of(a));
  CHECK(link_of(b).empty());
  REQUIRE(d.commit({op("layer.link", {{"ids", Json::array({a, b})}})}).ok());
  CHECK_EQ(link_of(b), link_of(bg));
  REQUIRE(d.commit({op("layer.unlink", {{"ids", Json::array({b})}})}).ok());
  CHECK(link_of(b).empty());
  CHECK_EQ(link_of(a), link_of(bg));
  REQUIRE(d.commit({op("layer.delete", Json::object(), a)}).ok());
  CHECK(link_of(bg).empty());
  REQUIRE(d.undo().ok());
  CHECK(!link_of(a).empty());
  CHECK_EQ(d.commit({op("layer.link", {{"ids", Json::array({a})}})}).code(), kInvalid);
}

TEST(annotations_store_notes_and_count_groups) {
  Env env;
  Json snap = env.create(16, 16);
  Doc d{env, snap["document_id"]};
  const Json notes = Json::array({{{"x", 3}, {"y", 4}, {"text", "check edge"}}});
  const Json counts = Json::array({{{"name", "Count Group 1"}, {"points", Json::array({Json::array({1, 2}), Json::array({5, 6})})}}});
  REQUIRE(d.commit({op("annotations.set", {{"notes", notes}, {"counts", counts}})}).ok());
  Json a = d.snapshot()["annotations"];
  CHECK_EQ(a["notes"][0]["text"].get<std::string>(), std::string("check edge"));
  CHECK_EQ(a["counts"][0]["points"].size(), static_cast<std::size_t>(2));
  REQUIRE(d.commit({op("annotations.set", {{"notes", Json::array()}})}).ok());
  a = d.snapshot()["annotations"];
  CHECK_EQ(a["notes"].size(), static_cast<std::size_t>(0));
  CHECK_EQ(a["counts"][0]["points"].size(), static_cast<std::size_t>(2));
  REQUIRE(d.undo().ok());
  CHECK_EQ(d.snapshot()["annotations"]["notes"].size(), static_cast<std::size_t>(1));
  CHECK_EQ(d.commit({op("annotations.set", {{"counts", Json::array({{{"points", Json::array({Json::array({1})})}}})}})}).code(), kInvalid);
}

TEST(global_light_moves_every_effect_that_uses_it) {
  Env env;
  Json snap = env.create(32, 32);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("layer.create", {{"name", "A"}})}).ok());
  std::string a;
  const Json created = d.snapshot();
  for (const Json &n : created["nodes"]) {
    if (n["id"] != bg) a = n["id"];
  }
  const Json style{{"drop_shadow", {{"enabled", true}, {"angle", 120}}},
                   {"inner_shadow", {{"enabled", true}, {"angle", 120}, {"use_global_light", false}}}};
  REQUIRE(d.commit({op("layer.style.set", {{"style", style}}, a)}).ok());
  REQUIRE(d.commit({op("document.global_light.set", {{"angle", 45}, {"altitude", 60}})}).ok());
  const Json now = d.snapshot();
  CHECK_EQ(now["global_light"]["angle"].get<double>(), 45.0);
  for (const Json &n : now["nodes"]) {
    if (n["id"] != a) continue;
    CHECK_EQ(n["style"]["drop_shadow"]["angle"].get<double>(), 45.0);
    CHECK_EQ(n["style"]["inner_shadow"]["angle"].get<double>(), 120.0);
    CHECK_EQ(n["style"]["bevel_emboss"]["altitude"].get<double>(), 60.0);
  }
  REQUIRE(d.undo().ok());
  CHECK_EQ(d.snapshot()["global_light"]["angle"].get<double>(), 120.0);
}

TEST(hiding_a_layers_effects_drops_them_from_the_composite) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("layer.create", {{"name", "A"}})}).ok());
  std::string a;
  const Json created = d.snapshot();
  for (const Json &n : created["nodes"]) {
    if (n["id"] != bg) a = n["id"];
  }
  REQUIRE(d.commit({op("fill.apply", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 10}, {"y", 10}, {"w", 20}, {"h", 20}}}}, a),
                    op("layer.style.set", {{"style", {{"drop_shadow", {{"enabled", true}, {"angle", 90}, {"distance", 8}, {"size", 0}, {"opacity", 1.0}}}}}}, a)})
              .ok());
  auto pixel = [&](int x, int y) {
    Call c = env.call("composite.read", {{"document_id", d.id}, {"rect", {{"x", x}, {"y", y}, {"w", 1}, {"h", 1}}}});
    return c.ok() ? +c.binary.bytes()[1] : -1;
  };
  CHECK(pixel(20, 34) < 60);
  REQUIRE(d.commit({op("layer.effects.visible", {{"visible", false}}, a)}).ok());
  CHECK_EQ(pixel(20, 34), 255);
  bool flagged = false;
  const Json now = d.snapshot();
  for (const Json &n : now["nodes"]) {
    flagged = flagged || (n["id"] == a && n.value("effects_hidden", false));
  }
  CHECK(flagged);
  REQUIRE(d.undo().ok());
  CHECK(pixel(20, 34) < 60);
}

TEST(create_layers_from_effects_keeps_the_composite) {
  Env env;
  Json snap = env.create(64, 64);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("layer.create", {{"name", "A"}})}).ok());
  std::string a;
  const Json created = d.snapshot();
  for (const Json &n : created["nodes"]) {
    if (n["id"] != bg) a = n["id"];
  }
  const Json style{{"drop_shadow", {{"enabled", true}, {"distance", 6}, {"size", 4}}},
                   {"stroke", {{"enabled", true}, {"size", 3}, {"color", {0, 0, 255}}}},
                   {"color_overlay", {{"enabled", true}, {"color", {0, 200, 0}}, {"opacity", 0.5}}}};
  REQUIRE(d.commit({op("fill.apply", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 16}, {"y", 16}, {"w", 24}, {"h", 24}}}}, a),
                    op("layer.style.set", {{"style", style}}, a)})
              .ok());
  auto composite = [&]() {
    Call c = env.call("composite.read", {{"document_id", d.id}, {"rect", {{"x", 0}, {"y", 0}, {"w", 64}, {"h", 64}}}});
    return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  const Bytes before = composite();
  REQUIRE(d.commit({op("layer.effects.create_layers", Json::object(), a)}).ok());
  const Bytes after = composite();
  REQUIRE(before.size() == after.size());
  int worst = 0;
  for (std::size_t i = 0; i < before.size(); ++i) {
    worst = std::max(worst, std::abs(static_cast<int>(before[i]) - static_cast<int>(after[i])));
  }
  CHECK(worst <= 1);
  const Json now = d.snapshot();
  CHECK_EQ(now["nodes"].size(), static_cast<std::size_t>(5));
  bool shadow = false;
  for (const Json &n : now["nodes"]) {
    shadow = shadow || n["name"].get<std::string>().find("Drop Shadow") != std::string::npos;
    if (n["id"] == a) CHECK(!n.contains("style") || n["style"].is_null());
  }
  CHECK(shadow);
  CHECK_EQ(d.commit({op("layer.effects.create_layers", Json::object(), a)}).code(), kInvalid);
}

TEST(purging_history_drops_undo_but_keeps_the_image) {
  Env env;
  Json snap = env.create(32, 32);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  for (int i = 0; i < 3; ++i) {
    REQUIRE(d.commit({op("fill.apply", {{"color", {i * 80, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 32}, {"h", 32}}}}, bg)}).ok());
  }
  Call purged = env.call("history.purge", {{"document_id", d.id}});
  REQUIRE(purged.ok());
  CHECK_EQ(purged.result()["purged"].get<int>(), 3);
  const Json listed = env.call("history.list", {{"document_id", d.id}}).result();
  CHECK_EQ(listed["entries"].size(), static_cast<std::size_t>(0));
  CHECK_EQ(listed["cursor"].get<int>(), 0);
  CHECK(!d.undo().ok());
  CHECK_EQ(+env.read_layer(d.id, bg)[0], 160);
  REQUIRE(d.commit({op("fill.apply", {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 4}}}}, bg)}).ok());
  REQUIRE(d.undo().ok());
  CHECK_EQ(+env.read_layer(d.id, bg)[2], 0);
}

TEST(history_keeps_only_the_configured_number_of_states) {
  Env env;
  Json snap = env.create(16, 16);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(env.call("history.configure", {{"limit", 3}}).ok());
  std::size_t trimmed = 0;
  for (int i = 0; i < 5; ++i) {
    Call c = d.commit({op("fill.apply", {{"color", {i * 50, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 16}, {"h", 16}}}}, bg)});
    REQUIRE(c.ok());
    trimmed += c.result()["history_trimmed"].get<std::size_t>();
  }
  CHECK_EQ(trimmed, static_cast<std::size_t>(2));
  const Json listed = env.call("history.list", {{"document_id", d.id}}).result();
  CHECK_EQ(listed["entries"].size(), static_cast<std::size_t>(3));
  CHECK_EQ(listed["cursor"].get<int>(), 3);
  for (int i = 0; i < 3; ++i) {
    REQUIRE(d.undo().ok());
  }
  CHECK(!d.undo().ok());
  CHECK_EQ(+env.read_layer(d.id, bg)[0], 50);
  CHECK_EQ(env.call("history.configure", {{"limit", 0}}).ok(), false);
  REQUIRE(env.call("history.configure", {{"limit", 50}}).ok());
}

TEST(indexed_color_quantizes_layers_and_keeps_later_edits_on_the_palette) {
  Env env;
  Json snap = env.create(16, 16);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("fill.apply", {{"color", {90, 170, 30, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 8}, {"h", 16}}}}, bg)}).ok());
  CHECK_EQ(d.commit({op("image.mode", {{"color", "indexed"}, {"palette", "exact"}, {"colors", 1}})}).code(), kInvalid);
  REQUIRE(d.commit({op("image.mode", {{"color", "indexed"}, {"palette", "uniform"}, {"colors", 8}, {"dither", "none"}})}).ok());
  Json s = d.snapshot();
  CHECK_EQ(s["color_mode"].get<std::string>(), std::string("indexed"));
  CHECK_EQ(s["palette"].size(), static_cast<std::size_t>(8));
  Bytes px = env.read_layer(d.id, bg);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    CHECK(px[i] == 0 || px[i] == 255);
  }
  REQUIRE(d.commit({op("fill.apply", {{"color", {100, 150, 200, 255}}, {"rect", {{"x", 8}, {"y", 0}, {"w", 8}, {"h", 8}}}}, bg)}).ok());
  px = env.read_layer(d.id, bg);
  const std::size_t o = (2 * 16 + 10) * 4;
  CHECK_EQ(+px[o], 0);
  CHECK_EQ(+px[o + 1], 255);
  CHECK_EQ(+px[o + 2], 255);
  CHECK_EQ(d.commit({op("image.mode", {{"depth", 16}})}).code(), kInvalid);
  REQUIRE(d.commit({op("image.mode", {{"color", "rgb"}})}).ok());
  CHECK_EQ(d.snapshot()["color_mode"].get<std::string>(), std::string("rgb"));
  REQUIRE(d.undo().ok());
  CHECK_EQ(d.snapshot()["palette"].size(), static_cast<std::size_t>(8));
}

TEST(duotone_maps_the_gray_composite_through_the_inks_and_bakes_on_rgb) {
  Env env;
  Json snap = env.create(16, 16);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("fill.apply", {{"color", {128, 128, 128, 255}}}, bg)}).ok());
  const Json inks = Json::array({Json{{"name", "Black"}, {"color", {0, 0, 0}}}, Json{{"name", "Orange"}, {"color", {255, 128, 0}}}});
  CHECK_EQ(d.commit({op("image.mode", {{"color", "duotone"}, {"inks", inks}})}).code(), kInvalid);
  REQUIRE(d.commit({op("image.mode", {{"color", "gray"}})}).ok());
  CHECK_EQ(d.commit({op("image.mode", {{"color", "duotone"}, {"inks", Json::array()}})}).code(), kInvalid);
  REQUIRE(d.commit({op("image.mode", {{"color", "duotone"}, {"inks", inks}})}).ok());
  Json s = d.snapshot();
  CHECK_EQ(s["color_mode"].get<std::string>(), std::string("duotone"));
  CHECK_EQ(s["duotone"]["inks"].size(), static_cast<std::size_t>(2));
  CHECK_EQ(s["duotone"]["stops"].size(), static_cast<std::size_t>(kDuotoneStops));
  const std::array<float, 3> want = duotone_color(parse_duotone_inks(inks, "inks"), 128.0f);
  Bytes comp = env.read_composite(d.id);
  CHECK(std::abs(comp[0] - want[0]) <= 2.0f);
  CHECK(std::abs(comp[1] - want[1]) <= 2.0f);
  CHECK(std::abs(comp[2] - want[2]) <= 2.0f);
  CHECK(comp[0] > comp[1] && comp[1] > comp[2]);
  Bytes px = env.read_layer(d.id, bg);
  CHECK_EQ(+px[0], 128);
  CHECK_EQ(+px[2], 128);
  CHECK_EQ(d.commit({op("image.mode", {{"depth", 16}})}).code(), kInvalid);
  REQUIRE(d.commit({op("image.mode", {{"color", "rgb"}})}).ok());
  CHECK_EQ(d.snapshot()["color_mode"].get<std::string>(), std::string("rgb"));
  px = env.read_layer(d.id, bg);
  CHECK(std::abs(px[0] - comp[0]) <= 1);
  CHECK(std::abs(px[2] - comp[2]) <= 1);
  REQUIRE(d.undo().ok());
  CHECK_EQ(d.snapshot()["color_mode"].get<std::string>(), std::string("duotone"));
  REQUIRE(d.commit({op("image.mode", {{"color", "gray"}})}).ok());
  s = d.snapshot();
  CHECK_EQ(s["color_mode"].get<std::string>(), std::string("gray"));
  CHECK(s["duotone"].is_null());
}

TEST(bitmap_mode_leaves_only_black_and_white_and_keeps_edits_binary) {
  Env env;
  Json snap = env.create(32, 32);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("fill.apply", {{"color", {100, 100, 100, 255}}}, bg)}).ok());
  CHECK_EQ(d.commit({op("image.mode", {{"color", "bitmap"}})}).code(), kInvalid);
  REQUIRE(d.commit({op("image.mode", {{"color", "gray"}})}).ok());
  CHECK_EQ(d.commit({op("image.mode", {{"color", "bitmap"}, {"method", "halftone"}, {"frequency", 9}, {"shape", "star"}})}).code(), kInvalid);
  for (const char *method : {"threshold", "pattern", "diffusion", "halftone"}) {
    Json args{{"color", "bitmap"}, {"method", method}};
    if (std::string(method) == "halftone") {
      args["frequency"] = 9;
      args["shape"] = "diamond";
    }
    REQUIRE(d.commit({op("image.mode", args)}).ok());
    CHECK_EQ(d.snapshot()["color_mode"].get<std::string>(), std::string("bitmap"));
    Bytes px = env.read_layer(d.id, bg);
    std::size_t black = 0;
    bool binary = true;
    for (std::size_t i = 0; i < px.size(); i += 4) {
      binary = binary && (px[i] == 0 || px[i] == 255) && px[i] == px[i + 1] && px[i] == px[i + 2];
      black += px[i] == 0;
    }
    CHECK(binary);
    const std::size_t total = px.size() / 4;
    if (std::string(method) == "threshold") {
      CHECK_EQ(black, total);
    } else {
      CHECK(black > total * 4 / 10 && black < total * 8 / 10);
    }
    REQUIRE(d.undo().ok());
  }
  REQUIRE(d.commit({op("image.mode", {{"color", "bitmap"}, {"method", "pattern"}})}).ok());
  CHECK_EQ(d.commit({op("image.mode", {{"color", "rgb"}})}).code(), kInvalid);
  CHECK_EQ(d.commit({op("image.mode", {{"depth", 16}})}).code(), kInvalid);
  REQUIRE(d.commit({op("fill.apply", {{"color", {200, 200, 200, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 4}}}}, bg)}).ok());
  Bytes px = env.read_layer(d.id, bg);
  CHECK_EQ(+px[0], 255);
  REQUIRE(d.commit({op("image.mode", {{"color", "gray"}})}).ok());
  CHECK_EQ(d.snapshot()["color_mode"].get<std::string>(), std::string("gray"));
}

TEST(bitmap_mode_needs_a_flat_image) {
  Env env;
  Json snap = env.create(8, 8);
  Doc d{env, snap["document_id"]};
  REQUIRE(d.commit({op("image.mode", {{"color", "gray"}})}).ok());
  REQUIRE(d.commit({op("layer.create", {{"name", "Top"}})}).ok());
  CHECK_EQ(d.commit({op("image.mode", {{"color", "bitmap"}})}).code(), kInvalid);
}
