#include "harness.hpp"
#include "service_env.hpp"

#include "../../../src/assets/psd/psd_descriptor_internal.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/assets/psd/psd_filter_effects.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/psd/psd_smart.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

ThreadPool &spool() {
  static ThreadPool p(4);
  return p;
}

Bytes fixture(const std::string &name) {
  const std::string here = __FILE__;
  std::ifstream in(here.substr(0, here.rfind("/document/")) + "/fixtures/" + name, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string upload(Env &env, const Bytes &bytes) {
  Call b = env.call("asset.begin", {{"name", "in.psd"}, {"size", bytes.size()}, {"chunk_bytes", kMinChunkBytes}});
  if (!b.ok()) {
    return "";
  }
  std::string id = b.result()["asset_id"];
  for (std::size_t at = 0; at < bytes.size(); at += kMinChunkBytes) {
    const Bytes part(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                     bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), at + kMinChunkBytes)));
    env.call("asset.chunk", {{"asset_id", id}, {"offset", at}, {"sha256", to_hex(sha256(part.data(), part.size()))}},
             part);
  }
  env.call("asset.commit", {{"asset_id", id}});
  return id;
}

Bytes exported(Env &env, const std::string &doc, Json *report = nullptr, const char *format = "psd") {
  Call out = env.call("document.export", {{"document_id", doc}, {"format", format}});
  Bytes file;
  if (!out.ok()) {
    return file;
  }
  if (report) {
    *report = out.result()["export_report"];
  }
  const std::size_t size = out.result()["size"];
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", out.result()["asset_id"]}, {"offset", at}, {"length", 300000}});
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  return file;
}

PsdDocument parsed(const Bytes &file) {
  PsdDocument psd;
  std::string error;
  CHECK(read_psd(file.data(), file.size(), psd, error, spool()));
  return psd;
}

const PsdBlock *block(const std::vector<PsdBlock> &blocks, const std::string &key) {
  for (const PsdBlock &b : blocks) {
    if (b.key == key) {
      return &b;
    }
  }
  return nullptr;
}

