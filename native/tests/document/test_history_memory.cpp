#include "service_env.hpp"

#include "editor/assets/png_codec.hpp"
#include "editor/assets/psd_codec.hpp"
#include "editor/document/history_memory.hpp"

#include <cstring>

using namespace service_env;

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint64_t kTile = kTileBytes;

Json op(const char *name, Json args = Json::object(), const std::string &target = "") {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Json history_stroke(const char *key, int source, int size) {
  return {{"tool", "history"}, {key, source}, {"size", size}, {"hardness", 1.0}, {"dabs", {128, 128}}};
}

Json fill(int r, const std::string &layer) {
  return op("fill.apply", {{"color", {r, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 256}, {"h", 256}}}}, layer);
}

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

  Call undo() {
    Call c = env.call("edit.undo", {{"document_id", id}, {"expected_revision", rev}});
    if (c.ok()) {
      ++rev;
    }
    return c;
  }

  Json history() { return env.call("history.list", {{"document_id", id}}).result(); }
};

TilePtr solid_tile(std::uint8_t v) {
  TilePtr t = make_zero_tile();
  std::memset(t->px, v, kTileBytes);
  return t;
}

Layer layer_of(const std::string &id, const std::vector<TilePtr> &tiles) {
  Layer l;
  l.id = id;
  l.raster = Raster(512, 512);
  for (int i = 0; i < 4; ++i) {
    l.raster.set_tile(i % 2, i / 2, tiles[static_cast<std::size_t>(i)]);
  }
  return l;
}

std::uint64_t footprint_zero() { return 0; }

std::string put_asset(Env &env, const std::string &name, const Bytes &file) {
  Call begun = env.call("asset.begin", {{"name", name}, {"size", file.size()}});
  const std::string asset = begun.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", asset}, {"offset", 0}}, file);
  env.call("asset.commit", {{"asset_id", asset}});
  return asset;
}

Bytes png_of(int w, int h) {
  Bytes rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 200);
  ByteBuffer png = encode_png(rgba.data(), w, h, static_cast<std::size_t>(w) * 4, nullptr);
  return Bytes(png.begin(), png.end());
}

}

TEST(history_bytes_count_each_tile_once_and_only_where_history_alone_holds_it) {
  const TilePtr a = solid_tile(1);
  const TilePtr b = solid_tile(2);
  const TilePtr c = solid_tile(3);
  const TilePtr d = solid_tile(4);
  const TilePtr old_a = solid_tile(5);
  const TilePtr white = solid_tile(255);
  Document doc;
  doc.state.width = 512;
  doc.state.height = 512;
  doc.state.layers.push_back(layer_of("L1", {a, b, c, d}));
  doc.state.layers.push_back(layer_of("L2", {white, white, white, white}));
  HistoryEntry e;
  e.before = doc.state;
  e.before.layers[0] = layer_of("L1", {old_a, b, c, d});
  e.before.layers.push_back(layer_of("L3", {old_a, b, old_a, nullptr}));
  e.after = doc.state;
  doc.history.push_back(e);
  doc.cursor = 1;
  HistoryBytes bytes = measure_history(doc);
  CHECK_EQ(bytes.document, 5 * kTile);
  REQUIRE(bytes.entries.size() == static_cast<std::size_t>(1));
  CHECK_EQ(bytes.entries[0], kTile);
  CHECK_EQ(bytes.history(), kTile);
  CHECK_EQ(bytes.snapshots, std::uint64_t{0});
  doc.snapshots.emplace_back("Snap", e.before);
  bytes = measure_history(doc);
  CHECK_EQ(bytes.snapshots, kTile);
  CHECK_EQ(bytes.history(), std::uint64_t{0});
  CHECK_EQ(drop_for_budget(bytes, 0), static_cast<std::size_t>(0));
}

