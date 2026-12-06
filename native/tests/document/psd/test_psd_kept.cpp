#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/assets/store/asset_store.hpp"
#include "editor/base/sha256.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <array>
#include <string>
#include <utility>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;
using Blocks = std::vector<std::pair<std::string, Bytes>>;

struct Out {
  Bytes data;
  void u8(std::uint8_t v) { data.push_back(v); }
  void u16(std::uint16_t v) {
    u8(static_cast<std::uint8_t>(v >> 8));
    u8(static_cast<std::uint8_t>(v));
  }
  void u32(std::uint32_t v) {
    u16(static_cast<std::uint16_t>(v >> 16));
    u16(static_cast<std::uint16_t>(v));
  }
  void key(const std::string &k) { data.insert(data.end(), k.begin(), k.end()); }
  void bytes(const Bytes &b) { data.insert(data.end(), b.begin(), b.end()); }
};

struct Resource {
  std::uint16_t id;
  std::string name;
  Bytes data;
};

struct SourceLayer {
  std::string name;
  std::uint8_t r, g, b;
  Blocks blocks;
};

Bytes pattern(std::size_t n, std::uint8_t seed) {
  Bytes out(n);
  for (std::size_t i = 0; i < n; ++i) {
    out[i] = static_cast<std::uint8_t>(seed + i * 37);
  }
  return out;
}

const int kW = 8;
const int kH = 6;

Bytes source_psd(const std::vector<SourceLayer> &layers, const std::vector<Resource> &resources, const Blocks &globals) {
  Out info;
  info.u16(static_cast<std::uint16_t>(layers.size()));
  std::vector<Bytes> channels;
  for (const SourceLayer &l : layers) {
    info.u32(0);
    info.u32(0);
    info.u32(kH);
    info.u32(kW);
    info.u16(4);
    const int ids[4] = {-1, 0, 1, 2};
    const std::uint8_t values[4] = {255, l.r, l.g, l.b};
    for (int c = 0; c < 4; ++c) {
      Out ch;
      ch.u16(0);
      for (int i = 0; i < kW * kH; ++i) {
        ch.u8(values[c]);
      }
      info.u16(static_cast<std::uint16_t>(ids[c]));
      info.u32(static_cast<std::uint32_t>(ch.data.size()));
      channels.push_back(ch.data);
    }
    info.key("8BIM");
    info.key("norm");
    info.u8(255);
    info.u8(0);
    info.u8(0x08);
    info.u8(0);
    Out extra;
    extra.u32(0);
    extra.u32(0);
    extra.u8(static_cast<std::uint8_t>(l.name.size()));
    extra.key(l.name);
    while ((extra.data.size() - 8) % 4 != 0) {
      extra.u8(0);
    }
    for (const auto &[key, data] : l.blocks) {
      extra.key("8BIM");
      extra.key(key);
      extra.u32(static_cast<std::uint32_t>(data.size()));
      extra.bytes(data);
      if (data.size() % 2 != 0) {
        extra.u8(0);
      }
    }
    info.u32(static_cast<std::uint32_t>(extra.data.size()));
    info.bytes(extra.data);
  }
  for (const Bytes &ch : channels) {
    info.bytes(ch);
  }
  while (info.data.size() % 4 != 0) {
    info.u8(0);
  }
  Out res;
  for (const Resource &r : resources) {
    res.key("8BIM");
    res.u16(r.id);
    res.u8(static_cast<std::uint8_t>(r.name.size()));
    res.key(r.name);
    if ((r.name.size() + 1) % 2 != 0) {
      res.u8(0);
    }
    res.u32(static_cast<std::uint32_t>(r.data.size()));
    res.bytes(r.data);
    if (r.data.size() % 2 != 0) {
      res.u8(0);
    }
  }
  Out glob;
  for (const auto &[key, data] : globals) {
    glob.key("8BIM");
    glob.key(key);
    glob.u32(static_cast<std::uint32_t>(data.size()));
    glob.bytes(data);
  }
  Out f;
  f.key("8BPS");
  f.u16(1);
  for (int i = 0; i < 6; ++i) {
    f.u8(0);
  }
  f.u16(3);
  f.u32(kH);
  f.u32(kW);
  f.u16(8);
  f.u16(3);
  f.u32(0);
  f.u32(static_cast<std::uint32_t>(res.data.size()));
  f.bytes(res.data);
  f.u32(static_cast<std::uint32_t>(4 + info.data.size() + 4 + glob.data.size()));
  f.u32(static_cast<std::uint32_t>(info.data.size()));
  f.bytes(info.data);
  f.u32(0);
  f.bytes(glob.data);
  f.u16(0);
  for (int c = 0; c < 3; ++c) {
    for (int i = 0; i < kW * kH; ++i) {
      f.u8(255);
    }
  }
  return f.data;
}