bool mentions(const Json &list, const std::string &text) {
  for (const Json &line : list) {
    if (line.get<std::string>().find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

Descriptor filter_fx(const PsdLayer &l) {
  const PsdBlock *sold = block(l.kept, "SoLd");
  Descriptor d;
  std::string error;
  if (!sold || !read_versioned_descriptor(sold->data, 8, d, error) || !d.contains("filterFX")) {
    return Descriptor();
  }
  return d["filterFX"];
}

Bytes filter_mask(Env &env, const std::string &doc, const std::string &layer, int w, int h) {
  Call c = env.call("mask.read", {{"document_id", doc},
                                  {"layer_id", layer},
                                  {"filter", true},
                                  {"rect", {{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}}});
  return c.ok() ? Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size) : Bytes();
}

struct Made {
  Env env;
  std::string doc;
  std::string layer;
  std::uint64_t rev = 0;

  Made() {
    const Json created = env.create(48, 32, "transparent");
    doc = created["document_id"];
    rev = created["revision"];
    layer = created["nodes"][0]["id"];
    edit("gradient.apply", {{"kind", "linear"},
                            {"x0", 0},
                            {"y0", 0},
                            {"x1", 48},
                            {"y1", 32},
                            {"from", {230, 40, 20, 255}},
                            {"to", {20, 60, 240, 255}},
                            {"opacity", 1.0}});
    edit("layer.smart.convert", Json::object());
  }

  Call edit(const char *name, const Json &args) {
    Call out = env.commit(doc, rev, Json::array({{{"op", name}, {"target_id", layer}, {"args", args}}}));
    rev += out.ok() ? 1 : 0;
    return out;
  }
};

}

TEST(psd_smart_filter_from_photoshop_opens_with_its_mask_and_saves_unchanged) {
  Env env;
  const Bytes file = fixture("ag-psd-smart-filter.psd");
  REQUIRE(!file.empty());
  const PsdDocument original = parsed(file);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const Json &report = opened.result()["import_report"];
  CHECK(!mentions(report["degraded"], "imported as pixels"));
  CHECK(mentions(report["preserved"], "1 smart filters with their blending options and 1 filter masks"));
  const Json *smart = nullptr;
  std::string id;
  for (const Json &n : opened.result()["nodes"]) {
    if (n.contains("smart")) {
      smart = &n["smart"];
      id = n["id"];
    }
  }
  REQUIRE(smart != nullptr);
  REQUIRE((*smart)["filters"].size() == 1u);
  CHECK((*smart)["filters"][0]["args"]["kind"] == "average");
  CHECK((*smart)["filters"][0]["enabled"] == true);
  CHECK((*smart)["filters"][0]["blend"] == "normal");
  CHECK((*smart)["filters"][0]["opacity"] == 1.0);
  REQUIRE(smart->contains("mask"));
  CHECK((*smart)["mask"]["enabled"] == true);
  CHECK((*smart)["mask"]["linked"] == false);
  const std::string doc = opened.result()["document_id"];
  const Bytes mask = filter_mask(env, doc, id, original.width, original.height);
  REQUIRE(mask.size() == static_cast<std::size_t>(original.width) * static_cast<std::size_t>(original.height));
  CHECK(std::all_of(mask.begin(), mask.end(), [](std::uint8_t v) { return v == 255; }));

  const Bytes saved = exported(env, doc);
  CHECK(saved == file || parsed(saved).layers.size() == original.layers.size());
  const PsdDocument back = parsed(saved);
  for (std::size_t i = 0; i < original.layers.size(); ++i) {
    const PsdBlock *a = block(original.layers[i].kept, "SoLd");
    const PsdBlock *b = block(back.layers[i].kept, "SoLd");
    CHECK((a == nullptr) == (b == nullptr));
    if (a && b) {
      CHECK(a->data == b->data);
    }
  }
  REQUIRE(block(original.globals, "FEid") != nullptr);
  REQUIRE(block(back.globals, "FEid") != nullptr);
  CHECK(block(back.globals, "FEid")->data == block(original.globals, "FEid")->data);
}

TEST(psd_average_smart_filter_recompute_matches_the_photoshop_cache) {
  Env env;
  Call opened = env.call("document.open", {{"asset_id", upload(env, fixture("ag-psd-smart-filter.psd"))}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  const int w = opened.result()["width"];
  const int h = opened.result()["height"];
  std::uint64_t rev = opened.result()["revision"];
  std::string id;
  Json args;
  for (const Json &n : opened.result()["nodes"]) {
    if (n.contains("smart")) {
      id = n["id"];
      args = n["smart"]["filters"][0]["args"];
    }
  }
  REQUIRE(!id.empty());
  const auto composite = [&]() {
    Call c = env.call("composite.read", {{"document_id", doc}, {"rect", {{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}}});
    return !c.ok() ? Bytes() : Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size);
  };
  const Bytes cached = composite();
  REQUIRE(cached.size() == static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u);
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.smart.filter.set"},
                                               {"target_id", id},
                                               {"args", {{"index", 0}, {"args", args}}}}}))
              .ok());
  const Bytes recomputed = composite();
  REQUIRE(recomputed.size() == cached.size());
  // Average keeps each pixel's coverage: where Photoshop's cache shows the white canvas the recompute
  // stays within 10 levels of it (faint edge pixels); filling the layer with the mean alpha gave about 200.
  // The mean colour itself is up to 10 levels off Photoshop's (138,119,126 against 138,129,133),
  // which antialiased edges carry up to 26; before the fix the worst difference was 66.
  int worst = 0;
  int outside = 255;
  for (std::size_t i = 0; i < cached.size(); i += 4) {
    for (std::size_t c = 0; c < 4; ++c) {
      worst = std::max(worst, std::abs(static_cast<int>(cached[i + c]) - static_cast<int>(recomputed[i + c])));
    }
    if (cached[i] == 255 && cached[i + 1] == 255 && cached[i + 2] == 255) {
      outside = std::min({outside, static_cast<int>(recomputed[i]), static_cast<int>(recomputed[i + 1]), static_cast<int>(recomputed[i + 2])});
    }
  }
  CHECK(outside >= 245);
  CHECK(worst <= 26);
}

