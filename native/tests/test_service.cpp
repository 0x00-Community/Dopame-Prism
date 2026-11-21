#include "harness.hpp"

#include "editor/journal.hpp"
#include "editor/kernel.hpp"
#include "editor/png_codec.hpp"
#include "editor/service.hpp"
#include "editor/sha256.hpp"
#include "editor/thread_pool.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <unistd.h>

using namespace editor;

namespace {

std::string make_temp_dir() {
  const char *tmp = std::getenv("TMPDIR");
  std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/editor-test-XXXXXX";
  std::vector<char> buf(pattern.begin(), pattern.end());
  buf.push_back('\0');
  char *dir = mkdtemp(buf.data());
  if (!dir) {
    std::fprintf(stderr, "mkdtemp failed\n");
    std::exit(1);
  }
  return std::string(dir);
}

struct Call {
  Json response;
  Blob binary;
  bool ok() const { return response.value("ok", false); }
  const Json &result() const { return response["result"]; }
  std::string code() const { return response.contains("error") ? response["error"]["code"].get<std::string>() : ""; }
};

struct Env {
  ThreadPool pool{4};
  std::string dir = make_temp_dir();
  Journal journal{dir};
  Kernel kernel{pool, journal};
  Service service{kernel};
  int counter = 0;

  ~Env() {
    journal.close_all();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }

  Call call(const std::string &method, const Json &payload, const std::vector<std::uint8_t> &bin = {},
            const Json &extra = Json::object()) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "r" + std::to_string(++counter)},
             {"session_id", "s1"},
             {"method", method},
             {"payload", payload}};
    for (auto it = extra.begin(); it != extra.end(); ++it) {
      req[it.key()] = it.value();
    }
    InFrame in;
    in.json = req.dump();
    in.binary = bin;
    in.received = std::chrono::steady_clock::now();
    OutFrame out = service.handle(in);
    Call c;
    c.response = Json::parse(out.json);
    c.binary = out.binary;
    return c;
  }

  Json create(int w, int h, const Json &background = "white") {
    Call c = call("document.create", {{"name", "Test"}, {"width", w}, {"height", h}, {"background", background}});
    return c.result();
  }

  Call commit(const std::string &doc, std::uint64_t rev, Json ops, const Json &extra = Json::object(),
              const std::vector<std::uint8_t> &bin = {}) {
    Json tx{{"schema_version", "1.0"},
            {"transaction_id", "tx-" + std::to_string(counter + 1)},
            {"document_id", doc},
            {"expected_revision", rev},
            {"origin", "human"},
            {"label", "test"},
            {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
            {"operations", ops}};
    for (auto it = extra.begin(); it != extra.end(); ++it) {
      tx[it.key()] = it.value();
    }
    return call("edit.commit", {{"document_id", doc}, {"transaction", tx}}, bin);
  }

  std::vector<std::uint8_t> read_layer(const std::string &doc, const std::string &layer) {
    Call c =
        call("layer.read",
             {{"document_id", doc}, {"layer_id", layer}, {"rect", {{"x", 0}, {"y", 0}, {"w", 100000}, {"h", 100000}}}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  }

  std::vector<std::uint8_t> read_composite(const std::string &doc) {
    Call c =
        call("composite.read", {{"document_id", doc}, {"rect", {{"x", 0}, {"y", 0}, {"w", 100000}, {"h", 100000}}}});
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  }

  Json snapshot(const std::string &doc) { return call("document.snapshot", {{"document_id", doc}}).result(); }

  std::size_t journal_lines(const std::string &doc) {
    std::ifstream in(journal.path_for(doc));
    std::size_t n = 0;
    std::string line;
    while (std::getline(in, line)) {
      ++n;
    }
    return n;
  }
};

Json stroke(const std::string &layer, const std::string &tool, std::vector<double> dabs, double size = 40,
            Json color = Json::array({20, 120, 220})) {
  return Json{{"op", "stroke.apply"},
              {"target_id", layer},
              {"args",
               {{"tool", tool},
                {"color", color},
                {"size", size},
                {"hardness", 0.7},
                {"opacity", 1},
                {"flow", 1},
                {"clip", nullptr},
                {"dabs", dabs}}}};
}

std::vector<std::uint8_t> tiny_png(int w, int h, std::uint8_t seed) {
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < px.size(); ++i) {
    px[i] = static_cast<std::uint8_t>(seed + i * 13);
  }
  for (std::size_t i = 3; i < px.size(); i += 4) {
    px[i] = 255;
  }
  return encode_png(px.data(), w, h, static_cast<std::size_t>(w) * 4, nullptr);
}

}

TEST(service_handshake_and_envelope) {
  Env env;
  Call h =
      env.call("session.handshake", {{"client", "test"}, {"protocol_versions", {"1.0"}}}, {}, {{"trace_id", "t-1"}});
  REQUIRE(h.ok());
  CHECK_EQ(h.result()["protocol_version"].get<std::string>(), std::string("1.0"));
  CHECK_EQ(h.result()["limits"]["tile_size"].get<int>(), 256);
  CHECK_EQ(h.result()["limits"]["max_canvas"].get<int>(), 16384);
  CHECK_EQ(h.result()["endianness"].get<std::string>(), std::string("little"));
  CHECK(h.result()["threads"].get<int>() >= 1);
  CHECK_EQ(h.response["trace_id"].get<std::string>(), std::string("t-1"));
  CHECK_EQ(h.response["request_id"].get<std::string>(), std::string("r1"));
  CHECK(h.response["worker_ms"].is_number());
  CHECK_EQ(env.call("session.handshake", {{"protocol_versions", {"2.0"}}}).code(), std::string("UNSUPPORTED"));
  CHECK_EQ(env.call("no.such.method", Json::object()).code(), std::string("UNSUPPORTED"));
  Call caps = env.call("capabilities.list", Json::object());
  CHECK_EQ(caps.result()["blend_modes"].size(), static_cast<std::size_t>(13));
  CHECK_EQ(caps.result()["ops"].size(), static_cast<std::size_t>(19));
  int found = 0;
  for (const Json &op : caps.result()["ops"]) {
    found += op == "fill.flood" || op == "gradient.apply" || op == "canvas.resize" || op == "image.resize" ? 1 : 0;
  }
  CHECK_EQ(found, 4);
  CHECK_EQ(env.call("job.cancel", {{"job_id", "j1"}}).result()["cancelled"].get<bool>(), false);

  InFrame bad;
  bad.json = "{\"protocol_version\":\"9.9\",\"request_id\":\"x\",\"method\":\"document.create\",\"payload\":{}}";
  bad.received = std::chrono::steady_clock::now();
  Json r = Json::parse(env.service.handle(bad).json);
  CHECK_EQ(r["error"]["code"].get<std::string>(), std::string("UNSUPPORTED"));
  CHECK(env.kernel.document("D1") == nullptr);
  bad.json = "{not json";
  r = Json::parse(env.service.handle(bad).json);
  CHECK_EQ(r["error"]["code"].get<std::string>(), std::string("INVALID_ARGUMENT"));
  CHECK(r["request_id"].is_null());
  r = Json::parse(env.service.handle(bad, ReadStatus::TooLarge).json);
  CHECK_EQ(r["error"]["code"].get<std::string>(), std::string("OUT_OF_BUDGET"));

  Call late = env.call("document.create", {{"width", 10}, {"height", 10}}, {}, {{"deadline_ms", 0}});
  CHECK_EQ(late.code(), std::string("DEADLINE_EXCEEDED"));
  CHECK_EQ(late.response["error"]["retryable"].get<bool>(), true);
  CHECK(env.kernel.document("D1") == nullptr);
  Call in_time = env.call("document.create", {{"width", 10}, {"height", 10}}, {}, {{"deadline_ms", 5000}});
  CHECK(in_time.ok());
}

