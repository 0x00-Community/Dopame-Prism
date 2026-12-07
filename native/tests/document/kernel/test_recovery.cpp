#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"
#include "service_env.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

struct Stack {
  ThreadPool pool{4};
  Journal journal;
  AssetStore assets;
  Kernel kernel;
  Service service;
  int counter = 0;

  explicit Stack(const std::string &dir) : journal(dir), assets(dir), kernel(pool, journal, assets), service(kernel) {}

  Call call(const std::string &method, const Json &payload) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "q" + std::to_string(++counter)},
             {"method", method},
             {"payload", payload}};
    InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    OutFrame out = service.handle(in);
    Call c;
    c.response = Json::parse(out.json);
    c.binary = out.binary;
    return c;
  }

  Bytes read(const std::string &method, const Json &payload) {
    Call c = call(method, payload);
    return c.ok() ? Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size) : Bytes{};
  }
};

Bytes file_bytes(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_bytes(const std::string &path, const Bytes &bytes, std::size_t n) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(n));
}

struct Expected {
  Json nodes;
  std::map<std::string, Bytes> pixels;
  std::map<std::string, Bytes> masks;
  Bytes selection;
  Bytes composite;
  std::uint64_t revision = 0;
};

template <typename Caller> Expected capture(Caller &env, const std::string &doc) {
  Expected e;
  Json snap = env.call("document.snapshot", {{"document_id", doc}}).result();
  e.revision = snap["revision"];
  e.nodes = snap["nodes"];
  const int w = snap["width"];
  const int h = snap["height"];
  Json full{{"x", 0}, {"y", 0}, {"w", w}, {"h", h}};
  for (const Json &n : e.nodes) {
    const std::string id = n["id"];
    Call l = env.call("layer.read", {{"document_id", doc}, {"layer_id", id}});
    e.pixels[id] = Bytes(l.binary.bytes(), l.binary.bytes() + l.binary.size);
    if (n.contains("mask")) {
      Call m = env.call("mask.read", {{"document_id", doc}, {"layer_id", id}, {"rect", full}});
      e.masks[id] = Bytes(m.binary.bytes(), m.binary.bytes() + m.binary.size);
    }
  }
  Call s = env.call("selection.read", {{"document_id", doc}, {"rect", full}});
  e.selection = Bytes(s.binary.bytes(), s.binary.bytes() + s.binary.size);
  Call c = env.call("composite.read", {{"document_id", doc}});
  e.composite = Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  return e;
}

bool same_state(const Expected &a, const Expected &b) {
  if (a.revision != b.revision || a.nodes.size() != b.nodes.size() || a.composite != b.composite ||
      a.selection != b.selection || a.pixels != b.pixels || a.masks != b.masks) {
    return false;
  }
  for (std::size_t i = 0; i < a.nodes.size(); ++i) {
    for (const char *key : {"id", "name", "visible", "opacity", "blend_mode", "kind"}) {
      if (a.nodes[i][key] != b.nodes[i][key]) {
        return false;
      }
    }
    if (a.nodes[i].contains("mask") != b.nodes[i].contains("mask") ||
        a.nodes[i].contains("text") != b.nodes[i].contains("text")) {
      return false;
    }
  }
  return true;
}

Json sel_args(const char *kind, int x, int y, int w, int h) {
  return {{"mode", "replace"},
          {"shape", {{"kind", kind}, {"x", x}, {"y", y}, {"w", w}, {"h", h}}},
          {"antialias", true},
          {"feather", 0}};
}

}

TEST(recovery_restores_the_last_state_and_keeps_journaling) {
  Env env;
  Json snap = env.create(700, 520);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops, const Bytes &bin = {}) {
    Call c = env.commit(doc, rev, std::move(ops), Json::object(), bin);
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Paint"}}}}}));
  std::string paint = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
  REQUIRE(
      commit({{{"op", "fill.apply"},
               {"target_id", paint},
               {"args", {{"color", {30, 120, 220, 160}}, {"rect", {{"x", 50}, {"y", 40}, {"w", 400}, {"h", 300}}}}}}}));
  REQUIRE(commit({{{"op", "selection.set"}, {"args", sel_args("ellipse", 100, 80, 300, 220)}},
                  {{"op", "mask.add"}, {"target_id", paint}, {"args", {{"from", "selection"}}}}}));
  REQUIRE(commit({{{"op", "layer.blend.set"}, {"target_id", paint}, {"args", {{"mode", "multiply"}}}},
                  {{"op", "layer.opacity.set"}, {"target_id", paint}, {"args", {{"opacity", 0.7}}}}}));
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Gone"}}}}}));
  std::string gone = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][2]["id"];
  REQUIRE(commit({{{"op", "layer.delete"}, {"target_id", gone}}}));
  std::mt19937 rng(7);
  Bytes text(30 * 20 * 4);
  for (auto &v : text) {
    v = static_cast<std::uint8_t>(rng());
  }
  Json spec{{"content", "Hi"}, {"font", "Inter"}, {"size", 20},    {"color", {0, 0, 0}}, {"x", 600},
            {"y", 480},        {"align", "left"}, {"leading", 24}, {"antialias", true}};
  REQUIRE(commit({{{"op", "text.create"},
                   {"args",
                    {{"name", "Type"},
                     {"text", spec},
                     {"rect", {{"x", 600}, {"y", 470}, {"w", 30}, {"h", 20}}},
                     {"binary_index", 0}}}}},
                 text));
  REQUIRE(commit({{{"op", "canvas.crop"}, {"args", {{"x", 10}, {"y", 5}, {"w", 660}, {"h", 500}}}}}));
  REQUIRE(commit({{{"op", "selection.set"}, {"args", sel_args("rect", 20, 30, 200, 100)}}}));
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  ++rev;
  Expected before = capture(env, doc);

  Stack second(env.dir);
  Json listed = second.call("journal.list", Json::object()).result()["journals"];
  REQUIRE(listed.size() == 1);
  CHECK_EQ(listed[0]["journal_id"].get<std::string>(), doc);
  CHECK_EQ(listed[0]["revision"].get<std::uint64_t>(), before.revision);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["recovery"]["discarded_bytes"].get<int>(), 0);
  std::string doc2 = rec.result()["document_id"];
  CHECK(doc2 != doc);
  Expected after = capture(second, doc2);
  CHECK(same_state(before, after));
  CHECK(second.call("journal.list", Json::object()).result()["journals"].empty());

  Json tx{{"schema_version", "1.0"},
          {"transaction_id", "after-recovery"},
          {"document_id", doc2},
          {"expected_revision", after.revision},
          {"origin", "human"},
          {"label", "Fill"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations",
           {{{"op", "fill.apply"},
             {"target_id", paint},
             {"args", {{"color", {250, 10, 10, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 64}, {"h", 64}}}}}}}}};
  REQUIRE(second.call("edit.commit", {{"document_id", doc2}, {"transaction", tx}}).ok());
  Expected edited = capture(second, doc2);
  Stack third(env.dir);
  Call again = third.call("document.recover", {{"journal_id", doc2}});
  REQUIRE(again.ok());
  CHECK(same_state(edited, capture(third, again.result()["document_id"].get<std::string>())));
  CHECK(third.call("document.close", {{"document_id", again.result()["document_id"]}}).ok());
  CHECK(third.call("journal.list", Json::object()).result()["journals"].empty());
}