TEST(psd_unknown_smart_filter_is_kept_disabled_and_written_back) {
  Env env;
  const Bytes file = fixture("ag-psd-smart-filter-liquify.psd");
  REQUIRE(!file.empty());
  const PsdDocument original = parsed(file);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  CHECK(mentions(opened.result()["import_report"]["degraded"], "smart filter 'Liquify...' kept but not applied"));
  std::string id;
  Json filters;
  std::size_t index = 0;
  for (std::size_t i = 0; i < opened.result()["nodes"].size(); ++i) {
    const Json &n = opened.result()["nodes"][i];
    if (n.contains("smart")) {
      id = n["id"];
      filters = n["smart"]["filters"];
      index = i;
    }
  }
  REQUIRE(filters.size() == 1u);
  CHECK(filters[0]["args"]["kind"] == "psd_kept");
  CHECK(filters[0]["args"]["name"] == "Liquify...");
  CHECK(filters[0]["args"]["class"] == "LqFy");
  CHECK(filters[0]["enabled"] == false);
  const std::string doc = opened.result()["document_id"];
  std::uint64_t rev = opened.result()["revision"];
  Call refused = env.commit(doc, rev, Json::array({{{"op", "layer.smart.filter.set"},
                                                    {"target_id", id},
                                                    {"args", {{"index", 0}, {"enabled", true}}}}}));
  CHECK_EQ(refused.code(), std::string("INVALID_ARGUMENT"));

  const PsdDocument same = parsed(exported(env, doc));
  CHECK(block(same.layers[index].kept, "SoLd")->data == block(original.layers[index].kept, "SoLd")->data);

  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "filter.apply"},
                                               {"target_id", id},
                                               {"args", {{"kind", "gaussian_blur"}, {"radius", 2.0}}}}}))
              .ok());
  Json report;
  const Bytes edited = exported(env, doc, &report);
  const PsdDocument back = parsed(edited);
  const Descriptor fx = filter_fx(back.layers[index]);
  REQUIRE(fx.contains("filterFXList"));
  REQUIRE(fx["filterFXList"].size() == 2u);
  CHECK(fx["filterFXList"][0]["Fltr"]["_class"] == "LqFy");
  CHECK(fx["filterFXList"][0]["enab"] == false);
  CHECK(fx["filterFXList"][1]["Fltr"]["_class"] == "GsnB");
  Call reopened = env.call("document.open", {{"asset_id", upload(env, edited)}});
  REQUIRE(reopened.ok());
  const Json again = reopened.result()["nodes"][index]["smart"]["filters"];
  REQUIRE(again.size() == 2u);
  CHECK(again[0]["args"]["descriptor"] != filters[0]["args"]["descriptor"]);
  CHECK(again[0]["args"]["name"] == "Liquify...");
  CHECK(again[1]["args"]["kind"] == "gaussian_blur");
}