TEST(service_create_snapshot_and_limits) {
  Env env;
  Json snap = env.create(300, 200);
  CHECK_EQ(snap["document_id"].get<std::string>(), std::string("D1"));
  CHECK_EQ(snap["revision"].get<int>(), 0);
  CHECK_EQ(snap["color"]["blend_space"].get<std::string>(), std::string("srgb-nonlinear"));
  REQUIRE(snap["nodes"].size() == 1);
  const Json &node = snap["nodes"][0];
  CHECK_EQ(node["name"].get<std::string>(), std::string("Background"));
  CHECK_EQ(node["bounds"]["w"].get<int>(), 300);
  CHECK_EQ(node["generation"].get<int>(), 1);
  CHECK(node["parent_id"].is_null());
  Json clear = env.create(64, 64, "transparent");
  CHECK_EQ(clear["nodes"][0]["bounds"]["w"].get<int>(), 0);
  Json colored = env.create(8, 8, Json::array({1, 2, 3, 4}));
  std::vector<std::uint8_t> px = env.read_layer(colored["document_id"], colored["nodes"][0]["id"]);
  CHECK_EQ(px[0], 1);
  CHECK_EQ(px[3], 4);
  CHECK_EQ(env.call("document.create", {{"width", 20000}, {"height", 10}}).code(), std::string("OUT_OF_BUDGET"));
  CHECK_EQ(env.call("document.create", {{"width", 0}, {"height", 10}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.call("document.snapshot", {{"document_id", "D99"}}).code(), std::string("NOT_FOUND"));
  Call read = env.call(
      "layer.read",
      {{"document_id", "D1"}, {"layer_id", node["id"]}, {"rect", {{"x", 290}, {"y", -5}, {"w", 20}, {"h", 10}}}});
  REQUIRE(read.ok());
  CHECK_EQ(read.result()["rect"]["x"].get<int>(), 290);
  CHECK_EQ(read.result()["rect"]["w"].get<int>(), 10);
  CHECK_EQ(read.result()["rect"]["h"].get<int>(), 5);
  CHECK_EQ(read.result()["stride"].get<int>(), 40);
  CHECK_EQ(read.binary.size, static_cast<std::size_t>(200));
  CHECK_EQ(env.call("document.close", {{"document_id", "D2"}}).ok(), true);
  CHECK_EQ(env.call("document.snapshot", {{"document_id", "D2"}}).code(), std::string("NOT_FOUND"));
}

TEST(service_transaction_atomicity_conflict_permission) {
  Env env;
  Json snap = env.create(320, 240);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  std::size_t lines = env.journal_lines(doc);
  Call bad = env.commit(doc, 0,
                        {{{"op", "layer.rename"}, {"target_id", bg}, {"args", {{"name", "Renamed"}}}},
                         {{"op", "layer.opacity.set"}, {"target_id", bg}, {"args", {{"opacity", 2.0}}}}});
  CHECK_EQ(bad.code(), std::string("INVALID_ARGUMENT"));
  Json after = env.snapshot(doc);
  CHECK_EQ(after["revision"].get<int>(), 0);
  CHECK_EQ(after["nodes"][0]["name"].get<std::string>(), std::string("Background"));
  Call missing =
      env.commit(doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "A"}}}}, stroke("L999", "brush", {10, 10})});
  CHECK_EQ(missing.code(), std::string("NOT_FOUND"));
  CHECK_EQ(env.snapshot(doc)["nodes"].size(), static_cast<std::size_t>(1));
  Call strokes_then_bad = env.commit(doc, 0, {stroke(bg, "brush", {50, 50, 60, 60}), {{"op", "nope.op"}}});
  CHECK_EQ(strokes_then_bad.code(), std::string("UNSUPPORTED"));
  std::vector<std::uint8_t> px = env.read_layer(doc, bg);
  CHECK_EQ(px[(50 * 320 + 50) * 4], 255);
  CHECK_EQ(env.journal_lines(doc), lines);

  CHECK_EQ(env.commit(doc, 5, {{{"op", "layer.create"}}}).code(), std::string("REVISION_CONFLICT"));
  Call no_scope = env.commit(doc, 0, {{{"op", "layer.create"}}},
                             {{"policy", {{"principal", "user"}, {"scopes", Json::array()}, {"approved", true}}}});
  CHECK_EQ(no_scope.code(), std::string("PERMISSION_DENIED"));
  Call agent =
      env.commit(doc, 0, {{{"op", "layer.create"}}},
                 {{"origin", "agent"},
                  {"policy", {{"principal", "agent:x"}, {"scopes", {"document:write"}}, {"approved", false}}}});
  CHECK_EQ(agent.code(), std::string("PERMISSION_DENIED"));
  CHECK_EQ(env.snapshot(doc)["revision"].get<int>(), 0);
  Call approved =
      env.commit(doc, 0, {{{"op", "layer.create"}}},
                 {{"origin", "agent"},
                  {"policy", {{"principal", "agent:x"}, {"scopes", {"document:write"}}, {"approved", true}}}});
  CHECK(approved.ok());
  CHECK_EQ(approved.result()["revision"].get<int>(), 1);
  CHECK_EQ(env.journal_lines(doc), lines + 1);
}

TEST(service_idempotent_replay) {
  Env env;
  Call c1 = env.call("document.create", {{"width", 64}, {"height", 64}}, {}, {{"idempotency_key", "create-1"}});
  Call c2 = env.call("document.create", {{"width", 64}, {"height", 64}}, {}, {{"idempotency_key", "create-1"}});
  REQUIRE(c1.ok() && c2.ok());
  CHECK_EQ(c1.result()["document_id"], c2.result()["document_id"]);
  CHECK(c2.response.value("replayed", false));
  CHECK(env.kernel.document("D2") == nullptr);
  std::string doc = c1.result()["document_id"];
  std::string bg = c1.result()["nodes"][0]["id"];
  Json ops = {stroke(bg, "brush", {10, 10, 20, 20})};
  Call a = env.commit(doc, 0, ops, Json::object());
  REQUIRE(a.ok());
  Json tx_ops = {stroke(bg, "eraser", {30, 30})};
  Call k1 = env.commit(doc, 1, tx_ops);
  REQUIRE(k1.ok());
  Call first =
      env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 2}}, {}, {{"idempotency_key", "u-1"}});
  Call again =
      env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 2}}, {}, {{"idempotency_key", "u-1"}});
  REQUIRE(first.ok() && again.ok());
  CHECK_EQ(first.result()["revision"], again.result()["revision"]);
  CHECK_EQ(env.snapshot(doc)["revision"].get<int>(), 3);
  CHECK_EQ(env.call("history.list", {{"document_id", doc}}).result()["cursor"].get<int>(), 1);
  Call conflict1 =
      env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 99}}, {}, {{"idempotency_key", "r-x"}});
  Call conflict2 =
      env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 3}}, {}, {{"idempotency_key", "r-x"}});
  CHECK_EQ(conflict1.code(), std::string("REVISION_CONFLICT"));
  CHECK_EQ(conflict2.code(), std::string("REVISION_CONFLICT"));
  CHECK(conflict2.response.value("replayed", false));
  for (int i = 0; i < 300; ++i) {
    env.call("document.snapshot", {{"document_id", doc}}, {}, {{"idempotency_key", "ignored"}});
    env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 1000 + i}}, {},
             {{"idempotency_key", "k" + std::to_string(i)}});
  }
  CHECK(env.service.cached_keys() <= kIdempotencyCapacity);
  Call evicted =
      env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 3}}, {}, {{"idempotency_key", "u-1"}});
  CHECK(evicted.ok());
  CHECK(!evicted.response.value("replayed", false));
  CHECK_EQ(evicted.result()["revision"].get<int>(), 4);
}