TEST(recovery_after_a_torn_write_lands_on_the_last_complete_revision) {
  Env env;
  Json snap = env.create(520, 300);
  std::string doc = snap["document_id"];
  std::map<std::uint64_t, Bytes> composites;
  composites[0] = env.read_composite(doc);
  std::uint64_t rev = 0;
  for (int i = 0; i < 4; ++i) {
    Call c = env.commit(doc, rev,
                        {{{"op", "fill.apply"},
                          {"target_id", snap["nodes"][0]["id"]},
                          {"args",
                           {{"color", {40 * i, 200 - 40 * i, 90, 255}},
                            {"rect", {{"x", 60 * i}, {"y", 30}, {"w", 200}, {"h", 200}}}}}}});
    REQUIRE(c.ok());
    rev = c.result()["revision"];
    composites[rev] = env.read_composite(doc);
  }
  const std::string jdir = env.dir + "/journal";
  const test_support::JournalFiles files = test_support::journal_for(jdir, doc);
  REQUIRE(files.logs.size() == 1);
  const Bytes wal = file_bytes(files.logs[0]);
  std::map<std::string, Bytes> others;
  for (const auto &e : std::filesystem::directory_iterator(jdir)) {
    if (e.path().string() != files.logs[0]) {
      others[e.path().filename().string()] = file_bytes(e.path().string());
    }
  }
  const std::string log_name = std::filesystem::path(files.logs[0]).filename().string();
  std::vector<std::size_t> ends;
  for (std::size_t i = 0; i < wal.size(); ++i) {
    if (wal[i] == '\n') {
      ends.push_back(i + 1);
    }
  }
  REQUIRE(ends.size() == 6);
  ends.erase(ends.begin());
  int checked = 0;
  for (std::size_t cut = ends[2] + 1; cut <= wal.size(); cut += 7) {
    const test_support::TempDir temp;
    const std::string &dir = temp.path();
    std::filesystem::create_directories(dir + "/journal");
    write_bytes(dir + "/journal/" + log_name, wal, cut);
    for (const auto &kv : others) {
      write_bytes(dir + "/journal/" + kv.first, kv.second, kv.second.size());
    }
    std::uint64_t expect = 0;
    for (std::size_t k = 0; k < ends.size(); ++k) {
      if (ends[k] <= cut) {
        expect = k;
      }
    }
    {
      Stack s(dir);
      Call rec = s.call("document.recover", {{"journal_id", doc}});
      REQUIRE(rec.ok());
      CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), expect);
      CHECK(s.read("composite.read", {{"document_id", rec.result()["document_id"]}}) == composites[expect]);
    }
    ++checked;
  }
  CHECK(checked > 10);
}

TEST(recovery_refuses_a_journal_whose_tiles_are_missing) {
  Env env;
  Json snap = env.create(300, 300);
  std::string doc = snap["document_id"];
  REQUIRE(
      env.commit(
             doc, 0,
             {{{"op", "fill.apply"}, {"target_id", snap["nodes"][0]["id"]}, {"args", {{"color", {9, 99, 199, 255}}}}}})
          .ok());
  const test_support::JournalFiles files = test_support::journal_for(env.dir + "/journal", doc);
  const std::string pack = files.packs.at(0);
  const Bytes bytes = file_bytes(pack);
  REQUIRE(bytes.size() > 1000);
  write_bytes(pack, bytes, 600);
  const auto wal_size = std::filesystem::file_size(files.logs.at(0));
  Stack s(env.dir);
  Call rec = s.call("document.recover", {{"journal_id", doc}});
  CHECK_EQ(rec.code(), std::string("INTERRUPTED"));
  CHECK_EQ(std::filesystem::file_size(files.logs.at(0)), wal_size);
  CHECK(s.call("journal.list", Json::object()).result()["journals"].size() == 1);
}

TEST(recovery_rolls_back_when_the_layout_cannot_be_published) {
  Env env;
  Json snap = env.create(300, 300);
  std::string doc = snap["document_id"];
  REQUIRE(
      env.commit(
             doc, 0,
             {{{"op", "fill.apply"}, {"target_id", snap["nodes"][0]["id"]}, {"args", {{"color", {9, 99, 199, 255}}}}}})
          .ok());
  Stack s(env.dir);
  auto names = [&] {
    std::vector<std::string> out;
    for (const auto &e : std::filesystem::directory_iterator(env.dir + "/journal")) {
      out.push_back(e.path().filename().string());
    }
    std::sort(out.begin(), out.end());
    return out;
  };
  const std::vector<std::string> before = names();
  {
    test_support::ArmedFault link("manifest.link", 1, test_support::FaultMode::Fail);
    Call rec = s.call("document.recover", {{"journal_id", doc}});
    CHECK_EQ(rec.code(), std::string("INTERNAL_ERROR"));
    CHECK_EQ(rec.response["error"]["details"].value("outcome", ""), std::string("not_committed"));
  }
  CHECK(names() == before);
  CHECK(s.call("journal.list", Json::object()).result()["journals"].size() == 1);
  Call again = s.call("document.recover", {{"journal_id", doc}});
  REQUIRE(again.ok());
  CHECK(again.result()["document_id"] != doc);
  CHECK(s.call("journal.list", Json::object()).result()["journals"].empty());
}