TEST(psd_smart_filters_made_in_the_editor_round_trip_with_mask_and_blending) {
  Made m;
  REQUIRE(m.edit("filter.apply", {{"kind", "gaussian_blur"}, {"radius", 1.5}, {"ui", {{"dialog", "gaussian"}, {"slots", {1.5}}}}})
              .ok());
  REQUIRE(m.edit("filter.apply", {{"kind", "add_noise"},
                                  {"amount", 0.2},
                                  {"distribution", "gaussian"},
                                  {"monochromatic", true},
                                  {"seed", 7}})
              .ok());
  REQUIRE(m.edit("filter.apply", {{"kind", "cutout"}, {"levels", 5}, {"simplicity", 3}, {"fidelity", 2}}).ok());
  REQUIRE(m.edit("layer.smart.filter.set", {{"index", 1}, {"blend", "screen"}, {"opacity", 0.6}}).ok());
  REQUIRE(m.edit("layer.smart.mask.add", Json::object()).ok());
  REQUIRE(m.edit("fill.apply", {{"channel", "filter_mask"},
                                {"color", {0, 0, 0, 255}},
                                {"rect", {{"x", 0}, {"y", 0}, {"w", 20}, {"h", 32}}}})
              .ok());
  const Json before = m.env.snapshot(m.doc)["nodes"][0]["smart"];
  const Bytes composite = m.env.read_composite(m.doc);
  const Bytes mask = filter_mask(m.env, m.doc, m.layer, 48, 32);

  for (const char *format : {"psd", "psb"}) {
    Json report;
    const Bytes file = exported(m.env, m.doc, &report, format);
    REQUIRE(!file.empty());
    CHECK(!mentions(report["degraded"], "smart filter"));
    const PsdDocument back = parsed(file);
    const Descriptor fx = filter_fx(back.layers[0]);
    REQUIRE(fx["filterFXList"].size() == 3u);
    CHECK(fx["filterMaskEnable"] == true);
    CHECK(fx["filterFXList"][0]["Fltr"]["_class"] == "GsnB");
    CHECK(fx["filterFXList"][0]["Fltr"]["Rds "]["_unit"] == "#Pxl");
    CHECK(fx["filterFXList"][0]["Fltr"]["Rds "]["_value"] == 1.5);
    CHECK(fx["filterFXList"][0]["filterID"] == 1198747202);
    CHECK(fx["filterFXList"][1]["Fltr"]["_class"] == "AdNs");
    CHECK(fx["filterFXList"][1]["Fltr"]["Nose"]["_value"] == 20.0);
    CHECK(fx["filterFXList"][1]["blendOptions"]["Md  "]["_value"] == "Scrn");
    CHECK(fx["filterFXList"][1]["blendOptions"]["Opct"]["_value"] == 60.0);
    CHECK(fx["filterFXList"][2]["Fltr"]["_class"] == "GEfc");
    CHECK(fx["filterFXList"][2]["Fltr"]["GEfs"][0]["GEfk"]["_value"] == "Ct  ");
    REQUIRE(block(back.globals, "FEid") != nullptr);
    const std::vector<PsdFilterEffect> effects = psd_filter_effects(block(back.globals, "FEid")->data, true);
    REQUIRE(effects.size() == 1u);
    CHECK(effects[0].id == psd_placed_id(block(back.layers[0].kept, "SoLd")->data));
    CHECK(effects[0].has_mask);
    CHECK(effects[0].mask == mask);

    Call reopened = m.env.call("document.open", {{"asset_id", upload(m.env, file)}});
    REQUIRE(reopened.ok());
    CHECK(!mentions(reopened.result()["import_report"]["degraded"], "smart"));
    const std::string doc = reopened.result()["document_id"];
    const Json &node = reopened.result()["nodes"][0];
    const Json smart = node["smart"];
    REQUIRE(smart["filters"].size() == 3u);
    for (std::size_t i = 0; i < 3; ++i) {
      CHECK(smart["filters"][i]["args"] == before["filters"][i]["args"]);
      CHECK(smart["filters"][i]["blend"] == before["filters"][i]["blend"]);
      CHECK(smart["filters"][i]["opacity"] == before["filters"][i]["opacity"]);
      CHECK(smart["filters"][i]["enabled"] == true);
    }
    CHECK(smart["mask"]["enabled"] == true);
    CHECK(filter_mask(m.env, doc, node["id"], 48, 32) == mask);
    CHECK(m.env.read_composite(doc) == composite);

    std::uint64_t rev = reopened.result()["revision"];
    REQUIRE(m.env.commit(doc, rev, Json::array({{{"op", "layer.smart.filter.set"},
                                                 {"target_id", node["id"]},
                                                 {"args", {{"index", 0}, {"args", {{"kind", "gaussian_blur"}, {"radius", 4.0}}}}}}}))
                .ok());
    CHECK(m.env.read_composite(doc) != composite);
  }
}

TEST(psd_smart_filters_without_a_photoshop_counterpart_are_reported) {
  Made m;
  REQUIRE(m.edit("filter.apply", {{"kind", "twirl"}, {"angle", 40}}).ok());
  REQUIRE(m.edit("filter.apply", {{"kind", "oil_paint"}, {"stylization", 2.0}, {"cleanliness", 3.0}, {"shine", 1.0}}).ok());
  Json report;
  const PsdDocument back = parsed(exported(m.env, m.doc, &report));
  CHECK(mentions(report["degraded"], "smart filter oil_paint saved only in the pixels"));
  const Descriptor fx = filter_fx(back.layers[0]);
  REQUIRE(fx["filterFXList"].size() == 1u);
  CHECK(fx["filterFXList"][0]["Fltr"]["_class"] == "Twrl");
  CHECK(fx["filterFXList"][0]["Fltr"]["Angl"] == 40);
  CHECK(!fx.contains("FEid"));
  REQUIRE(block(back.globals, "FEid") != nullptr);
  CHECK(!psd_filter_effects(block(back.globals, "FEid")->data, true)[0].has_mask);
}