TEST(service_undo_redo_bit_identical) {
  Env env;
  Json snap = env.create(600, 400);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  Call a = env.commit(doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "Paint"}}}}});
  REQUIRE(a.ok());
  CHECK(a.result()["affected"]["structure"].get<bool>());
  std::string paint = a.result()["affected"]["created"][0];
  Call b = env.commit(doc, 1, {stroke(paint, "brush", {100, 100, 300, 250, 520, 380}, 60)});
  REQUIRE(b.ok());
  CHECK(!b.result()["affected"]["structure"].get<bool>());
  REQUIRE(b.result()["affected"]["rects"].size() == 1);
  std::vector<std::uint8_t> layer_b = env.read_layer(doc, paint);
  std::vector<std::uint8_t> comp_b = env.read_composite(doc);
  std::uint64_t gen_b = env.snapshot(doc)["nodes"][1]["generation"];
  Call c = env.commit(
      doc, 2, {stroke(paint, "eraser", {300, 250}, 80), stroke(bg, "brush", {10, 10, 590, 390}, 30, {0, 0, 0})});
  REQUIRE(c.ok());
  CHECK_EQ(c.result()["affected"]["rects"].size(), static_cast<std::size_t>(2));
  std::vector<std::uint8_t> layer_c = env.read_layer(doc, paint);
  std::vector<std::uint8_t> comp_c = env.read_composite(doc);
  std::vector<std::uint8_t> bg_c = env.read_layer(doc, bg);
  CHECK(layer_b != layer_c);

  Call u = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 3}});
  REQUIRE(u.ok());
  CHECK_EQ(u.result()["revision"].get<int>(), 4);
  CHECK_EQ(u.result()["affected"]["rects"].size(), static_cast<std::size_t>(2));
  CHECK(env.read_layer(doc, paint) == layer_b);
  CHECK(env.read_composite(doc) == comp_b);
  std::uint64_t gen_u = env.snapshot(doc)["nodes"][1]["generation"];
  CHECK(gen_u > gen_b);
  Call r = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 4}});
  REQUIRE(r.ok());
  CHECK(env.read_layer(doc, paint) == layer_c);
  CHECK(env.read_layer(doc, bg) == bg_c);
  CHECK(env.read_composite(doc) == comp_c);
  CHECK(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 5}}).ok());
  CHECK(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 6}}).ok());
  Call drop = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 7}});
  REQUIRE(drop.ok());
  CHECK(drop.result()["affected"]["structure"].get<bool>());
  CHECK_EQ(drop.result()["affected"]["deleted"][0].get<std::string>(), paint);
  CHECK_EQ(drop.result()["snapshot"]["nodes"].size(), static_cast<std::size_t>(1));
  CHECK_EQ(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 8}}).code(),
           std::string("INVALID_ARGUMENT"));
  Call back = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 8}});
  REQUIRE(back.ok());
  CHECK_EQ(back.result()["affected"]["created"][0].get<std::string>(), paint);
  Json hist = env.call("history.list", {{"document_id", doc}}).result();
  CHECK_EQ(hist["entries"].size(), static_cast<std::size_t>(3));
  CHECK_EQ(hist["cursor"].get<int>(), 1);
  CHECK_EQ(hist["entries"][1]["revision"].get<int>(), 2);
  Call fresh = env.commit(doc, 9, {{{"op", "layer.rename"}, {"target_id", paint}, {"args", {{"name", "P2"}}}}});
  REQUIRE(fresh.ok());
  hist = env.call("history.list", {{"document_id", doc}}).result();
  CHECK_EQ(hist["entries"].size(), static_cast<std::size_t>(2));
  CHECK_EQ(hist["cursor"].get<int>(), 2);
  CHECK_EQ(env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 10}}).code(),
           std::string("INVALID_ARGUMENT"));

  std::vector<std::uint8_t> before_delete = env.read_layer(doc, bg);
  Call del = env.commit(doc, 10, {{{"op", "layer.delete"}, {"target_id", bg}}});
  REQUIRE(del.ok());
  CHECK_EQ(del.result()["snapshot"]["nodes"].size(), static_cast<std::size_t>(1));
  Call undel = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 11}});
  REQUIRE(undel.ok());
  CHECK_EQ(undel.result()["snapshot"]["nodes"][0]["id"].get<std::string>(), bg);
  CHECK(env.read_layer(doc, bg) == before_delete);
  CHECK_EQ(
      env.commit(doc, 12, {{{"op", "layer.delete"}, {"target_id", bg}}, {{"op", "layer.delete"}, {"target_id", paint}}})
          .code(),
      std::string("INVALID_ARGUMENT"));
}