const Blocks kTyped = {{"lyid", pattern(4, 1)},  {"TySh", pattern(13, 2)}, {"shmd", pattern(10, 3)},
                       {"zzzz", pattern(7, 4)},  {"lmfx", pattern(16, 5)}, {"fxrp", pattern(16, 6)}};
const Blocks kPlaced = {{"lyid", pattern(4, 7)}, {"SoLd", pattern(24, 8)}, {"PlLd", pattern(9, 9)}};
const Blocks kGlobals = {{"Txt2", pattern(8, 10)}, {"Patt", pattern(12, 11)}, {"lnk2", pattern(20, 12)}};
const std::vector<Resource> kResources = {{1005, "", pattern(16, 13)}, {1036, "", pattern(28, 14)},
                                          {1050, "", pattern(22, 15)}, {1057, "", pattern(9, 16)},
                                          {4000, "Note", pattern(5, 17)}};

Bytes source() {
  return source_psd({{"Placed", 10, 200, 30, kPlaced}, {"Typed", 200, 40, 10, kTyped}}, kResources, kGlobals);
}

ThreadPool &kpool() {
  static ThreadPool p(4);
  return p;
}

template <typename Caller>
std::string upload(Caller &env, const Bytes &bytes) {
  Call b = env.call("asset.begin", {{"name", "in.psd"}, {"size", bytes.size()}, {"chunk_bytes", kMinChunkBytes}});
  if (!b.ok()) {
    return "";
  }
  std::string id = b.result()["asset_id"];
  env.call("asset.chunk", {{"asset_id", id}, {"offset", 0}, {"sha256", to_hex(sha256(bytes.data(), bytes.size()))}},
           bytes);
  env.call("asset.commit", {{"asset_id", id}});
  return id;
}

template <typename Caller>
PsdDocument exported(Caller &env, const std::string &doc, Json *report = nullptr) {
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  PsdDocument psd;
  if (!out.ok()) {
    return psd;
  }
  if (report) {
    *report = out.result()["export_report"];
  }
  const std::size_t size = out.result()["size"];
  Bytes file;
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", out.result()["asset_id"]}, {"offset", at}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  std::string error;
  CHECK(read_psd(file.data(), file.size(), psd, error, kpool()));
  return psd;
}

Blocks blocks_of(const PsdLayer &l) {
  Blocks out;
  for (const PsdBlock &b : l.kept) {
    out.push_back({b.key, b.data});
  }
  return out;
}

Blocks without(const Blocks &all, std::initializer_list<const char *> keys) {
  Blocks out;
  for (const auto &b : all) {
    bool drop = false;
    for (const char *k : keys) {
      drop = drop || b.first == k;
    }
    if (!drop) {
      out.push_back(b);
    }
  }
  return out;
}

Blocks globals_of(const PsdDocument &psd) {
  Blocks out;
  for (const PsdBlock &b : psd.globals) {
    out.push_back({b.key, b.data});
  }
  return out;
}

bool same_resources(const PsdDocument &psd, const std::vector<Resource> &want) {
  std::vector<Resource> got;
  for (const PsdResource &r : psd.resources) {
    got.push_back({r.id, r.name, r.data});
  }
  if (got.size() != want.size()) {
    return false;
  }
  for (std::size_t i = 0; i < got.size(); ++i) {
    if (got[i].id != want[i].id || got[i].name != want[i].name || got[i].data != want[i].data) {
      return false;
    }
  }
  return true;
}

bool mentions(const Json &list, const std::string &text) {
  for (const Json &line : list) {
    if (line.get<std::string>().find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

struct Restarted {
  ThreadPool pool{4};
  Journal journal;
  AssetStore assets;
  Kernel kernel;
  Service service;
  int counter = 0;

  explicit Restarted(const std::string &dir) : journal(dir), assets(dir), kernel(pool, journal, assets), service(kernel) {}
  ~Restarted() { journal.close_all(); }

  Call call(const std::string &method, const Json &payload, const Bytes &bin = {}) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "k" + std::to_string(++counter)},
             {"method", method},
             {"payload", payload}};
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
};

const std::vector<Resource> kKeptResources = {kResources[0], kResources[2], kResources[4]};

}

TEST(psd_unknown_blocks_round_trip_byte_for_byte_and_survive_recovery) {
  Env env;
  const Bytes file = source();
  PsdDocument original;
  std::string error;
  REQUIRE(read_psd(file.data(), file.size(), original, error, kpool()));
  REQUIRE(original.layers.size() == 2);
  CHECK(blocks_of(original.layers[1]) == kTyped);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  CHECK(mentions(opened.result()["import_report"]["preserved"], "9 layer data blocks"));
  Json report;
  PsdDocument back = exported(env, doc, &report);
  REQUIRE(back.layers.size() == 2);
  CHECK(blocks_of(back.layers[0]) == kPlaced);
  CHECK(blocks_of(back.layers[1]) == kTyped);
  CHECK(globals_of(back) == kGlobals);
  CHECK(same_resources(back, kKeptResources));
  CHECK(report["degraded"].empty());
  CHECK(mentions(report["preserved"], "15 Photoshop data blocks"));

  Restarted second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  PsdDocument again = exported(second, rec.result()["document_id"].get<std::string>());
  REQUIRE(again.layers.size() == 2);
  CHECK(blocks_of(again.layers[0]) == kPlaced);
  CHECK(blocks_of(again.layers[1]) == kTyped);
  CHECK(globals_of(again) == kGlobals);
  CHECK(same_resources(again, kKeptResources));
}

