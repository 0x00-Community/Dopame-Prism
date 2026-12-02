#include "harness.hpp"
#include "service_env.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

Json op(const char *name, const std::string &target, Json args = Json::object()) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Json rect_of(int x, int y, int w, int h) { return {{"x", x}, {"y", y}, {"w", w}, {"h", h}}; }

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
  Call step(const char *method) {
    Call c = env.call(method, {{"document_id", id}, {"expected_revision", rev}});
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }
};

struct Decoded {
  Bytes bytes;
  int pieces = 0;
  int flat = 0;
  std::size_t wire = 0;
  bool marked = false;
};

Decoded decode(const Call &c, int bpp) {
  Decoded d;
  const Json &r = c.result();
  const int x0 = r["rect"]["x"];
  const int y0 = r["rect"]["y"];
  const int w = r["rect"]["w"];
  const int h = r["rect"]["h"];
  d.wire = c.binary.size;
  d.bytes.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * static_cast<std::size_t>(bpp), 0);
  if (!r.contains("uniform")) {
    if (c.binary.size > 0) {
      std::memcpy(d.bytes.data(), c.binary.bytes(), std::min(c.binary.size, d.bytes.size()));
    }
    return d;
  }
  d.marked = true;
  const Json &marks = r["uniform"];
  std::size_t at = 0;
  std::size_t i = 0;
  for (int y = y0; y < y0 + h;) {
    const int y1 = std::min(y0 + h, (y / 256 + 1) * 256);
    for (int x = x0; x < x0 + w;) {
      const int x1 = std::min(x0 + w, (x / 256 + 1) * 256);
      const Json &m = marks[i++];
      ++d.pieces;
      std::uint8_t v[4] = {0, 0, 0, 0};
      if (!m.is_null()) {
        ++d.flat;
        for (int k = 0; k < bpp; ++k) {
          v[k] = bpp == 1 ? m.get<std::uint8_t>() : m[static_cast<std::size_t>(k)].get<std::uint8_t>();
        }
      }
      for (int yy = y; yy < y1; ++yy) {
        for (int xx = x; xx < x1; ++xx) {
          std::uint8_t *o = d.bytes.data() + (static_cast<std::size_t>(yy - y0) * static_cast<std::size_t>(w) +
                                              static_cast<std::size_t>(xx - x0)) *
                                                 static_cast<std::size_t>(bpp);
          if (m.is_null()) {
            std::memcpy(o, c.binary.bytes() + at, static_cast<std::size_t>(bpp));
            at += static_cast<std::size_t>(bpp);
          } else {
            std::memcpy(o, v, static_cast<std::size_t>(bpp));
          }
        }
      }
      x = x1;
    }
    y = y1;
  }
  CHECK_EQ(marks.size(), i);
  CHECK_EQ(at, c.binary.size);
  return d;
}

Decoded same_as_plain(Env &env, const std::string &method, Json payload, int bpp) {
  Call plain = env.call(method, payload);
  CHECK(plain.ok());
  CHECK(!plain.result().contains("uniform"));
  payload["uniform_ok"] = true;
  Call marked = env.call(method, payload);
  CHECK(marked.ok());
  Decoded d = decode(marked, bpp);
  CHECK(d.bytes == Bytes(plain.binary.bytes(), plain.binary.bytes() + plain.binary.size));
  CHECK(marked.result()["rect"] == plain.result()["rect"]);
  return d;
}

Json layer_read(const std::string &doc, const std::string &layer, const Json &rect, int level = 0) {
  return {{"document_id", doc}, {"layer_id", layer}, {"rect", rect}, {"level", level}};
}

}