TEST(service_layer_ops) {
  Env env;
  Json snap = env.create(512, 300);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  Call a = env.commit(doc, 0,
                      {{{"op", "layer.create"}, {"args", {{"name", "Top"}, {"fill", {255, 0, 0, 255}}}}},
                       {{"op", "layer.create"}, {"args", {{"name", "Under"}, {"index", 1}}}}});
  REQUIRE(a.ok());
  Json nodes = a.result()["snapshot"]["nodes"];
  REQUIRE(nodes.size() == 3);
  CHECK_EQ(nodes[1]["name"].get<std::string>(), std::string("Under"));
  CHECK_EQ(nodes[2]["name"].get<std::string>(), std::string("Top"));
  std::string top = nodes[2]["id"];
  std::string under = nodes[1]["id"];
  CHECK_EQ(a.result()["affected"]["rects"].size(), static_cast<std::size_t>(1));
  Call meta = env.commit(doc, 1,
                         {{{"op", "layer.opacity.set"}, {"target_id", top}, {"args", {{"opacity", 0.5}}}},
                          {{"op", "layer.blend.set"}, {"target_id", top}, {"args", {{"mode", "multiply"}}}},
                          {{"op", "layer.rename"}, {"target_id", top}, {"args", {{"name", "Red"}}}}});
  REQUIRE(meta.ok());
  CHECK(meta.result()["affected"]["structure"].get<bool>());
  CHECK_EQ(meta.result()["affected"]["rects"].size(), static_cast<std::size_t>(0));
  CHECK_EQ(meta.result()["affected"]["objects"][0].get<std::string>(), top);
  Json topnode = meta.result()["snapshot"]["nodes"][2];
  CHECK_EQ(topnode["opacity"].get<double>(), 0.5);
  CHECK_EQ(topnode["blend_mode"].get<std::string>(), std::string("multiply"));
  std::vector<std::uint8_t> comp = env.read_composite(doc);
  CHECK_EQ(comp[0], 255);
  CHECK_EQ(comp[1], 128);
  CHECK_EQ(comp[3], 255);
  Call dup = env.commit(doc, 2, {{{"op", "layer.duplicate"}, {"target_id", top}}});
  REQUIRE(dup.ok());
  CHECK_EQ(dup.result()["snapshot"]["nodes"][3]["name"].get<std::string>(), std::string("Red copy"));
  CHECK_EQ(dup.result()["snapshot"]["nodes"][3]["blend_mode"].get<std::string>(), std::string("multiply"));
  std::string copy = dup.result()["affected"]["created"][0];
  Call reorder = env.commit(doc, 3, {{{"op", "layer.reorder"}, {"target_id", copy}, {"args", {{"index", 0}}}}});
  REQUIRE(reorder.ok());
  CHECK_EQ(reorder.result()["snapshot"]["nodes"][0]["id"].get<std::string>(), copy);
  CHECK(reorder.result()["affected"]["structure"].get<bool>());
  Call hide = env.commit(
      doc, 4,
      {{{"op", "layer.visibility.set"}, {"target_id", copy}, {"args", {{"visible", false}}}},
       {{"op", "pixels.clear"}, {"target_id", top}, {"args", {{"rect", {{"x", 0}, {"y", 0}, {"w", 256}, {"h", 300}}}}}},
       {{"op", "fill.apply"},
        {"target_id", under},
        {"args", {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 10}, {"y", 10}, {"w", 5}, {"h", 5}}}}}}});
  REQUIRE(hide.ok());
  Json rects = hide.result()["affected"]["rects"];
  CHECK_EQ(rects.size(), static_cast<std::size_t>(2));
  std::vector<std::uint8_t> top_px = env.read_layer(doc, top);
  CHECK_EQ(top_px[3], 0);
  CHECK_EQ(top_px[(0 * 512 + 300) * 4 + 3], 255);
  Call move =
      env.commit(doc, 5, {{{"op", "layer.translate"}, {"target_id", under}, {"args", {{"dx", 100}, {"dy", -5}}}}});
  REQUIRE(move.ok());
  Json mr = move.result()["affected"]["rects"][0];
  CHECK_EQ(mr["x"].get<int>(), 10);
  CHECK_EQ(mr["y"].get<int>(), 5);
  CHECK_EQ(mr["w"].get<int>(), 105);
  CHECK_EQ(mr["h"].get<int>(), 10);
  std::vector<std::uint8_t> under_px = env.read_layer(doc, under);
  CHECK_EQ(under_px[(5 * 512 + 110) * 4 + 2], 255);
  CHECK_EQ(under_px[(10 * 512 + 10) * 4 + 3], 0);
  Call merge = env.commit(doc, 6, {{{"op", "layer.merge_down"}, {"target_id", under}}});
  REQUIRE(merge.ok());
  CHECK_EQ(merge.result()["affected"]["deleted"][0].get<std::string>(), under);
  std::vector<std::uint8_t> bg_px = env.read_layer(doc, bg);
  CHECK_EQ(bg_px[(5 * 512 + 110) * 4 + 0], 0);
  CHECK_EQ(bg_px[(5 * 512 + 110) * 4 + 2], 255);
  CHECK_EQ(env.commit(doc, 7, {{{"op", "layer.merge_down"}, {"target_id", copy}}}).code(),
           std::string("INVALID_ARGUMENT"));
  Call thumb = env.call("layer.thumbnail", {{"document_id", doc}, {"layer_id", top}, {"max", 64}});
  REQUIRE(thumb.ok());
  CHECK_EQ(thumb.result()["width"].get<int>(), 64);
  CHECK_EQ(thumb.result()["height"].get<int>(), 38);
  CHECK_EQ(thumb.binary.size, static_cast<std::size_t>(64 * 38 * 4));
  Call warn =
      env.call("edit.validate", {{"document_id", doc},
                                 {"transaction",
                                  {{"transaction_id", "v1"},
                                   {"expected_revision", 7},
                                   {"origin", "human"},
                                   {"policy", {{"principal", "u"}, {"scopes", {"document:write"}}, {"approved", true}}},
                                   {"operations", {stroke(top, "brush", {-500, -500})}}}}});
  REQUIRE(warn.ok());
  CHECK_EQ(warn.result()["warnings"].size(), static_cast<std::size_t>(1));
  CHECK_EQ(env.snapshot(doc)["revision"].get<int>(), 7);
}

TEST(service_image_place_and_export) {
  Env env;
  Json snap = env.create(40, 30, "transparent");
  std::string doc = snap["document_id"];
  std::vector<std::uint8_t> png = tiny_png(3, 2, 7);
  Call place = env.commit(
      doc, 0, {{{"op", "image.place"}, {"args", {{"name", "Img"}, {"x", 5}, {"y", 6}, {"binary_index", 0}}}}},
      Json::object(), png);
  REQUIRE(place.ok());
  std::string img = place.result()["affected"]["created"][0];
  Json bounds = place.result()["snapshot"]["nodes"][1]["bounds"];
  CHECK_EQ(bounds["x"].get<int>(), 5);
  CHECK_EQ(bounds["w"].get<int>(), 3);
  std::vector<std::uint8_t> px = env.read_layer(doc, img);
  CHECK_EQ(px[(6 * 40 + 5) * 4], 7);
  CHECK_EQ(px[(6 * 40 + 5) * 4 + 3], 255);
  std::vector<std::uint8_t> second = tiny_png(2, 2, 99);
  std::vector<std::uint8_t> container;
  auto put32 = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      container.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
  };
  put32(2);
  put32(static_cast<std::uint32_t>(png.size()));
  container.insert(container.end(), png.begin(), png.end());
  put32(static_cast<std::uint32_t>(second.size()));
  container.insert(container.end(), second.begin(), second.end());
  Call two = env.commit(doc, 1,
                        {{{"op", "image.place"}, {"args", {{"x", 0}, {"y", 0}, {"binary_index", 1}}}},
                         {{"op", "image.place"}, {"args", {{"x", 38}, {"y", 28}, {"binary_index", 0}}}}},
                        Json::object(), container);
  REQUIRE(two.ok());
  CHECK_EQ(two.result()["affected"]["created"].size(), static_cast<std::size_t>(2));
  CHECK_EQ(
      env.commit(doc, 2, {{{"op", "image.place"}, {"args", {{"x", 0}, {"y", 0}}}}}, Json::object(), {1, 2, 3}).code(),
      std::string("INVALID_ARGUMENT"));
  Call exported = env.call("document.export_png", {{"document_id", doc}});
  REQUIRE(exported.ok());
  CHECK_EQ(exported.result()["bytes"].get<std::size_t>(), exported.binary.size);
  Image image;
  std::string error;
  REQUIRE(decode_png(exported.binary.bytes(), exported.binary.size, image, error));
  CHECK(image.rgba == env.read_composite(doc));
  std::vector<std::uint8_t> exported_png(exported.binary.bytes(), exported.binary.bytes() + exported.binary.size);
  Call opened = env.call("document.open_png", {{"name", "Opened"}}, exported_png);
  REQUIRE(opened.ok());
  CHECK_EQ(opened.result()["width"].get<int>(), 40);
  std::string doc2 = opened.result()["document_id"];
  CHECK(env.read_composite(doc2) == image.rgba);
  CHECK_EQ(env.call("document.open_png", {{"name", "x"}}, {1, 2, 3}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(service_journal_records) {
  Env env;
  Json snap = env.create(300, 300);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0, {stroke(bg, "brush", {250, 250, 270, 270}, 30)}).ok());
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 1}}).ok());
  std::ifstream in(env.journal.path_for(doc));
  std::vector<Json> records;
  std::string line;
  while (std::getline(in, line)) {
    records.push_back(Json::parse(line));
  }
  REQUIRE(records.size() == 3);
  CHECK_EQ(records[0]["kind"].get<std::string>(), std::string("create"));
  CHECK_EQ(records[1]["kind"].get<std::string>(), std::string("commit"));
  CHECK_EQ(records[1]["journal_id"].get<std::string>(), std::string("j-1"));
  CHECK_EQ(records[1]["transaction"]["operations"].size(), static_cast<std::size_t>(1));
  CHECK_EQ(records[1]["tiles"].size(), static_cast<std::size_t>(4));
  CHECK_EQ(records[1]["tiles"][0]["sha256"].get<std::string>().size(), static_cast<std::size_t>(64));
  CHECK_EQ(records[2]["kind"].get<std::string>(), std::string("undo"));
  CHECK_EQ(records[2]["tiles"].size(), static_cast<std::size_t>(4));
  CHECK_EQ(records[2]["tiles"][0]["sha256"], records[0]["tiles"][0]["sha256"]);
  CHECK(records[1]["tiles"][0]["sha256"] != records[0]["tiles"][0]["sha256"]);
  const Raster &raster = env.kernel.document(doc)->state.layers[0].raster;
  const Tile *t = raster.tile(1, 1);
  REQUIRE(t != nullptr);
  CHECK_EQ(to_hex(sha256(t->px, kTileBytes)), records[0]["tiles"][3]["sha256"].get<std::string>());
  REQUIRE(env.commit(doc, 2, {stroke(bg, "brush", {285, 285}, 10)}).ok());
  std::ifstream again(env.journal.path_for(doc));
  std::vector<Json> all;
  while (std::getline(again, line)) {
    all.push_back(Json::parse(line));
  }
  REQUIRE(all.size() == 4);
  REQUIRE(all[3]["tiles"].size() == 1);
  const Raster &now = env.kernel.document(doc)->state.layers[0].raster;
  CHECK_EQ(all[3]["tiles"][0]["sha256"].get<std::string>(), to_hex(sha256(now.tile(1, 1)->px, kTileBytes)));
  CHECK(all[3]["tiles"][0]["sha256"] != records[0]["tiles"][3]["sha256"]);
}