TEST(history_memory_is_reported_and_shared_fill_tiles_cost_one_tile) {
  Env env;
  Json snap = env.create(1024, 1024);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  Json memory = d.history()["memory"];
  CHECK_EQ(memory["document_bytes"].get<std::uint64_t>(), kTile);
  CHECK_EQ(memory["history_bytes"].get<std::uint64_t>(), std::uint64_t{0});
  CHECK_EQ(memory["budget_from"].get<std::string>(), std::string("automatic"));
  CHECK_EQ(memory["budget_bytes"].get<std::uint64_t>(), default_history_budget(physical_memory()));
  REQUIRE(d.commit({fill(10, bg)}).ok());
  memory = d.history()["memory"];
  CHECK_EQ(memory["document_bytes"].get<std::uint64_t>(), 2 * kTile);
  CHECK_EQ(memory["history_bytes"].get<std::uint64_t>(), std::uint64_t{0});
  REQUIRE(d.commit({op("layer.create", {{"name", "Copy"}, {"fill", {9, 9, 9, 255}}})}).ok());
  Json made = env.snapshot(d.id);
  const std::string top = made["nodes"][1]["id"];
  REQUIRE(d.commit({op("layer.delete", Json::object(), top)}).ok());
  memory = d.history()["memory"];
  CHECK_EQ(memory["history_bytes"].get<std::uint64_t>(), kTile);
}