TEST(uniform_reads_mark_the_shared_background_tile) {
  Env env;
  Json snap = env.create(600, 300);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  const Raster &raster = env.kernel.documents().get(doc)->state.layers[0].raster;
  CHECK(raster.tile(0, 0) == raster.tile(1, 0));
  CHECK(raster.tile(0, 0)->uniform.load() != 0);
  CHECK(raster.tile(2, 0)->uniform.load() == 0);

  Call one = env.call("layer.read", {{"document_id", doc},
                                     {"layer_id", bg},
                                     {"rect", rect_of(256, 0, 256, 256)},
                                     {"uniform_ok", true}});
  REQUIRE(one.ok());
  CHECK_EQ(one.binary.size, static_cast<std::size_t>(0));
  CHECK(one.result()["uniform"] == Json::array({Json::array({255, 255, 255, 255})}));
  CHECK_EQ(one.result()["rect"]["w"].get<int>(), 256);

  for (int level = 0; level <= 4; ++level) {
    Decoded d = same_as_plain(env, "layer.read", layer_read(doc, bg, rect_of(0, 0, 4096, 4096), level), 4);
    CHECK(d.marked);
    CHECK_EQ(d.flat, d.pieces);
    CHECK_EQ(d.wire, static_cast<std::size_t>(0));
  }
  Decoded comp = same_as_plain(env, "composite.read", {{"document_id", doc}, {"rect", rect_of(0, 0, 600, 300)}}, 4);
  CHECK_EQ(comp.pieces, 6);
  CHECK_EQ(comp.flat, 6);
}

TEST(uniform_reads_send_mixed_tiles_as_pixels) {
  Env env;
  Json snap = env.create(600, 300);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("stroke.apply", bg,
                       {{"tool", "brush"}, {"color", {200, 10, 10}}, {"size", 20}, {"hardness", 1}, {"dabs", {100.5, 100.5}}})})
              .ok());
  Decoded whole = same_as_plain(env, "layer.read", layer_read(d.id, bg, rect_of(0, 0, 600, 300)), 4);
  CHECK_EQ(whole.pieces, 6);
  CHECK_EQ(whole.flat, 5);
  CHECK_EQ(whole.wire, static_cast<std::size_t>(256 * 256 * 4));

  Decoded inside = same_as_plain(env, "layer.read", layer_read(d.id, bg, rect_of(200, 200, 50, 50)), 4);
  CHECK_EQ(inside.flat, 1);
  CHECK_EQ(inside.wire, static_cast<std::size_t>(0));

  Decoded hit = same_as_plain(env, "layer.read", layer_read(d.id, bg, rect_of(80, 80, 40, 40)), 4);
  CHECK(!hit.marked);
  CHECK_EQ(hit.wire, static_cast<std::size_t>(40 * 40 * 4));

  for (int level = 1; level <= 4; ++level) {
    Decoded lv = same_as_plain(env, "layer.read", layer_read(d.id, bg, rect_of(0, 0, 4096, 4096), level), 4);
    CHECK_EQ(lv.flat, level == 1 ? 1 : 0);
  }
  Decoded comp = same_as_plain(env, "composite.read", {{"document_id", d.id}, {"rect", rect_of(0, 0, 600, 300)}}, 4);
  CHECK_EQ(comp.flat, 5);

  REQUIRE(d.step("edit.undo").ok());
  Decoded undone = same_as_plain(env, "layer.read", layer_read(d.id, bg, rect_of(0, 0, 600, 300)), 4);
  CHECK_EQ(undone.flat, 6);
}

TEST(uniform_reads_handle_partial_rects_at_the_canvas_edge) {
  Env env;
  Json snap = env.create(600, 300);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  Decoded edge = same_as_plain(env, "layer.read", layer_read(doc, bg, rect_of(500, 200, 500, 500)), 4);
  CHECK_EQ(edge.pieces, 4);
  CHECK_EQ(edge.flat, 4);
  CHECK_EQ(edge.wire, static_cast<std::size_t>(0));
  Decoded corner = same_as_plain(env, "layer.read", layer_read(doc, bg, rect_of(37, 18, 75, 38), 3), 4);
  CHECK_EQ(corner.pieces, 1);
  CHECK_EQ(corner.flat, 1);

  Doc d{env, doc};
  REQUIRE(d.commit({op("layer.create", "", {{"name", "Clear"}, {"fill", {10, 20, 30, 0}}})}).ok());
  const std::string clear = env.snapshot(doc)["nodes"][1]["id"];
  Call l0 = env.call("layer.read", {{"document_id", doc}, {"layer_id", clear}, {"rect", rect_of(0, 0, 256, 256)}, {"uniform_ok", true}});
  CHECK(l0.result()["uniform"] == Json::array({Json::array({10, 20, 30, 0})}));
  Call l1 = env.call("layer.read",
                     {{"document_id", doc}, {"layer_id", clear}, {"rect", rect_of(0, 0, 256, 256)}, {"level", 1}, {"uniform_ok", true}});
  CHECK(l1.result()["uniform"] == Json::array({Json::array({0, 0, 0, 0})}));
  for (int level = 0; level <= 2; ++level) {
    same_as_plain(env, "layer.read", layer_read(doc, clear, rect_of(0, 0, 600, 300), level), 4);
  }
}