TEST(service_flood_and_gradient) {
  Env env;
  Json snap = env.create(600, 400);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  Call a =
      env.commit(doc, 0,
                 {{{"op", "layer.create"}, {"args", {{"name", "Top"}}}},
                  {{"op", "fill.apply"},
                   {"target_id", bg},
                   {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 300}, {"y", 100}, {"w", 50}, {"h", 50}}}}}}});
  REQUIRE(a.ok());
  std::string top = a.result()["affected"]["created"][0];
  std::vector<std::uint8_t> bg_before = env.read_layer(doc, bg);
  std::vector<std::uint8_t> top_before = env.read_layer(doc, top);
  std::vector<std::uint8_t> comp_before = env.read_composite(doc);
  Json flood{{"op", "fill.flood"},
             {"target_id", top},
             {"args",
              {{"x", 5},
               {"y", 5},
               {"color", {0, 0, 255, 255}},
               {"tolerance", 0},
               {"contiguous", true},
               {"sample", "composite"},
               {"clip", nullptr}}}};
  Json gradient{{"op", "gradient.apply"},
                {"target_id", bg},
                {"args",
                 {{"kind", "linear"},
                  {"x0", 0},
                  {"y0", 0},
                  {"x1", 600},
                  {"y1", 0},
                  {"from", {0, 0, 0, 255}},
                  {"to", {255, 255, 255, 255}},
                  {"opacity", 1},
                  {"clip", {{"x", 0}, {"y", 300}, {"w", 600}, {"h", 100}}}}}};
  Call b = env.commit(doc, 1, {flood, gradient});
  REQUIRE(b.ok());
  Json rects = b.result()["affected"]["rects"];
  REQUIRE(rects.size() == 2);
  for (const Json &r : rects) {
    if (r["layer_id"] == top) {
      CHECK_EQ(r["w"].get<int>(), 600);
      CHECK_EQ(r["h"].get<int>(), 400);
    } else {
      CHECK_EQ(r["y"].get<int>(), 300);
      CHECK_EQ(r["h"].get<int>(), 100);
    }
  }
  std::vector<std::uint8_t> top_after = env.read_layer(doc, top);
  CHECK_EQ(top_after[(5 * 600 + 5) * 4 + 2], 255);
  CHECK_EQ(top_after[(120 * 600 + 320) * 4 + 3], 0);
  std::vector<std::uint8_t> bg_after = env.read_layer(doc, bg);
  CHECK_EQ(bg_after[(350 * 600 + 300) * 4], 128);
  CHECK_EQ(bg_after[(299 * 600 + 300) * 4], 255);
  CHECK_EQ(env.snapshot(doc)["nodes"][1]["bounds"]["w"].get<int>(), 600);

  Call u = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 2}});
  REQUIRE(u.ok());
  CHECK_EQ(u.result()["affected"]["rects"].size(), static_cast<std::size_t>(2));
  CHECK(env.read_layer(doc, bg) == bg_before);
  CHECK(env.read_layer(doc, top) == top_before);
  CHECK(env.read_composite(doc) == comp_before);
  REQUIRE(env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 3}}).ok());
  CHECK(env.read_layer(doc, top) == top_after);
  CHECK(env.read_layer(doc, bg) == bg_after);

  Json global = flood;
  global["args"]["sample"] = "layer";
  global["args"]["contiguous"] = false;
  global["target_id"] = bg;
  global["args"]["x"] = 310;
  global["args"]["y"] = 110;
  global["args"]["color"] = {0, 255, 0, 255};
  Call c = env.commit(doc, 4, {global});
  REQUIRE(c.ok());
  Json gr = c.result()["affected"]["rects"][0];
  CHECK_EQ(gr["x"].get<int>(), 300);
  CHECK_EQ(gr["w"].get<int>(), 50);
  CHECK_EQ(env.read_layer(doc, bg)[(110 * 600 + 310) * 4 + 1], 255);

  std::size_t lines = env.journal_lines(doc);
  Json zero = gradient;
  zero["args"]["x1"] = 0;
  CHECK_EQ(env.commit(doc, 5, {zero}).code(), std::string("INVALID_ARGUMENT"));
  Json kind = gradient;
  kind["args"]["kind"] = "conic";
  CHECK_EQ(env.commit(doc, 5, {kind}).code(), std::string("INVALID_ARGUMENT"));
  Json outside = flood;
  outside["args"]["x"] = 600;
  CHECK_EQ(env.commit(doc, 5, {outside}).code(), std::string("INVALID_ARGUMENT"));
  Json negative = flood;
  negative["args"]["y"] = -1;
  CHECK_EQ(env.commit(doc, 5, {negative}).code(), std::string("INVALID_ARGUMENT"));
  Json sample = flood;
  sample["args"]["sample"] = "merged";
  CHECK_EQ(env.commit(doc, 5, {sample}).code(), std::string("INVALID_ARGUMENT"));
  Json tol = flood;
  tol["args"]["tolerance"] = 256;
  CHECK_EQ(env.commit(doc, 5, {tol}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 5, {flood, zero}).code(), std::string("INVALID_ARGUMENT"));
  CHECK(env.read_layer(doc, top) == top_after);
  CHECK_EQ(env.snapshot(doc)["revision"].get<int>(), 5);
  CHECK_EQ(env.journal_lines(doc), lines);
  Json missed = flood;
  missed["args"]["clip"] = {{"x", 100}, {"y", 100}, {"w", 10}, {"h", 10}};
  Call warn =
      env.call("edit.validate", {{"document_id", doc},
                                 {"transaction",
                                  {{"transaction_id", "v1"},
                                   {"expected_revision", 5},
                                   {"origin", "human"},
                                   {"policy", {{"principal", "u"}, {"scopes", {"document:write"}}, {"approved", true}}},
                                   {"operations", {missed}}}}});
  REQUIRE(warn.ok());
  CHECK_EQ(warn.result()["warnings"].size(), static_cast<std::size_t>(1));
}