TEST(recovery_keeps_groups_adjustment_layers_and_styles) {
  Env env;
  Json snap = env.create(64, 48);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  auto nodes = [&]() { return env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"]; };
  const std::string bg = nodes()[0]["id"];
  REQUIRE(commit({{{"op", "fill.apply"}, {"target_id", bg}, {"args", {{"color", {40, 160, 90, 255}}}}}}));
  REQUIRE(commit({{{"op", "adjustment.create"},
                   {"args", {{"kind", "hue_saturation"}, {"hue", 120}, {"saturation", 30}, {"lightness", -10}}}}}));
  const std::string adj = nodes()[1]["id"];
  REQUIRE(commit(
      {{{"op", "fill.apply"},
        {"target_id", adj},
        {"args",
         {{"channel", "mask"}, {"color", {0, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 20}, {"h", 48}}}}}},
       {{"op", "layer.opacity.set"}, {"target_id", adj}, {"args", {{"opacity", 0.75}}}},
       {{"op", "layer.group"}, {"target_id", adj}, {"args", {{"name", "Looks"}}}}}));
  REQUIRE(commit({{{"op", "adjustment.update"},
                   {"target_id", adj},
                   {"args", {{"kind", "hue_saturation"}, {"hue", -60}, {"saturation", 30}, {"lightness", -10}}}}}));
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Styled"}, {"index", 1}}}}}));
  const std::string styled = nodes()[1]["id"];
  REQUIRE(commit({{{"op", "fill.apply"},
                   {"target_id", styled},
                   {"args", {{"color", {200, 30, 30, 255}}, {"rect", {{"x", 20}, {"y", 10}, {"w", 20}, {"h", 20}}}}}},
                  {{"op", "layer.style.set"},
                   {"target_id", styled},
                   {"args", {{"style", {{"drop_shadow", {{"distance", 4}, {"size", 4}}}, {"stroke", {{"size", 2}}}}}}}},
                  {{"op", "layer.fill.set"}, {"target_id", styled}, {"args", {{"fill", 0.4}}}}}));
  Json rounded{{"kind", "rounded_rect"}, {"x", 30}, {"y", 20}, {"w", 25}, {"h", 18}, {"radius", 6},
               {"fill", {20, 90, 200}}};
  REQUIRE(commit({{{"op", "shape.create"}, {"args", {{"shape", rounded}}}}}));
  REQUIRE(commit(
      {{{"op", "selection.set"},
        {"target_id", ""},
        {"args",
         {{"mode", "replace"},
          {"shape", {{"kind", "ellipse"}, {"x", 4}, {"y", 4}, {"w", 30}, {"h", 20}}},
          {"antialias", true},
          {"feather", 0}}}},
       {{"op", "channel.save"}, {"target_id", ""}, {"args", {{"name", "Saved"}}}},
       {{"op", "path.set"},
        {"target_id", ""},
        {"args",
         {{"name", "Outline"},
          {"subpaths", Json::array({Json{{"closed", true},
                                         {"anchors",
                                          {Json::array({1.5, 2, 1.5, 2, 10, 2}), Json::array({30, 20, 25, 20, 30, 20}),
                                           Json::array({5, 40, 5, 40, 5, 40})}}}})}}}},
       {{"op", "quickmask.enter"}, {"target_id", ""}, {"args", Json::object()}}}));
  REQUIRE(commit({{{"op", "fill.apply"},
                   {"target_id", bg},
                   {"args",
                    {{"channel", "alpha"},
                     {"channel_id", "Q"},
                     {"color", {0, 0, 0, 255}},
                     {"rect", {{"x", 40}, {"y", 0}, {"w", 24}, {"h", 48}}}}}}}));
  REQUIRE(commit(
      {{{"op", "layer.locks.set"}, {"target_id", styled}, {"args", {{"transparent", true}, {"position", true}}}},
       {{"op", "document.guides.set"}, {"target_id", ""}, {"args", {{"h", {12.5, 40}}, {"v", {8}}}}}}));
  Expected before = capture(env, doc);

  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  Expected after = capture(second, rec.result()["document_id"].get<std::string>());
  CHECK(same_state(before, after));
  REQUIRE(after.nodes.size() == 5);
  CHECK_EQ(after.nodes[4]["shape"], before.nodes[4]["shape"]);
  CHECK_EQ(after.nodes[1]["style"], before.nodes[1]["style"]);
  CHECK_EQ(after.nodes[1]["fill"], before.nodes[1]["fill"]);
  CHECK_EQ(after.nodes[1]["locks"], before.nodes[1]["locks"]);
  CHECK(after.nodes[1]["locks"]["transparent"].get<bool>());
  const Json chans_before = env.call("document.snapshot", {{"document_id", doc}}).result()["channels"];
  const std::string recovered = rec.result()["document_id"];
  const Json chans_after = second.call("document.snapshot", {{"document_id", recovered}}).result()["channels"];
  REQUIRE(chans_after.size() == 2);
  CHECK_EQ(second.call("document.snapshot", {{"document_id", recovered}}).result()["paths"],
           env.call("document.snapshot", {{"document_id", doc}}).result()["paths"]);
  CHECK_EQ(second.call("document.snapshot", {{"document_id", recovered}}).result()["guides"],
           Json({{"h", {12.5, 40}}, {"v", {8}}}));
  CHECK_EQ(chans_after, chans_before);
  for (const Json &ch : chans_before) {
    const std::string cid = ch["id"];
    Call a = env.call("channel.read", {{"document_id", doc}, {"channel_id", cid}});
    Call b = second.call("channel.read", {{"document_id", recovered}, {"channel_id", cid}});
    REQUIRE(a.binary.size > 0);
    REQUIRE(a.binary.size == b.binary.size);
    CHECK(std::equal(a.binary.bytes(), a.binary.bytes() + a.binary.size, b.binary.bytes()));
  }
  CHECK_EQ(after.nodes[2]["adjustment"], before.nodes[2]["adjustment"]);
  CHECK_EQ(after.nodes[2]["parent_id"], before.nodes[2]["parent_id"]);
  CHECK_EQ(after.nodes[3]["kind"].get<std::string>(), std::string("group"));
}

namespace {

Json random_stroke(const std::string &layer, int seed) {
  Json dabs = Json::array();
  double x = (seed * 97) % 480 + 16;
  double y = (seed * 53) % 480 + 16;
  for (int k = 0; k < 20; ++k) {
    x = std::clamp(x + ((seed * 31 + k * 17) % 21 - 10), 0.0, 511.0);
    y = std::clamp(y + ((seed * 7 + k * 29) % 21 - 10), 0.0, 511.0);
    dabs.push_back(x);
    dabs.push_back(y);
  }
  return {
      {"op", "stroke.apply"},
      {"target_id", layer},
      {"args", {{"tool", "brush"}, {"color", {seed % 256, 90, 200}}, {"size", 60}, {"hardness", 0.8}, {"dabs", dabs}}}};
}

std::uint64_t file_size(const std::string &path) {
  std::error_code ec;
  const auto n = std::filesystem::file_size(path, ec);
  return ec ? 0 : static_cast<std::uint64_t>(n);
}


}

TEST(recovery_checkpoint_compacts_the_journal_and_recovers_after_it) {
  Env env;
  env.kernel.persistence().set_compaction(1 << 20, 1.5);
  Json snap = env.create(512, 512);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}));
  const std::string layer = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
  REQUIRE(commit({{{"op", "selection.set"},
                   {"target_id", ""},
                   {"args",
                    {{"mode", "replace"},
                     {"shape", {{"kind", "ellipse"}, {"x", 10}, {"y", 10}, {"w", 300}, {"h", 200}}},
                     {"antialias", true},
                     {"feather", 0}}}},
                  {{"op", "channel.save"}, {"target_id", ""}, {"args", Json::object()}}}));
  auto packs = [&] {
    std::uint64_t total = 0;
    for (const std::string &p : test_support::journal_for(env.dir + "/journal", doc).packs) {
      total += file_size(p);
    }
    return total;
  };
  std::uint64_t peak = 0;
  bool compacted = false;
  for (int i = 0; i < 60; ++i) {
    REQUIRE(commit({random_stroke(layer, i)}));
    env.kernel.persistence().settle(env.kernel.documents().find(doc));
    const std::uint64_t now = packs();
    compacted = compacted || now < peak;
    peak = std::max(peak, now);
  }
  env.kernel.persistence().settle(env.kernel.documents().find(doc));
  CHECK(compacted);
  CHECK(packs() < peak);
  std::vector<Json> records = test_support::journal_records(env.dir + "/journal", doc);
  REQUIRE(!records.empty());
  bool has_checkpoint = false;
  for (const Json &r : records) {
    if (r.value("kind", "") == "checkpoint") {
      has_checkpoint = true;
      CHECK_EQ(r["schema_version"].get<std::string>(), std::string("1.0"));
      CHECK(r["manifest"]["tiles"].get<int>() > 0);
      CHECK_EQ(r["manifest"]["sha256"].get<std::string>().size(), static_cast<std::size_t>(64));
    }
  }
  CHECK(has_checkpoint);
  CHECK_EQ(records.front().value("kind", ""), std::string("checkpoint"));
  CHECK(records.size() < 40);

  for (int i = 0; i < 5; ++i) {
    REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
    ++rev;
  }
  env.kernel.persistence().settle(env.kernel.documents().find(doc));
  Expected before = capture(env, doc);
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  const std::string recovered = rec.result()["document_id"];
  Expected after = capture(second, recovered);
  CHECK(same_state(before, after));
  CHECK_EQ(second.call("document.snapshot", {{"document_id", recovered}}).result()["channels"].size(),
           static_cast<std::size_t>(1));
}