TEST(psd_blocks_tied_to_pixels_drop_when_the_layer_changes) {
  Env env;
  Call opened = env.call("document.open", {{"asset_id", upload(env, source())}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  std::uint64_t rev = opened.result()["revision"];
  const std::string placed = opened.result()["nodes"][0]["id"];
  const std::string typed = opened.result()["nodes"][1]["id"];
  REQUIRE(env.commit(doc, rev++,
                     {{{"op", "fill.apply"},
                       {"target_id", typed},
                       {"args", {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 2}, {"h", 2}}}}}}})
              .ok());
  REQUIRE(env.commit(doc, rev++, {{{"op", "layer.duplicate"}, {"target_id", placed}, {"args", Json::object()}}}).ok());
  Json report;
  PsdDocument back = exported(env, doc, &report);
  REQUIRE(back.layers.size() == 3);
  CHECK(blocks_of(back.layers[0]) == kPlaced);
  CHECK(blocks_of(back.layers[1]).empty());
  CHECK(blocks_of(back.layers[2]) == without(kTyped, {"TySh", "zzzz"}));
  CHECK(globals_of(back) == without(kGlobals, {"Txt2"}));
  CHECK(same_resources(back, kKeptResources));
  CHECK(mentions(report["degraded"], "'Typed': Photoshop data not written because the layer changed since it was opened (TySh, zzzz)"));

  REQUIRE(env.commit(doc, rev++, {{{"op", "canvas.crop"}, {"args", {{"x", 1}, {"y", 1}, {"w", 6}, {"h", 4}}}}}).ok());
  back = exported(env, doc, &report);
  REQUIRE(back.layers.size() == 3);
  CHECK(blocks_of(back.layers[0]) == without(kPlaced, {"SoLd", "PlLd"}));
  CHECK(globals_of(back) == without(kGlobals, {"Txt2", "lnk2"}));
  CHECK(same_resources(back, {kResources[0], kResources[4]}));
  CHECK(mentions(report["degraded"], "resource 1050"));
}

TEST(psd_blocks_tied_to_pixels_come_back_after_undo_and_recovery_but_not_after_an_edit_to_the_same_pixels) {
  Env env;
  Call opened = env.call("document.open", {{"asset_id", upload(env, source())}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  std::uint64_t rev = opened.result()["revision"];
  const std::string typed = opened.result()["nodes"][1]["id"];
  const std::uint64_t generation = opened.result()["nodes"][1]["generation"];
  const Bytes pixels = env.read_layer(doc, typed);
  const auto fill = [&](std::array<int, 4> color) {
    return Json{{{"op", "fill.apply"},
                 {"target_id", typed},
                 {"args", {{"color", color}, {"rect", {{"x", 0}, {"y", 0}, {"w", kW}, {"h", kH}}}}}}};
  };
  const auto undo = [&](const char *method) {
    return env.call(method, {{"document_id", doc}, {"expected_revision", rev++}}).ok();
  };
  REQUIRE(env.commit(doc, rev++, fill({0, 0, 255, 255})).ok());
  CHECK(blocks_of(exported(env, doc).layers[1]) == without(kTyped, {"TySh", "zzzz"}));
  REQUIRE(undo("edit.undo"));
  CHECK(env.snapshot(doc)["nodes"][1]["generation"].get<std::uint64_t>() != generation);
  CHECK(env.read_layer(doc, typed) == pixels);
  Json report;
  CHECK(blocks_of(exported(env, doc, &report).layers[1]) == kTyped);
  CHECK(report["degraded"].empty());
  REQUIRE(undo("edit.redo"));
  CHECK(blocks_of(exported(env, doc).layers[1]) == without(kTyped, {"TySh", "zzzz"}));
  REQUIRE(undo("edit.undo"));
  REQUIRE(env.commit(doc, rev++, fill({200, 40, 10, 255})).ok());
  CHECK(env.read_layer(doc, typed) == pixels);
  CHECK(blocks_of(exported(env, doc, &report).layers[1]) == without(kTyped, {"TySh", "zzzz"}));
  CHECK(mentions(report["degraded"], "'Typed': Photoshop data not written because the layer changed since it was opened"));
  REQUIRE(undo("edit.undo"));

  Restarted second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK(blocks_of(exported(second, rec.result()["document_id"].get<std::string>()).layers[1]) == kTyped);
}