namespace {

Json canvas_resize(int w, int h, double ax, double ay, const Json &fill = nullptr) {
  Json args{{"width", w}, {"height", h}, {"anchor", {ax, ay}}};
  if (!fill.is_null()) {
    args["fill"] = fill;
  }
  return Json{{"op", "canvas.resize"}, {"target_id", ""}, {"args", args}};
}

Json image_resize(int w, int h, const std::string &resample) {
  return Json{
      {"op", "image.resize"}, {"target_id", ""}, {"args", {{"width", w}, {"height", h}, {"resample", resample}}}};
}

Json fill_rect(const std::string &layer, int x, int y, int w, int h, Json color) {
  return Json{{"op", "fill.apply"},
              {"target_id", layer},
              {"args", {{"color", color}, {"rect", {{"x", x}, {"y", y}, {"w", w}, {"h", h}}}}}};
}

std::array<int, 4> pixel_of(const std::vector<std::uint8_t> &bytes, int width, int x, int y) {
  const std::uint8_t *p = bytes.data() + (static_cast<std::size_t>(y) * width + x) * 4;
  return {p[0], p[1], p[2], p[3]};
}

}

TEST(service_canvas_resize_anchors) {
  struct Case {
    double ax, ay;
    int dx, dy;
  };
  const Case cases[] = {{0, 0, 0, 0}, {1, 0, 100, 0}, {0, 1, 0, 61}, {1, 1, 100, 61}, {0.5, 0.5, 50, 31}};
  for (const Case &k : cases) {
    Env env;
    Json snap = env.create(300, 200);
    std::string doc = snap["document_id"];
    std::string bg = snap["nodes"][0]["id"];
    Call a = env.commit(doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "Top"}}}}});
    REQUIRE(a.ok());
    std::string top = a.result()["affected"]["created"][0];
    REQUIRE(env.commit(doc, 1, {fill_rect(top, 0, 0, 10, 10, {255, 0, 0, 255})}).ok());
    std::uint64_t gen_bg = env.snapshot(doc)["nodes"][0]["generation"];
    std::uint64_t gen_top = env.snapshot(doc)["nodes"][1]["generation"];
    Call r = env.commit(doc, 2, {canvas_resize(400, 261, k.ax, k.ay, {10, 20, 30, 255})});
    REQUIRE(r.ok());
    const Json &snap2 = r.result()["snapshot"];
    CHECK_EQ(snap2["width"].get<int>(), 400);
    CHECK_EQ(snap2["height"].get<int>(), 261);
    const Json &aff = r.result()["affected"];
    CHECK_EQ(aff["structure"].get<bool>(), true);
    REQUIRE(aff["rects"].size() == 2);
    for (const Json &rect : aff["rects"]) {
      CHECK_EQ(rect["x"].get<int>(), 0);
      CHECK_EQ(rect["w"].get<int>(), 400);
      CHECK_EQ(rect["h"].get<int>(), 261);
    }
    CHECK(snap2["nodes"][0]["generation"].get<std::uint64_t>() > gen_bg);
    CHECK(snap2["nodes"][1]["generation"].get<std::uint64_t>() > gen_top);
    const Json &tb = snap2["nodes"][1]["bounds"];
    CHECK_EQ(tb["x"].get<int>(), k.dx);
    CHECK_EQ(tb["y"].get<int>(), k.dy);
    CHECK_EQ(tb["w"].get<int>(), 10);
    CHECK_EQ(tb["h"].get<int>(), 10);
    CHECK_EQ(snap2["nodes"][0]["bounds"]["w"].get<int>(), 400);
    std::vector<std::uint8_t> top_px = env.read_layer(doc, top);
    std::vector<std::uint8_t> bg_px = env.read_layer(doc, bg);
    REQUIRE(top_px.size() == 400u * 261u * 4u);
    CHECK((pixel_of(top_px, 400, k.dx, k.dy) == std::array<int, 4>{255, 0, 0, 255}));
    CHECK((pixel_of(top_px, 400, k.dx + 10, k.dy) == std::array<int, 4>{0, 0, 0, 0}));
    int ex = k.dx == 0 ? 399 : 0;
    int ey = k.dy == 0 ? 260 : 0;
    CHECK((pixel_of(bg_px, 400, ex, ey) == std::array<int, 4>{10, 20, 30, 255}));
    CHECK((pixel_of(top_px, 400, ex, ey) == std::array<int, 4>{0, 0, 0, 0}));
    CHECK((pixel_of(bg_px, 400, k.dx + 150, k.dy + 100) == std::array<int, 4>{255, 255, 255, 255}));
    CHECK((pixel_of(bg_px, 400, k.dx + 299, k.dy + 199) == std::array<int, 4>{255, 255, 255, 255}));
  }
}