TEST(history_budget_drops_the_oldest_steps_first_and_keeps_the_newest) {
  Env env;
  Json snap = env.create(256, 256);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  Call conf = env.call("history.configure", {{"document_id", d.id}, {"budget_bytes", kTile * 5 / 2}});
  REQUIRE(conf.ok());
  CHECK_EQ(conf.result()["memory"]["budget_from"].get<std::string>(), std::string("document"));
  std::size_t trimmed = 0;
  std::vector<std::string> ids;
  for (int i = 1; i <= 5; ++i) {
    Call c = d.commit({fill(i * 40, bg)});
    REQUIRE(c.ok());
    ids.push_back(c.result()["transaction_id"]);
    trimmed += c.result()["history_trimmed"].get<std::size_t>();
    CHECK(d.history()["memory"]["history_bytes"].get<std::uint64_t>() <= kTile * 5 / 2);
  }
  CHECK_EQ(trimmed, static_cast<std::size_t>(3));
  Json listed = d.history();
  REQUIRE(listed["entries"].size() == static_cast<std::size_t>(2));
  CHECK_EQ(listed["entries"][0]["transaction_id"].get<std::string>(), ids[3]);
  CHECK_EQ(listed["entries"][1]["transaction_id"].get<std::string>(), ids[4]);
  CHECK_EQ(listed["memory"]["history_bytes"].get<std::uint64_t>(), 2 * kTile);
  REQUIRE(d.undo().ok());
  REQUIRE(d.undo().ok());
  CHECK(!d.undo().ok());
  CHECK_EQ(+env.read_layer(d.id, bg)[0], 120);
  REQUIRE(env.call("history.configure", {{"document_id", d.id}, {"budget_bytes", 1}}).ok());
  CHECK_EQ(d.history()["entries"].size(), static_cast<std::size_t>(2));
  Call newest = d.commit({fill(7, bg)});
  REQUIRE(newest.ok());
  REQUIRE(d.commit({fill(8, bg)}).ok());
  listed = d.history();
  REQUIRE(listed["entries"].size() == static_cast<std::size_t>(1));
  CHECK(listed["memory"]["history_bytes"].get<std::uint64_t>() > 1);
  CHECK_EQ(env.call("history.configure", {{"budget_bytes", -1}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.call("history.configure", Json::object()).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.call("history.configure", {{"source_step", 0}}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(history_purge_reports_the_freed_bytes) {
  Env env;
  Json snap = env.create(256, 256);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  for (int i = 1; i <= 3; ++i) {
    REQUIRE(d.commit({fill(i * 50, bg)}).ok());
  }
  CHECK_EQ(d.history()["memory"]["history_bytes"].get<std::uint64_t>(), 3 * kTile);
  Call purged = env.call("history.purge", {{"document_id", d.id}});
  REQUIRE(purged.ok());
  CHECK_EQ(purged.result()["purged"].get<int>(), 3);
  CHECK_EQ(purged.result()["freed_bytes"].get<std::uint64_t>(), 3 * kTile);
  CHECK_EQ(d.history()["memory"]["history_bytes"].get<std::uint64_t>(), std::uint64_t{0});
}

TEST(trimming_keeps_the_history_brush_source_as_a_snapshot_and_never_frees_snapshots) {
  Env env;
  Json snap = env.create(256, 256);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(env.call("history.snapshot", {{"document_id", d.id}, {"name", "Kept"}}).ok());
  Call pinned = env.call("history.configure", {{"document_id", d.id}, {"source_step", 0}, {"budget_bytes", 1}});
  REQUIRE(pinned.ok());
  CHECK_EQ(pinned.result()["source"]["step"].get<int>(), 0);
  REQUIRE(d.commit({fill(10, bg)}).ok());
  CHECK_EQ(d.history()["source"]["step"].get<int>(), 0);
  Call second = d.commit({fill(20, bg)});
  REQUIRE(second.ok());
  CHECK_EQ(second.result()["history_trimmed"].get<int>(), 1);
  Json listed = d.history();
  REQUIRE(listed["snapshots"].size() == static_cast<std::size_t>(2));
  CHECK_EQ(listed["snapshots"][1]["name"].get<std::string>(), std::string("History Brush Source"));
  CHECK_EQ(listed["source"]["snapshot"].get<int>(), 1);
  CHECK_EQ(listed["memory"]["snapshot_bytes"].get<std::uint64_t>(), kTile);
  CHECK_EQ(listed["memory"]["history_bytes"].get<std::uint64_t>(), kTile);
  REQUIRE(d.commit({op("stroke.apply", history_stroke("source_snapshot", 1, 40), bg)}).ok());
  Bytes px = env.read_layer(d.id, bg);
  const std::size_t centre = (128 * 256 + 128) * 4;
  CHECK_EQ(+px[centre], 255);
  CHECK_EQ(+px[centre + 1], 255);
  CHECK_EQ(+px[0], 20);
  CHECK_EQ(d.commit({op("stroke.apply", history_stroke("source_snapshot", 5, 4), bg)}).code(),
           std::string("INVALID_ARGUMENT"));
  Call restored = d.commit({op("history.snapshot.restore", {{"index", 0}})});
  REQUIRE(restored.ok());
  CHECK_EQ(+env.read_layer(d.id, bg)[0], 255);
}

TEST(a_pinned_source_wins_over_the_budget_when_no_snapshot_slot_is_left) {
  Env env;
  Json snap = env.create(256, 256);
  Doc d{env, snap["document_id"]};
  const std::string bg = snap["nodes"][0]["id"];
  for (int i = 0; i < 64; ++i) {
    REQUIRE(env.call("history.snapshot", {{"document_id", d.id}}).ok());
  }
  REQUIRE(d.commit({fill(10, bg)}).ok());
  REQUIRE(env.call("history.configure", {{"document_id", d.id}, {"source_step", 1}, {"budget_bytes", 1}}).ok());
  for (int i = 2; i <= 4; ++i) {
    REQUIRE(d.commit({fill(i * 10, bg)}).ok());
  }
  Json listed = d.history();
  CHECK_EQ(listed["entries"].size(), static_cast<std::size_t>(3));
  CHECK_EQ(listed["source"]["step"].get<int>(), 0);
  CHECK_EQ(listed["snapshots"].size(), static_cast<std::size_t>(64));
  REQUIRE(d.commit({op("stroke.apply", history_stroke("source_step", 0, 40), bg)}).ok());
  CHECK_EQ(+env.read_layer(d.id, bg)[(128 * 256 + 128) * 4], 10);
}

TEST(import_admission_refuses_files_whose_decoded_size_exceeds_the_free_budget) {
  Env env;
  env.kernel.set_memory(std::uint64_t{1} << 20, footprint_zero);
  const std::uint64_t budget = (std::uint64_t{1} << 20) / 10 * 7;
  Call small = env.call("document.open", {{"asset_id", put_asset(env, "small.png", png_of(256, 256))}});
  REQUIRE(small.ok());
  Call big = env.call("document.open", {{"asset_id", put_asset(env, "big.png", png_of(1024, 1024))}, {"name", "big"}});
  REQUIRE(!big.ok());
  CHECK_EQ(big.code(), std::string("OUT_OF_BUDGET"));
  const Json &details = big.response["error"]["details"];
  CHECK_EQ(details["reason"].get<std::string>(), std::string("memory"));
  CHECK_EQ(details["estimate_bytes"].get<std::uint64_t>(), 16 * kTile);
  CHECK_EQ(details["available_bytes"].get<std::uint64_t>(), budget);
  CHECK_EQ(details["estimate"].get<std::string>(), std::string("complete"));
  const std::string message = big.response["error"]["message"];
  CHECK(message.find("Could not open \"big\": it needs about 4 MiB") != std::string::npos);
  Call png = env.call("document.open_png", {{"name", "raw"}}, png_of(1024, 1024));
  CHECK_EQ(png.code(), std::string("OUT_OF_BUDGET"));

  const std::string doc = small.result()["document_id"];
  const Json place = Json::array({op("image.place", {{"x", 0}, {"y", 0}})});
  Call placed = env.commit(doc, 0, place, Json::object(), png_of(1024, 1024));
  CHECK_EQ(placed.code(), std::string("OUT_OF_BUDGET"));
  CHECK_EQ(env.snapshot(doc)["revision"].get<int>(), 0);
  CHECK_EQ(env.snapshot(doc)["nodes"].size(), static_cast<std::size_t>(1));

  std::vector<PsdOutLayer> layers(3);
  for (std::size_t i = 0; i < layers.size(); ++i) {
    layers[i].name = "L" + std::to_string(i);
    layers[i].rect = IRect{0, 0, 512, 512};
    layers[i].rgba = [](int, int rows, std::uint8_t *dst, std::size_t stride) {
      std::memset(dst, 90, stride * static_cast<std::size_t>(rows));
    };
  }
  Bytes psd;
  write_psd(512, 512, layers, [](int, int rows, std::uint8_t *dst, std::size_t stride) {
    std::memset(dst, 90, stride * static_cast<std::size_t>(rows));
  }, [&](const std::uint8_t *data, std::size_t size) { psd.insert(psd.end(), data, data + size); }, env.pool);
  ImportEstimate estimate;
  REQUIRE(estimate_psd(psd.data(), psd.size(), estimate));
  CHECK_EQ(estimate.layers, 3);
  CHECK(!estimate.partial);
  CHECK_EQ(estimate.bytes, 3 * (4 * kTile + 512 * 512 * 4));
  Call layered = env.call("document.open", {{"asset_id", put_asset(env, "layers.psd", psd)}});
  CHECK_EQ(layered.code(), std::string("OUT_OF_BUDGET"));
  CHECK_EQ(layered.response["error"]["details"]["estimate_bytes"].get<std::uint64_t>(), estimate.bytes);
  Bytes cut(psd.begin(), psd.begin() + 60);
  ImportEstimate partial;
  REQUIRE(estimate_psd(cut.data(), cut.size(), partial));
  CHECK(partial.partial);
  CHECK_EQ(partial.bytes, 4 * kTile + 512 * 512 * 4);

  env.kernel.set_memory(std::uint64_t{1} << 30, footprint_zero);
  CHECK(env.call("document.open", {{"asset_id", put_asset(env, "again.psd", psd)}}).ok());
}