TEST(uniform_reads_in_a_16_bit_document) {
  Env env;
  Json snap = env.create(600, 300);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("image.mode", "", {{"depth", 16}})}).ok());
  Decoded white = same_as_plain(env, "layer.read", layer_read(d.id, bg, rect_of(0, 0, 600, 300)), 4);
  CHECK_EQ(white.flat, 6);
  REQUIRE(d.commit({op("fill.apply", bg, {{"color", {40, 90, 140, 255}}, {"rect", rect_of(0, 0, 300, 300)}})}).ok());
  Decoded filled = same_as_plain(env, "layer.read", layer_read(d.id, bg, rect_of(0, 0, 600, 300)), 4);
  CHECK_EQ(filled.pieces, 6);
  CHECK_EQ(filled.flat, 4);
  Call tile = env.call("layer.read", {{"document_id", d.id}, {"layer_id", bg}, {"rect", rect_of(0, 0, 256, 256)}, {"uniform_ok", true}});
  CHECK(tile.result()["uniform"] == Json::array({Json::array({40, 90, 140, 255})}));
  for (int level = 1; level <= 4; ++level) {
    same_as_plain(env, "layer.read", layer_read(d.id, bg, rect_of(0, 0, 4096, 4096), level), 4);
  }
  same_as_plain(env, "composite.read", {{"document_id", d.id}, {"rect", rect_of(0, 0, 600, 300)}, {"level", 1}}, 4);
}

TEST(uniform_reads_of_masks_and_channels) {
  Env env;
  Json snap = env.create(600, 300);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(d.commit({op("mask.add", bg, {{"from", "reveal_all"}})}).ok());
  Json mread{{"document_id", d.id}, {"layer_id", bg}};
  Decoded all = same_as_plain(env, "mask.read", mread, 1);
  CHECK_EQ(all.flat, 6);
  CHECK_EQ(all.wire, static_cast<std::size_t>(0));
  CHECK(env.call("mask.read", {{"document_id", d.id}, {"layer_id", bg}, {"uniform_ok", true}}).result()["uniform"][0] == 255);

  REQUIRE(d.commit({op("mask.delete", bg)}).ok());
  REQUIRE(d.commit({op("selection.set", "",
                       {{"mode", "replace"}, {"shape", {{"kind", "ellipse"}, {"x", 20}, {"y", 10}, {"w", 560}, {"h", 280}}}}),
                    op("mask.add", bg, {{"from", "selection"}})})
              .ok());
  for (int level = 0; level <= 4; ++level) {
    Json p = mread;
    p["level"] = level;
    same_as_plain(env, "mask.read", p, 1);
  }
  Json part = mread;
  part["rect"] = rect_of(250, 100, 100, 100);
  Decoded centre = same_as_plain(env, "mask.read", part, 1);
  CHECK_EQ(centre.flat, centre.pieces);
  same_as_plain(env, "composite.read", {{"document_id", d.id}, {"rect", rect_of(0, 0, 600, 300)}}, 4);

  REQUIRE(d.commit({op("channel.save", "", {{"name", "Saved"}})}).ok());
  const Json channels = env.snapshot(d.id)["channels"];
  REQUIRE(channels.size() == 1);
  Json cread{{"document_id", d.id}, {"channel_id", channels[0]["id"]}};
  same_as_plain(env, "channel.read", cread, 1);
  cread["level"] = 2;
  same_as_plain(env, "channel.read", cread, 1);
}