TEST(service_canvas_resize_shrink_undo_redo_and_sharing) {
  Env env;
  Json snap = env.create(300, 300);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  Call a = env.commit(
      doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "Top"}}}}, stroke(bg, "brush", {40, 40, 260, 250}, 30)});
  REQUIRE(a.ok());
  std::string top = a.result()["affected"]["created"][0];
  REQUIRE(env.commit(doc, 1, {fill_rect(top, 100, 120, 7, 9, {0, 200, 0, 255})}).ok());
  Json before = env.snapshot(doc);
  std::vector<std::uint8_t> bg0 = env.read_layer(doc, bg);
  std::vector<std::uint8_t> top0 = env.read_layer(doc, top);
  std::vector<std::uint8_t> comp0 = env.read_composite(doc);
  const Tile *bg_tile = env.kernel.document(doc)->state.layers[0].raster.tile(0, 0);
  const Tile *top_tile = env.kernel.document(doc)->state.layers[1].raster.tile(0, 0);

  Call grow = env.commit(doc, 2, {canvas_resize(812, 812, 0.5, 0.5, {0, 0, 0, 255})});
  REQUIRE(grow.ok());
  const Document *d = env.kernel.document(doc);
  CHECK(d->state.layers[1].raster.tile(1, 1) == top_tile);
  CHECK(d->state.layers[0].raster.tile(1, 1) == bg_tile);
  CHECK(d->state.layers[0].raster.tile(2, 2) != nullptr);
  CHECK_EQ(grow.result()["snapshot"]["nodes"][1]["bounds"]["x"].get<int>(), 356);
  std::vector<std::uint8_t> bg1 = env.read_layer(doc, bg);
  std::vector<std::uint8_t> comp1 = env.read_composite(doc);
  CHECK((pixel_of(bg1, 812, 0, 0) == std::array<int, 4>{0, 0, 0, 255}));
  CHECK((pixel_of(bg1, 812, 811, 811) == std::array<int, 4>{0, 0, 0, 255}));
  CHECK((pixel_of(bg1, 812, 555, 555) == std::array<int, 4>{255, 255, 255, 255}));
  CHECK((pixel_of(bg1, 812, 556, 555) == std::array<int, 4>{0, 0, 0, 255}));

  Call shrink = env.commit(doc, 3, {canvas_resize(101, 51, 0.5, 0.5)});
  REQUIRE(shrink.ok());
  CHECK_EQ(shrink.result()["snapshot"]["width"].get<int>(), 101);
  std::vector<std::uint8_t> top2 = env.read_layer(doc, top);
  REQUIRE(top2.size() == 101u * 51u * 4u);
  CHECK((pixel_of(top2, 101, 1, 0) == std::array<int, 4>{0, 200, 0, 255}));
  CHECK((pixel_of(top2, 101, 0, 0) == std::array<int, 4>{0, 0, 0, 0}));
  CHECK_EQ(shrink.result()["snapshot"]["nodes"][1]["bounds"]["x"].get<int>(), 1);
  CHECK_EQ(shrink.result()["snapshot"]["nodes"][1]["bounds"]["y"].get<int>(), 0);
  CHECK_EQ(shrink.result()["snapshot"]["nodes"][1]["bounds"]["h"].get<int>(), 5);

  Call u1 = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 4}});
  REQUIRE(u1.ok());
  CHECK_EQ(u1.result()["snapshot"]["width"].get<int>(), 812);
  CHECK_EQ(u1.result()["affected"]["structure"].get<bool>(), true);
  CHECK_EQ(u1.result()["affected"]["rects"][0]["w"].get<int>(), 812);
  CHECK(env.read_layer(doc, bg) == bg1);
  CHECK(env.read_composite(doc) == comp1);
  Call u2 = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 5}});
  REQUIRE(u2.ok());
  Json after_undo = u2.result()["snapshot"];
  CHECK_EQ(after_undo["width"].get<int>(), 300);
  CHECK_EQ(after_undo["height"].get<int>(), 300);
  CHECK(env.read_layer(doc, bg) == bg0);
  CHECK(env.read_layer(doc, top) == top0);
  CHECK(env.read_composite(doc) == comp0);
  CHECK(env.kernel.document(doc)->state.layers[0].raster.tile(0, 0) == bg_tile);
  for (int i = 0; i < 2; ++i) {
    CHECK(after_undo["nodes"][i]["bounds"] == before["nodes"][i]["bounds"]);
    CHECK(after_undo["nodes"][i]["generation"].get<std::uint64_t>() >
          before["nodes"][i]["generation"].get<std::uint64_t>());
  }
  REQUIRE(env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 6}}).ok());
  CHECK(env.read_layer(doc, bg) == bg1);
  CHECK(env.read_composite(doc) == comp1);
  Call r2 = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 7}});
  REQUIRE(r2.ok());
  CHECK_EQ(r2.result()["snapshot"]["width"].get<int>(), 101);
  CHECK(env.read_layer(doc, top) == top2);

  std::ifstream in(env.journal.path_for(doc));
  std::string line;
  std::vector<Json> records;
  while (std::getline(in, line)) {
    records.push_back(Json::parse(line));
  }
  REQUIRE(records.size() == 9);
  CHECK_EQ(records[3]["canvas"]["width"].get<int>(), 812);
  CHECK_EQ(records[5]["canvas"]["width"].get<int>(), 812);
  CHECK_EQ(records[6]["canvas"]["width"].get<int>(), 300);
  CHECK_EQ(records[8]["canvas"]["width"].get<int>(), 101);
  CHECK_EQ(records[8]["kind"].get<std::string>(), std::string("redo"));
  CHECK(!records[2].contains("canvas"));
  std::size_t top_tiles = 0;
  for (const Json &t : records[3]["tiles"]) {
    top_tiles += t["layer_id"] == top ? 1 : 0;
    CHECK(!t["sha256"].is_null());
  }
  CHECK_EQ(top_tiles, static_cast<std::size_t>(1));
}

TEST(service_image_resize_undo_and_atomicity) {
  Env env;
  Json snap = env.create(600, 400);
  std::string doc = snap["document_id"];
  std::string bg = snap["nodes"][0]["id"];
  Call a = env.commit(doc, 0,
                      {{{"op", "layer.create"}, {"args", {{"name", "Top"}}}},
                       stroke(bg, "brush", {100, 100, 500, 300}, 60, Json::array({200, 30, 10}))});
  REQUIRE(a.ok());
  std::string top = a.result()["affected"]["created"][0];
  REQUIRE(env.commit(doc, 1, {fill_rect(top, 200, 100, 200, 100, {0, 0, 255, 255})}).ok());
  std::vector<std::uint8_t> bg0 = env.read_layer(doc, bg);
  std::vector<std::uint8_t> top0 = env.read_layer(doc, top);
  std::vector<std::uint8_t> comp0 = env.read_composite(doc);
  std::size_t lines = env.journal_lines(doc);

  CHECK_EQ(env.commit(doc, 2, {image_resize(0, 10, "bilinear")}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 2, {image_resize(16385, 10, "bilinear")}).code(), std::string("OUT_OF_BUDGET"));
  CHECK_EQ(env.commit(doc, 2, {image_resize(10, 10, "lanczos")}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 2, {canvas_resize(10, 10, 0.25, 0)}).code(), std::string("INVALID_ARGUMENT"));
  Json no_anchor = canvas_resize(10, 10, 0, 0);
  no_anchor["args"].erase("anchor");
  CHECK_EQ(env.commit(doc, 2, {no_anchor}).code(), std::string("INVALID_ARGUMENT"));
  Call bad = env.commit(doc, 2, {image_resize(300, 200, "bicubic"), fill_rect("L999", 0, 0, 1, 1, {0, 0, 0, 255})});
  CHECK_EQ(bad.code(), std::string("NOT_FOUND"));
  Call bad2 = env.commit(doc, 2, {canvas_resize(900, 900, 0, 0), fill_rect(top, 0, 0, 1, 1, {0, 0, 0})});
  CHECK_EQ(bad2.code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.snapshot(doc)["width"].get<int>(), 600);
  CHECK_EQ(env.snapshot(doc)["revision"].get<int>(), 2);
  CHECK(env.read_layer(doc, top) == top0);
  CHECK_EQ(env.journal_lines(doc), lines);

  Call ok = env.commit(doc, 2,
                       {image_resize(300, 200, "bicubic"), canvas_resize(400, 300, 0, 0, {9, 9, 9, 255}),
                        fill_rect(top, 350, 250, 10, 10, {0, 255, 0, 255})});
  REQUIRE(ok.ok());
  const Json &s2 = ok.result()["snapshot"];
  CHECK_EQ(s2["width"].get<int>(), 400);
  CHECK_EQ(s2["height"].get<int>(), 300);
  Json tb = s2["nodes"][1]["bounds"];
  CHECK_EQ(tb["x"].get<int>(), 99);
  CHECK_EQ(tb["y"].get<int>(), 49);
  CHECK_EQ(tb["w"].get<int>(), 261);
  CHECK_EQ(tb["h"].get<int>(), 211);
  std::vector<std::uint8_t> top1 = env.read_layer(doc, top);
  std::vector<std::uint8_t> bg1 = env.read_layer(doc, bg);
  CHECK((pixel_of(top1, 400, 150, 75) == std::array<int, 4>{0, 0, 255, 255}));
  CHECK((pixel_of(top1, 400, 100, 50) == std::array<int, 4>{0, 0, 255, 255}));
  CHECK((pixel_of(top1, 400, 99, 75) == std::array<int, 4>{0, 0, 0, 0}));
  CHECK((pixel_of(top1, 400, 99, 49) == std::array<int, 4>{0, 0, 255, 1}));
  CHECK((pixel_of(top1, 400, 355, 255) == std::array<int, 4>{0, 255, 0, 255}));
  CHECK((pixel_of(bg1, 400, 350, 10) == std::array<int, 4>{9, 9, 9, 255}));
  CHECK((pixel_of(bg1, 400, 10, 10) == std::array<int, 4>{255, 255, 255, 255}));
  for (const Json &r : ok.result()["affected"]["rects"]) {
    CHECK_EQ(r["w"].get<int>(), 400);
    CHECK_EQ(r["h"].get<int>(), 300);
  }

  Call u = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 3}});
  REQUIRE(u.ok());
  CHECK_EQ(u.result()["snapshot"]["width"].get<int>(), 600);
  CHECK_EQ(u.result()["affected"]["rects"][0]["w"].get<int>(), 600);
  CHECK(env.read_layer(doc, bg) == bg0);
  CHECK(env.read_layer(doc, top) == top0);
  CHECK(env.read_composite(doc) == comp0);
  Call r = env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 4}});
  REQUIRE(r.ok());
  CHECK(r.result()["snapshot"]["nodes"][1]["bounds"] == tb);
  CHECK(env.read_layer(doc, top) == top1);
  CHECK(env.read_layer(doc, bg) == bg1);

  Json same = image_resize(400, 300, "nearest");
  Call warn =
      env.call("edit.validate", {{"document_id", doc},
                                 {"transaction",
                                  {{"transaction_id", "v1"},
                                   {"expected_revision", 5},
                                   {"origin", "human"},
                                   {"policy", {{"principal", "u"}, {"scopes", {"document:write"}}, {"approved", true}}},
                                   {"operations", {same, canvas_resize(400, 300, 0.5, 0.5)}}}}});
  REQUIRE(warn.ok());
  CHECK_EQ(warn.result()["warnings"].size(), static_cast<std::size_t>(2));
}