TEST(recovery_checkpoint_leaves_only_the_new_layout) {
  Env env;
  Json snap = env.create(256, 256);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}));
  const std::string layer = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
  for (int i = 0; i < 12; ++i) {
    REQUIRE(commit({random_stroke(layer, i)}));
  }
  const test_support::JournalFiles old = test_support::journal_for(env.dir + "/journal", doc);
  env.kernel.persistence().set_compaction(1, 0.0);
  REQUIRE(commit({random_stroke(layer, 99)}));
  env.kernel.persistence().settle(env.kernel.documents().find(doc));
  const test_support::JournalFiles now = test_support::journal_for(env.dir + "/journal", doc);
  CHECK_EQ(test_support::journal_records(env.dir + "/journal", doc).size(), static_cast<std::size_t>(1));
  CHECK_EQ(now.logs.size(), static_cast<std::size_t>(2));
  for (const std::string &f : old.logs) {
    CHECK(!std::filesystem::exists(f));
  }
  for (const std::string &f : old.packs) {
    CHECK(!std::filesystem::exists(f));
  }
  CHECK(!std::filesystem::exists(old.manifest));
  std::size_t files = 0;
  for (const auto &e : std::filesystem::directory_iterator(env.dir + "/journal")) {
    files += e.path().filename().string() != "requests.log" ? 1 : 0;
  }
  CHECK_EQ(files, now.logs.size() + now.packs.size() + 1);
  Expected before = capture(env, doc);
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK(same_state(before, capture(second, rec.result()["document_id"].get<std::string>())));
}

TEST(recovery_partial_compaction_keeps_the_base_pack) {
  Env env;
  Json snap = env.create(512, 512);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    env.kernel.persistence().settle(env.kernel.documents().find(doc));
    return c.ok();
  };
  auto layout = [&] { return test_support::journal_for(env.dir + "/journal", doc).layout; };
  REQUIRE(commit({{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}));
  const std::string layer = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
  auto flood = [&](std::uint8_t r) {
    return Json{{"op", "fill.apply"},
                {"target_id", layer},
                {"args", {{"color", {r, 80, 40, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 512}, {"h", 512}}}}}};
  };
  env.kernel.persistence().set_compaction(1, 0.0, 2.0);
  REQUIRE(commit({flood(10)}));
  const Json first = layout();
  REQUIRE(first["logs"].size() == 2 && first["logs"][0].contains("pack"));
  CHECK(first["packs"].empty());
  const std::string pack = env.dir + "/journal/" + first["logs"][0]["pack"].get<std::string>();
  struct stat full{};
  REQUIRE(::stat(pack.c_str(), &full) == 0);
  env.kernel.persistence().set_compaction(UINT64_MAX, 0.0, 0.4);
  REQUIRE(commit({flood(20)}));
  REQUIRE(commit({flood(30)}));
  env.kernel.persistence().set_compaction(1, 0.0, 0.4);
  REQUIRE(commit({flood(40)}));
  const Json second_layout = layout();
  struct stat partial{};
  REQUIRE(::stat(pack.c_str(), &partial) == 0);
  CHECK_EQ(partial.st_ino, full.st_ino);
  CHECK(std::find(second_layout["packs"].begin(), second_layout["packs"].end(), Json(first["logs"][0]["pack"])) !=
        second_layout["packs"].end());
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  ++rev;
  env.kernel.persistence().settle(env.kernel.documents().find(doc));
  CHECK_EQ(test_support::wal_chain(env.journal, doc).size(), static_cast<std::size_t>(2));
  Expected before = capture(env, doc);
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), rev);
  CHECK(same_state(before, capture(second, rec.result()["document_id"].get<std::string>())));
}

TEST(recovery_keeps_fill_layers) {
  Env env;
  Json snap = env.create(64, 48);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "fill_layer.create"},
                   {"args", {{"fill", {{"kind", "gradient"}, {"style", "radial"}, {"from", {255, 0, 0}}}}}}}}));
  REQUIRE(commit({{{"op", "selection.set"},
                   {"target_id", ""},
                   {"args",
                    {{"mode", "replace"},
                     {"shape", {{"kind", "rect"}, {"x", 8}, {"y", 8}, {"w", 20}, {"h", 20}}},
                     {"antialias", false},
                     {"feather", 0}}}},
                  {{"op", "fill_layer.create"}, {"args", {{"fill", {{"kind", "solid"}, {"color", {10, 20, 30}}}}}}}}));
  Expected before = capture(env, doc);
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  Expected after = capture(second, rec.result()["document_id"].get<std::string>());
  CHECK(same_state(before, after));
  REQUIRE(after.nodes.size() == 3);
  CHECK_EQ(after.nodes[1]["fill_layer"], before.nodes[1]["fill_layer"]);
  CHECK_EQ(after.nodes[2]["fill_layer"], before.nodes[2]["fill_layer"]);
  CHECK_EQ(after.nodes[2]["kind"].get<std::string>(), std::string("fill"));
  const std::string recovered = rec.result()["document_id"];
  Json tx{{"schema_version", "1.0"},
          {"transaction_id", "edit-fill"},
          {"document_id", recovered},
          {"expected_revision", after.revision},
          {"origin", "human"},
          {"label", "Fill"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations",
           {{{"op", "fill_layer.update"},
             {"target_id", after.nodes[2]["id"]},
             {"args", {{"fill", {{"kind", "solid"}, {"color", {1, 2, 3}}}}}}}}}};
  Call edit = second.call("edit.commit", {{"document_id", recovered}, {"transaction", tx}});
  CHECK(edit.ok());
}