namespace {

Json transform_op(const std::string &layer, std::vector<double> m, const std::string &resample = "bicubic") {
  return Json{{"op", "layer.transform"}, {"target_id", layer}, {"args", {{"matrix", m}, {"resample", resample}}}};
}

}

TEST(service_layer_transform) {
  Env env;
  Json snap = env.create(400, 300);
  std::string doc = snap["document_id"];
  Call a = env.commit(doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "Top"}}}}});
  REQUIRE(a.ok());
  std::string top = a.result()["affected"]["created"][0];
  REQUIRE(
      env.commit(doc, 1,
                 {stroke(top, "brush", {100, 100, 160, 130}, 40), fill_rect(top, 50, 200, 30, 20, {0, 90, 200, 255})})
          .ok());
  std::vector<std::uint8_t> top0 = env.read_layer(doc, top);
  std::vector<std::uint8_t> comp0 = env.read_composite(doc);
  Json before = env.snapshot(doc);
  std::size_t lines = env.journal_lines(doc);

  Call id = env.commit(doc, 2, {transform_op(top, {1, 0, 0, 1, 0, 0})});
  REQUIRE(id.ok());
  CHECK(id.result()["affected"]["rects"].empty());
  CHECK(env.read_layer(doc, top) == top0);
  CHECK_EQ(id.result()["snapshot"]["nodes"][1]["generation"], before["nodes"][1]["generation"]);

  Call moved = env.commit(doc, 3, {transform_op(top, {1, 0, 0, 1, 37, -12}, "bilinear")});
  REQUIRE(moved.ok());
  std::vector<std::uint8_t> via_transform = env.read_layer(doc, top);
  Json moved_rect = moved.result()["affected"]["rects"][0];
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 4}}).ok());
  Call translated =
      env.commit(doc, 5, {{{"op", "layer.translate"}, {"target_id", top}, {"args", {{"dx", 37}, {"dy", -12}}}}});
  REQUIRE(translated.ok());
  CHECK(env.read_layer(doc, top) == via_transform);
  CHECK(translated.result()["affected"]["rects"][0] == moved_rect);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 6}}).ok());
  CHECK(env.read_layer(doc, top) == top0);

  CHECK_EQ(env.commit(doc, 7, {transform_op(top, {1, 2, 2, 4, 0, 0})}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 7, {transform_op(top, {1, 0, 0, 1, 0})}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 7, {transform_op(top, {0.5, 0, 0, 0.5, 0, 0}, "cubic")}).code(),
           std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.commit(doc, 7, {transform_op("L999", {0.5, 0, 0, 0.5, 0, 0})}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(
      env.commit(doc, 7, {transform_op(top, {0.5, 0, 0, 0.5, 0, 0}), transform_op(top, {0, 0, 0, 0, 0, 0})}).code(),
      std::string("INVALID_ARGUMENT"));
  CHECK(env.read_layer(doc, top) == top0);

  const double r = 15.0 * 3.14159265358979323846 / 180.0;
  std::vector<double> rot = {std::cos(r), std::sin(r), -std::sin(r), std::cos(r), 30.5, -20.25};
  Call t = env.commit(doc, 7, {transform_op(top, rot)});
  REQUIRE(t.ok());
  const Json &aff = t.result()["affected"];
  CHECK_EQ(aff["structure"].get<bool>(), false);
  REQUIRE(aff["rects"].size() == 1);
  Json old_b = before["nodes"][1]["bounds"];
  Json new_b = t.result()["snapshot"]["nodes"][1]["bounds"];
  const Json &rect = aff["rects"][0];
  int ux0 = std::min(old_b["x"].get<int>(), new_b["x"].get<int>());
  int uy0 = std::min(old_b["y"].get<int>(), new_b["y"].get<int>());
  int ux1 = std::max(old_b["x"].get<int>() + old_b["w"].get<int>(), new_b["x"].get<int>() + new_b["w"].get<int>());
  CHECK_EQ(rect["x"].get<int>(), ux0);
  CHECK_EQ(rect["y"].get<int>(), uy0);
  CHECK_EQ(rect["w"].get<int>(), ux1 - ux0);
  CHECK(new_b != old_b);
  CHECK(t.result()["snapshot"]["nodes"][1]["generation"].get<std::uint64_t>() >
        before["nodes"][1]["generation"].get<std::uint64_t>());
  std::vector<std::uint8_t> top1 = env.read_layer(doc, top);
  std::vector<std::uint8_t> comp1 = env.read_composite(doc);
  CHECK(top1 != top0);
  Call u = env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 8}});
  REQUIRE(u.ok());
  CHECK(u.result()["snapshot"]["nodes"][1]["bounds"] == old_b);
  CHECK(env.read_layer(doc, top) == top0);
  CHECK(env.read_composite(doc) == comp0);
  REQUIRE(env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 9}}).ok());
  CHECK(env.read_layer(doc, top) == top1);
  CHECK(env.read_composite(doc) == comp1);
  CHECK_EQ(env.journal_lines(doc), lines + 8);
  Call caps = env.call("capabilities.list", Json::object());
  bool listed = false;
  for (const Json &op : caps.result()["ops"]) {
    listed = listed || op == "layer.transform";
  }
  CHECK(listed);
}