TEST(pattern_fill_layers_tile_rescale_and_survive_recovery) {
  Env env;
  Json snap = env.create(16, 8, Json::array({0, 0, 0, 0}));
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  const std::vector<std::uint8_t> tile = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
  auto create = [&](int w, const std::vector<std::uint8_t> &bin) {
    Call c = env.commit(
        doc, rev,
        Json::array({{{"op", "fill_layer.create"},
                      {"args", {{"fill", {{"kind", "pattern"}, {"w", w}, {"h", 1}, {"binary_index", 0}}}}}}}),
        Json::object(), bin);
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  CHECK_EQ(create(3, tile).code(), std::string("INVALID_ARGUMENT"));
  Call made = create(4, tile);
  REQUIRE(made.ok());
  const Json node = env.snapshot(doc)["nodes"][1];
  CHECK_EQ(node["fill_layer"]["kind"].get<std::string>(), std::string("pattern"));
  const std::string layer = node["id"];
  const auto px = env.read_layer(doc, layer);
  for (int x = 0; x < 16; ++x) {
    for (int c = 0; c < 4; ++c) {
      CHECK_EQ(+px[(static_cast<std::size_t>(5) * 16 + x) * 4 + c], +tile[static_cast<std::size_t>(x % 4) * 4 + c]);
    }
  }
  Call scaled =
      env.commit(doc, rev,
                 Json::array({{{"op", "fill_layer.update"},
                               {"target_id", layer},
                               {"args", {{"fill", {{"kind", "pattern"}, {"w", 4}, {"h", 1}, {"scale", 200}}}}}}}));
  REQUIRE(scaled.ok());
  rev = scaled.result()["revision"];
  const auto wide = env.read_layer(doc, layer);
  CHECK_EQ(+wide[(static_cast<std::size_t>(2) * 16 + 2) * 4 + 1], 191);
  CHECK_EQ(+wide[(static_cast<std::size_t>(2) * 16 + 2) * 4 + 0], 64);
  CHECK(wide != px);
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["nodes"][1]["fill_layer"]["scale"].get<int>(), 200);
  const std::string recovered = rec.result()["document_id"];
  Json tx{{"schema_version", "1.0"},
          {"transaction_id", "rescale"},
          {"document_id", recovered},
          {"expected_revision", rec.result()["revision"]},
          {"origin", "human"},
          {"label", "Fill"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations",
           {{{"op", "fill_layer.update"},
             {"target_id", layer},
             {"args", {{"fill", {{"kind", "pattern"}, {"w", 4}, {"h", 1}, {"scale", 100}}}}}}}}};
  REQUIRE(second.call("edit.commit", {{"document_id", recovered}, {"transaction", tx}}).ok());
  Call read = second.call("layer.read", {{"document_id", recovered}, {"layer_id", layer}});
  REQUIRE(read.ok());
  CHECK(std::vector<std::uint8_t>(read.binary.bytes(), read.binary.bytes() + read.binary.size) == px);
}

TEST(layer_comps_are_stored_undone_and_recovered) {
  Env env;
  Json snap = env.create(8, 8);
  std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  const Json comps = Json::array({{{"name", "Comp 1"}, {"layers", {{layer, {{"visible", false}}}}}}});
  Call set = env.commit(doc, 0,
                        Json::array({{{"op", "document.comps.set"}, {"target_id", ""}, {"args", {{"comps", comps}}}}}));
  REQUIRE(set.ok());
  CHECK_EQ(env.snapshot(doc)["comps"], comps);
  CHECK_EQ(
      env.commit(doc, 1, Json::array({{{"op", "document.comps.set"}, {"target_id", ""}, {"args", {{"comps", 3}}}}}))
          .code(),
      std::string("INVALID_ARGUMENT"));
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 1}}).ok());
  CHECK(env.snapshot(doc)["comps"].empty());
  REQUIRE(env.call("edit.redo", {{"document_id", doc}, {"expected_revision", 2}}).ok());
  CHECK_EQ(env.snapshot(doc)["comps"], comps);
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["comps"], comps);
}

TEST(pattern_overlay_style_tiles_reuses_and_survives_recovery) {
  Env env;
  Json snap = env.create(16, 8, Json::array({0, 0, 0, 0}));
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops, const std::vector<std::uint8_t> &bin = {}) {
    Call c = env.commit(doc, rev, std::move(ops), Json::object(), bin);
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(commit(Json::array({{{"op", "layer.create"}, {"args", {{"name", "Shape"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(
      commit(Json::array(
                 {{{"op", "fill.apply"},
                   {"target_id", layer},
                   {"args", {{"color", {128, 128, 128, 255}}, {"rect", {{"x", 4}, {"y", 0}, {"w", 8}, {"h", 8}}}}}}}))
          .ok());
  const std::vector<std::uint8_t> tile = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128};
  auto style = [&](const std::string &id, double opacity, bool pixels) {
    Json po{{"enabled", true}, {"pattern_id", id}, {"w", 4}, {"h", 1}, {"opacity", opacity}};
    if (pixels) {
      po["binary_index"] = 0;
    }
    return Json::array(
        {{{"op", "layer.style.set"}, {"target_id", layer}, {"args", {{"style", {{"pattern_overlay", po}}}}}}});
  };
  CHECK_EQ(commit(style("p1", 1.0, false)).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(commit(style("p1", 1.0, true), std::vector<std::uint8_t>(tile.begin(), tile.end() - 4)).code(),
           std::string("INVALID_ARGUMENT"));
  REQUIRE(commit(style("p1", 1.0, true), tile).ok());
  auto channel = [&](auto &s, const std::string &d) {
    Call c = s.call("layer.read", {{"document_id", d}, {"layer_id", layer}, {"channel", "pattern_overlay"}});
    CHECK(c.ok());
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  const auto px = channel(env, doc);
  for (int x = 0; x < 16; ++x) {
    const std::uint8_t *p = px.data() + (static_cast<std::size_t>(3) * 16 + x) * 4;
    const std::uint8_t *want = tile.data() + static_cast<std::size_t>(x % 4) * 4;
    if (x < 4 || x >= 12) {
      CHECK_EQ(+p[3], 0);
    } else {
      CHECK_EQ(+p[0], +want[0]);
      CHECK_EQ(+p[1], +want[1]);
      CHECK_EQ(+p[3], +want[3]);
    }
  }
  Call green = env.call("composite.read", {{"document_id", doc}, {"rect", {{"x", 5}, {"y", 3}, {"w", 1}, {"h", 1}}}});
  CHECK_EQ(+green.binary.bytes()[1], 255);
  CHECK_EQ(+green.binary.bytes()[0], 0);
  REQUIRE(commit(style("p1", 0.5, false)).ok());
  CHECK_EQ(env.snapshot(doc)["nodes"][1]["style"]["pattern_overlay"]["opacity"].get<double>(), 0.5);
  CHECK(channel(env, doc) == px);
  CHECK_EQ(commit(style("p2", 0.5, false)).code(), std::string("INVALID_ARGUMENT"));
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK(channel(second, rec.result()["document_id"]) == px);
}

TEST(layers_keep_pixels_outside_the_canvas) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  std::string doc = snap["document_id"];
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
  auto move = [&](int dx, int dy) {
    return commit(Json::array({{{"op", "layer.translate"}, {"target_id", layer}, {"args", {{"dx", dx}, {"dy", dy}}}}}));
  };
  auto node = [&]() { return env.snapshot(doc)["nodes"][1]; };
  auto red_at = [&](int x, int y) {
    const auto px = env.read_layer(doc, layer);
    const int w = env.snapshot(doc)["width"];
    return px[(static_cast<std::size_t>(y) * w + x) * 4] == 255 &&
           px[(static_cast<std::size_t>(y) * w + x) * 4 + 3] == 255;
  };
  REQUIRE(move(40, 0).ok());
  CHECK(node()["bounds"]["w"].get<int>() == 0);
  CHECK_EQ(node()["content_bounds"]["x"].get<int>(), 80);
  CHECK_EQ(node()["content_bounds"]["w"].get<int>(), 16);
  Call ghost = env.call("layer.read",
                        {{"document_id", doc}, {"layer_id", layer}, {"channel", "outside"}, {"dx", -40}, {"dy", 0}});
  REQUIRE(ghost.ok());
  Call fitted =
      env.call("layer.read", {{"document_id", doc}, {"layer_id", layer}, {"channel", "outside"}, {"fit", true}});
  REQUIRE(fitted.ok());
  CHECK_EQ(+fitted.binary.bytes()[(5 * 64 + 5) * 4], 255);
  CHECK_EQ(+fitted.binary.bytes()[(5 * 64 + 5) * 4 + 3], 255);
  CHECK_EQ(+fitted.binary.bytes()[(5 * 64 + 20) * 4 + 3], 0);
  CHECK(std::vector<std::uint8_t>(ghost.binary.bytes(), ghost.binary.bytes() + ghost.binary.size) == original);
  REQUIRE(move(-40, 0).ok());
  CHECK(env.read_layer(doc, layer) == original);
  CHECK(!node().contains("outside"));
  REQUIRE(move(16, 0).ok());
  CHECK(red_at(63, 10));
  CHECK_EQ(node()["content_bounds"]["w"].get<int>(), 16);
  REQUIRE(move(-16, 0).ok());
  CHECK(env.read_layer(doc, layer) == original);
  REQUIRE(move(40, 0).ok());
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}}).ok());
  ++rev;
  CHECK(env.read_layer(doc, layer) == original);
  REQUIRE(move(40, 0).ok());
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["nodes"][1]["content_bounds"]["x"].get<int>(), 80);
  REQUIRE(commit(Json::array({{{"op", "canvas.resize"},
                               {"target_id", ""},
                               {"args", {{"width", 128}, {"height", 32}, {"anchor", {0, 0}}}}}}))
              .ok());
  CHECK(red_at(88, 16));
  CHECK(!node().contains("outside"));
  REQUIRE(commit(Json::array({{{"op", "canvas.crop"},
                               {"target_id", ""},
                               {"args", {{"x", 0}, {"y", 0}, {"w", 64}, {"h", 32}, {"delete_cropped", false}}}}}))
              .ok());
  CHECK_EQ(node()["content_bounds"]["x"].get<int>(), 80);
  REQUIRE(commit(Json::array({{{"op", "image.rotate"}, {"target_id", ""}, {"args", {{"rotation", "180"}}}}})).ok());
  CHECK_EQ(node()["content_bounds"]["x"].get<int>(), -32);
  CHECK_EQ(node()["content_bounds"]["y"].get<int>(), 8);
  REQUIRE(move(48, 0).ok());
  CHECK(red_at(16, 8));
  CHECK(red_at(31, 23));
  Call grown = commit(Json::array({{{"op", "layer.transform"},
                                    {"target_id", layer},
                                    {"args", {{"matrix", {4, 0, 0, 4, 0, 0}}, {"resample", "nearest"}}}}}));
  REQUIRE(grown.ok());
  CHECK_EQ(node()["content_bounds"]["x"].get<int>(), 64);
  REQUIRE(commit(Json::array({{{"op", "layer.transform"},
                               {"target_id", layer},
                               {"args", {{"matrix", {0.25, 0, 0, 0.25, 0, 0}}, {"resample", "nearest"}}}}}))
              .ok());
  CHECK(red_at(20, 12));
  CHECK(red_at(27, 19));
  REQUIRE(move(48, 0).ok());
  REQUIRE(
      commit(Json::array(
                 {{{"op", "canvas.crop"}, {"target_id", ""}, {"args", {{"x", 0}, {"y", 0}, {"w", 32}, {"h", 32}}}}}))
          .ok());
  CHECK(!node().contains("outside"));
  REQUIRE(commit(Json::array(
                     {{{"op", "fill.apply"},
                       {"target_id", layer},
                       {"args", {{"color", {255, 0, 0, 255}}, {"rect", {{"x", 8}, {"y", 8}, {"w", 16}, {"h", 16}}}}}}}))
              .ok());
  REQUIRE(move(-16, 20).ok());
  REQUIRE(commit(Json::array({{{"op", "canvas.reveal_all"}, {"target_id", ""}, {"args", Json::object()}}})).ok());
  const Json revealed = env.snapshot(doc);
  CHECK_EQ(revealed["width"].get<int>(), 40);
  CHECK(revealed["height"].get<int>() > 32);
  CHECK(!node().contains("outside"));
}

TEST(layer_masks_keep_values_outside_the_canvas) {
  Env env;
  Json snap = env.create(64, 32, Json::array({0, 0, 0, 0}));
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  auto op = [](const std::string &name, const std::string &target, Json args) {
    return Json{{"op", name}, {"target_id", target}, {"args", std::move(args)}};
  };
  REQUIRE(commit(Json::array({{{"op", "layer.create"}, {"args", {{"name", "Block"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  const Json block{{"x", 40}, {"y", 8}, {"w", 16}, {"h", 16}};
  REQUIRE(commit(Json::array({op("fill.apply", layer, {{"color", {255, 0, 0, 255}}, {"rect", block}}),
                              op("mask.add", layer, {{"from", "hide_all"}}),
                              op("fill.apply", layer,
                                 {{"color", {255, 255, 255, 255}},
                                  {"rect", {{"x", 44}, {"y", 8}, {"w", 8}, {"h", 16}}},
                                  {"channel", "mask"}})}))
              .ok());
  auto mask = [&](auto &stack, const std::string &id) {
    return stack.read("mask.read", {{"document_id", id}, {"layer_id", layer}});
  };
  auto read_mask = [&]() {
    Call c = env.call("mask.read", {{"document_id", doc}, {"layer_id", layer}});
    return Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  auto node = [&]() { return env.snapshot(doc)["nodes"][1]; };
  auto move = [&](int dx, int dy) {
    return commit(Json::array({op("layer.translate", layer, {{"dx", dx}, {"dy", dy}})}));
  };
  const Bytes original = read_mask();
  const auto pixels = env.read_layer(doc, layer);
  CHECK_EQ(+original[10 * 64 + 48], 255);
  CHECK_EQ(+original[10 * 64 + 42], 0);

  REQUIRE(move(40, 0).ok());
  CHECK(node()["mask"].contains("outside"));
  const Bytes away = read_mask();
  CHECK(std::all_of(away.begin(), away.end(), [](std::uint8_t v) { return v == 0; }));
  Call ghost = env.call("layer.read",
                        {{"document_id", doc}, {"layer_id", layer}, {"channel", "outside"}, {"dx", -40}, {"dy", 0}});
  REQUIRE(ghost.ok());
  CHECK_EQ(+ghost.binary.bytes()[(10 * 64 + 48) * 4 + 3], 255);
  CHECK_EQ(+ghost.binary.bytes()[(10 * 64 + 42) * 4 + 3], 0);
  REQUIRE(move(-40, 0).ok());
  CHECK(read_mask() == original);
  CHECK(env.read_layer(doc, layer) == pixels);
  CHECK(!node()["mask"].contains("outside"));

  REQUIRE(
      commit(Json::array({op("layer.transform", layer, {{"matrix", {1, 0, 0, 1, 30, 0}}, {"resample", "nearest"}})}))
          .ok());
  CHECK(node()["mask"].contains("outside"));
  REQUIRE(
      commit(Json::array({op("layer.transform", layer, {{"matrix", {1, 0, 0, 1, -30, 0}}, {"resample", "nearest"}})}))
          .ok());
  CHECK(read_mask() == original);
  CHECK(env.read_layer(doc, layer) == pixels);

  REQUIRE(move(40, 0).ok());
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  const std::string doc2 = rec.result()["document_id"];
  CHECK(rec.result()["nodes"][1]["mask"].contains("outside"));
  Json tx{{"schema_version", "1.0"},
          {"transaction_id", "back"},
          {"document_id", doc2},
          {"expected_revision", rec.result()["revision"]},
          {"origin", "human"},
          {"label", "Move"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations", Json::array({op("layer.translate", layer, {{"dx", -40}, {"dy", 0}})})}};
  REQUIRE(second.call("edit.commit", {{"document_id", doc2}, {"transaction", tx}}).ok());
  CHECK(mask(second, doc2) == original);

  REQUIRE(commit(Json::array({op("canvas.resize", "", {{"width", 128}, {"height", 32}, {"anchor", {0, 0}}})})).ok());
  CHECK(!node()["mask"].contains("outside"));
  const Bytes wide = read_mask();
  CHECK_EQ(+wide[10 * 128 + 88], 255);
  CHECK_EQ(+wide[10 * 128 + 82], 0);
  CHECK_EQ(+wide[10 * 128 + 92], 0);
}

TEST(recovery_keeps_the_low_bytes_of_16_bit_documents) {
  Env env;
  Json snap = env.create(300, 4);
  std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  Json ramp = Json::array();
  for (int x = 0; x < 300; ++x) {
    const int v = x % 256;
    ramp.push_back({{"op", "fill.apply"},
                    {"target_id", bg},
                    {"args", {{"color", {v, v, v, 255}}, {"rect", {{"x", x}, {"y", 0}, {"w", 1}, {"h", 4}}}}}});
  }
  REQUIRE(commit(ramp));
  REQUIRE(commit({{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"depth", 16}}}}}));
  REQUIRE(commit({{{"op", "adjust.apply"}, {"target_id", bg}, {"args", {{"kind", "levels"}, {"out_white", 32}}}}}));
  const Layer &before = env.kernel.documents().get(doc)->state.layers[0];
  REQUIRE(before.low.width() == 300);

  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  const std::string recovered = rec.result()["document_id"];
  CHECK_EQ(second.call("document.snapshot", {{"document_id", recovered}}).result()["bit_depth"].get<int>(), 16);
  const Layer &after = second.kernel.documents().get(recovered)->state.layers[0];
  REQUIRE(after.low.width() == 300);
  int differing = 0;
  int distinct = 0;
  for (int x = 0; x < 300; ++x) {
    const std::uint8_t *a = before.low.pixel(x, 2);
    const std::uint8_t *b = after.low.pixel(x, 2);
    differing += (!a || !b || a[0] != b[0] || after.raster.pixel(x, 2)[0] != before.raster.pixel(x, 2)[0]) ? 1 : 0;
    distinct += a && a[0] != before.raster.pixel(x, 2)[0] ? 1 : 0;
  }
  CHECK_EQ(differing, 0);
  CHECK(distinct > 200);
}

TEST(recovery_restores_vector_masks) {
  Env env;
  Json snap = env.create(160, 120);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  auto a = [](double x, double y) { return Json::array({x, y, x, y, x, y}); };
  Json path = Json::array({Json{{"closed", true}, {"anchors", Json::array({a(20, 20), a(120, 30), a(70, 100)})}}});
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Masked"}, {"fill", {20, 160, 90, 255}}}}}}));
  std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(commit({{{"op", "vector_mask.add"}, {"target_id", layer}, {"args", {{"from", "path"}, {"subpaths", path}}}},
                  {{"op", "vector_mask.properties"}, {"target_id", layer}, {"args", {{"feather", 3.0}}}}}));
  REQUIRE(commit({{{"op", "layer.translate"}, {"target_id", layer}, {"args", {{"dx", 7}, {"dy", -4}}}}}));
  Expected before = capture(env, doc);
  const Json vm = env.snapshot(doc)["nodes"][1]["vector_mask"];
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  const std::string doc2 = rec.result()["document_id"];
  Expected after = capture(second, doc2);
  CHECK(before.composite == after.composite);
  const Json back = second.call("document.snapshot", {{"document_id", doc2}}).result();
  CHECK(back["nodes"][1]["vector_mask"]["subpaths"] == vm["subpaths"]);
  CHECK_EQ(back["nodes"][1]["vector_mask"]["feather"].get<double>(), 3.0);
  int real_paths = 0;
  for (const Json &p : back["paths"]) {
    real_paths += p.contains("vector_mask") ? 0 : 1;
  }
  CHECK_EQ(real_paths, 0);
}

TEST(recovery_keeps_an_indexed_palette) {
  Env env;
  Json snap = env.create(32, 32);
  std::string doc = snap["document_id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "image.mode"}, {"args", {{"color", "indexed"}, {"palette", "web"}, {"dither", "none"}}}}}).ok());
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["color_mode"].get<std::string>(), std::string("indexed"));
  CHECK_EQ(rec.result()["palette"].size(), static_cast<std::size_t>(216));
  const std::string doc2 = rec.result()["document_id"];
  const std::string bg = rec.result()["nodes"][0]["id"];
  const Json tx{{"schema_version", "1.0"},
                {"transaction_id", "tx-indexed-after-recover"},
                {"document_id", doc2},
                {"expected_revision", rec.result()["revision"]},
                {"origin", "human"},
                {"label", "fill"},
                {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
                {"operations", {{{"op", "fill.apply"}, {"target_id", bg}, {"args", {{"color", {10, 20, 30, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 4}}}}}}}}};
  REQUIRE(second.call("edit.commit", {{"document_id", doc2}, {"transaction", tx}}).ok());
  Call read = second.call("layer.read", {{"document_id", doc2}, {"layer_id", bg}, {"rect", {{"x", 0}, {"y", 0}, {"w", 1}, {"h", 1}}}});
  REQUIRE(read.ok());
  CHECK_EQ(+read.binary.bytes()[0] % 51, 0);
  CHECK_EQ(+read.binary.bytes()[2] % 51, 0);
}

TEST(recovery_keeps_duotone_inks) {
  Env env;
  Json snap = env.create(32, 32);
  std::string doc = snap["document_id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "image.mode"}, {"args", {{"color", "gray"}}}}}).ok());
  const Json inks = Json::array({Json{{"name", "Black"}, {"color", {0, 0, 0}}},
                                 Json{{"name", "Blue"}, {"color", {0, 80, 200}}, {"curve", {0, 4, 8, 16, 24, 32, 40, 48, 56, 64, 72, 76, 80}}}});
  REQUIRE(env.commit(doc, 1, {{{"op", "image.mode"}, {"args", {{"color", "duotone"}, {"inks", inks}}}}}).ok());
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["color_mode"].get<std::string>(), std::string("duotone"));
  CHECK_EQ(rec.result()["duotone"]["inks"].size(), static_cast<std::size_t>(2));
  CHECK_EQ(rec.result()["duotone"]["inks"][1]["curve"][12].get<double>(), 80.0);
  CHECK_EQ(rec.result()["duotone"]["stops"].size(), static_cast<std::size_t>(33));
}

TEST(recovery_keeps_bitmap_mode) {
  Env env;
  Json snap = env.create(16, 16);
  std::string doc = snap["document_id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "image.mode"}, {"args", {{"color", "gray"}}}}}).ok());
  REQUIRE(env.commit(doc, 1, {{{"op", "image.mode"}, {"args", {{"color", "bitmap"}, {"method", "threshold"}}}}}).ok());
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["color_mode"].get<std::string>(), std::string("bitmap"));
}

TEST(recovery_keeps_layer_color_labels) {
  Env env;
  Json snap = env.create(16, 16);
  std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "layer.color.set"}, {"target_id", bg}, {"args", {{"color", "green"}}}}}).ok());
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["nodes"][0]["color_label"].get<std::string>(), std::string("green"));
}

TEST(recovery_keeps_file_info) {
  Env env;
  Json snap = env.create(8, 8);
  std::string doc = snap["document_id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "document.info.set"}, {"args", {{"info", {{"title", "Kept"}}}}}}}).ok());
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["info"]["title"].get<std::string>(), std::string("Kept"));
}

TEST(pattern_stroke_reads_its_own_pattern_and_survives_recovery) {
  Env env;
  Json snap = env.create(24, 16, Json::array({0, 0, 0, 0}));
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops, const std::vector<std::uint8_t> &bin = {}) {
    Call c = env.commit(doc, rev, std::move(ops), Json::object(), bin);
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(commit(Json::array({{{"op", "layer.create"}, {"args", {{"name", "Shape"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(
      commit(Json::array(
                 {{{"op", "fill.apply"},
                   {"target_id", layer},
                   {"args", {{"color", {128, 128, 128, 255}}, {"rect", {{"x", 8}, {"y", 4}, {"w", 8}, {"h", 8}}}}}}}))
          .ok());
  const std::vector<std::uint8_t> stripes = {255, 0, 0, 255, 0, 0, 255, 255};
  const std::vector<std::uint8_t> solid = {0, 200, 0, 255};
  auto style = [&](bool overlay, bool pixels) {
    Json sp{{"pattern_id", "stripes"}, {"w", 2}, {"h", 1}};
    if (pixels) {
      sp["binary_index"] = overlay ? 1 : 0;
    }
    Json st{{"stroke", {{"size", 3}, {"position", "outside"}, {"fill_type", "pattern"}, {"pattern", sp}}}};
    if (overlay) {
      st["pattern_overlay"] = {{"pattern_id", "solid"}, {"w", 1}, {"h", 1}, {"binary_index", 0}};
    }
    return Json::array({{{"op", "layer.style.set"}, {"target_id", layer}, {"args", {{"style", st}}}}});
  };
  CHECK_EQ(commit(style(false, false)).code(), std::string("INVALID_ARGUMENT"));
  REQUIRE(commit(style(false, true), stripes).ok());
  auto read = [&](auto &s, const std::string &d, const char *channel) {
    Call c = s.call("layer.read", {{"document_id", d}, {"layer_id", layer}, {"channel", channel}});
    CHECK(c.ok());
    return std::vector<std::uint8_t>(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  const auto px = read(env, doc, "stroke");
  int checked = 0;
  for (int x = 5; x < 8; ++x) {
    const std::uint8_t *p = px.data() + (static_cast<std::size_t>(8) * 24 + x) * 4;
    CHECK_EQ(+p[3], 255);
    CHECK_EQ(+p[0], x % 2 == 0 ? 255 : 0);
    CHECK_EQ(+p[2], x % 2 == 0 ? 0 : 255);
    ++checked;
  }
  CHECK_EQ(checked, 3);
  CHECK_EQ(env.snapshot(doc)["nodes"][1]["style"]["stroke"]["fill_type"].get<std::string>(), std::string("pattern"));
  std::vector<std::uint8_t> both;
  auto u32 = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      both.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
  };
  u32(2);
  u32(static_cast<std::uint32_t>(solid.size()));
  both.insert(both.end(), solid.begin(), solid.end());
  u32(static_cast<std::uint32_t>(stripes.size()));
  both.insert(both.end(), stripes.begin(), stripes.end());
  REQUIRE(commit(style(true, true), both).ok());
  CHECK(read(env, doc, "stroke") == px);
  const auto overlay = read(env, doc, "pattern_overlay");
  const std::uint8_t *o = overlay.data() + (static_cast<std::size_t>(8) * 24 + 10) * 4;
  CHECK_EQ(+o[1], 200);
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  CHECK(exported.result()["export_report"].dump().find("pattern stroke") != std::string::npos);
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK(read(second, rec.result()["document_id"], "stroke") == px);
  CHECK(read(second, rec.result()["document_id"], "pattern_overlay") == overlay);
}

TEST(recovery_keeps_artboards) {
  Env env;
  Json snap = env.create(120, 80, "transparent");
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Kid"}}}}}));
  std::string kid = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
  REQUIRE(commit({{{"op", "fill.apply"}, {"target_id", kid}, {"args", {{"color", {30, 120, 220, 200}}}}}}));
  Json board{{"layers", {kid}},
             {"rect", {{"x", 10}, {"y", 10}, {"w", 50}, {"h", 40}}},
             {"background", "custom"},
             {"color", {200, 40, 10}},
             {"preset", "Web"}};
  REQUIRE(commit({{{"op", "artboard.create"}, {"args", board}}}));
  REQUIRE(commit({{{"op", "artboard.create"},
                   {"args", {{"rect", {{"x", -20}, {"y", 0}, {"w", 20}, {"h", 20}}}, {"background", "black"}}}}}));
  Expected before = capture(env, doc);
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  const std::string doc2 = rec.result()["document_id"];
  Expected after = capture(second, doc2);
  CHECK(same_state(before, after));
  int boards = 0;
  for (std::size_t i = 0; i < before.nodes.size(); ++i) {
    CHECK_EQ(before.nodes[i].value("artboard", Json()).dump(), after.nodes[i].value("artboard", Json()).dump());
    boards += before.nodes[i].contains("artboard") ? 1 : 0;
  }
  CHECK_EQ(boards, 2);
  CHECK(second.call("document.close", {{"document_id", doc2}}).ok());
}

TEST(recovery_keeps_knockout_after_a_restart) {
  Env env;
  Json snap = env.create(8, 8);
  std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "layer.create"}, {"args", {{"name", "Top"}, {"fill", {0, 0, 255, 255}}}}}}).ok());
  const std::string top = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(env.commit(doc, 1, {{{"op", "layer.knockout.set"}, {"target_id", top}, {"args", {{"knockout", "deep"}}}},
                              {{"op", "layer.fill.set"}, {"target_id", top}, {"args", {{"fill", 0.5}}}}})
              .ok());
  const Bytes before = Bytes(env.read_composite(doc));
  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["nodes"][1]["knockout"].get<std::string>(), std::string("deep"));
  CHECK(!rec.result()["nodes"][0].contains("knockout"));
  CHECK(second.read("composite.read", {{"document_id", rec.result()["document_id"]}}) == before);
  (void)bg;
}
