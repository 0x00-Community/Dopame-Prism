#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/color/proof_lut.hpp"

using namespace service_env;

namespace {

std::vector<std::uint8_t> read_asset(Env &env, const std::string &id) {
  std::vector<std::uint8_t> out;
  for (std::size_t at = 0;; at += 1 << 20) {
    Call r = env.call("asset.read", {{"asset_id", id}, {"offset", at}, {"length", 1 << 20}});
    if (!r.ok() || r.binary.size == 0) {
      break;
    }
    out.insert(out.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
    if (r.binary.size < (1u << 20)) {
      break;
    }
  }
  return out;
}

struct ProofRun {
  bool cached = false;
  std::string digest;
};

ProofRun synthetic_proof(Env &env, const std::string &doc, const std::string &simulate) {
  Call c = env.call("proof.lut",
                    {{"document_id", doc}, {"profile", kSyntheticCmykPath}, {"size", 17}, {"simulate", simulate}});
  CHECK(c.ok());
  if (!c.ok()) {
    return {true, c.code()};
  }
  return {c.result()["gamut_cached"].get<bool>(), to_hex(sha256(c.binary.bytes(), c.binary.size))};
}

std::string profile_name(const Json &snap) { return snap["color"]["profile"]["name"].get<std::string>(); }

Json red_doc(Env &env) {
  Json snap = env.create(64, 32, Json::array({255, 0, 0, 255}));
  return snap;
}

}

TEST(color_new_documents_are_tagged_srgb_and_untagged_on_request) {
  Env env;
  Json snap = env.create(8, 8);
  CHECK_EQ(profile_name(snap), std::string("sRGB IEC61966-2.1"));
  CHECK(snap["color"]["profile"]["tagged"].get<bool>());
  CHECK(snap["color"]["profile"]["srgb"].get<bool>());
  CHECK_EQ(snap["color"]["blend_space"].get<std::string>(), std::string("srgb-nonlinear"));
  Call none = env.call("document.create", {{"width", 4}, {"height", 4}, {"profile", "none"}});
  REQUIRE(none.ok());
  CHECK(!none.result()["color"]["profile"]["tagged"].get<bool>());
  CHECK_EQ(env.call("document.create", {{"width", 4}, {"height", 4}, {"profile", "cmyk"}}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(color_convert_profile_changes_pixels_and_undo_restores) {
  Env env;
  Json snap = red_doc(env);
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  Call c = env.commit(doc, 0, Json::array({{{"op", "image.convert_profile"}, {"args", {{"profile", "display-p3"}}}}}));
  REQUIRE(c.ok());
  CHECK_EQ(profile_name(c.result()["snapshot"]), std::string("Display P3"));
  CHECK(!c.result()["snapshot"]["color"]["profile"]["srgb"].get<bool>());
  std::vector<std::uint8_t> px = env.read_layer(doc, layer);
  REQUIRE(px.size() == 64u * 32u * 4u);
  CHECK_EQ(+px[0], 234);
  CHECK_EQ(+px[1], 51);
  CHECK_EQ(+px[2], 35);
  Call srgb = env.call("composite.read",
                       {{"document_id", doc}, {"rect", {{"x", 0}, {"y", 0}, {"w", 1}, {"h", 1}}}, {"to_srgb", true}});
  REQUIRE(srgb.ok());
  CHECK_EQ(+srgb.binary.bytes()[0], 255);
  CHECK(srgb.binary.bytes()[1] <= 1);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 1}}).ok());
  CHECK_EQ(profile_name(env.snapshot(doc)), std::string("sRGB IEC61966-2.1"));
  CHECK_EQ(+env.read_layer(doc, layer)[1], 0);
  Call bad = env.commit(doc, 2, Json::array({{{"op", "image.convert_profile"}, {"args", {{"profile", "none"}}}}}));
  CHECK_EQ(bad.code(), std::string("INVALID_ARGUMENT"));
}

TEST(color_assign_profile_keeps_pixels) {
  Env env;
  Json snap = red_doc(env);
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  Call c = env.commit(doc, 0, Json::array({{{"op", "image.assign_profile"}, {"args", {{"profile", "adobe-rgb"}}}}}));
  REQUIRE(c.ok());
  CHECK_EQ(profile_name(c.result()["snapshot"]), std::string("Adobe RGB (1998)"));
  CHECK_EQ(+env.read_layer(doc, layer)[1], 0);
  Call none = env.commit(doc, 1, Json::array({{{"op", "image.assign_profile"}, {"args", {{"profile", "none"}}}}}));
  REQUIRE(none.ok());
  CHECK(!none.result()["snapshot"]["color"]["profile"]["tagged"].get<bool>());
}

TEST(color_exports_embed_the_profile_and_open_honours_the_policy) {
  Env env;
  Json snap = red_doc(env);
  const std::string doc = snap["document_id"];
  REQUIRE(
      env.commit(doc, 0, Json::array({{{"op", "image.convert_profile"}, {"args", {{"profile", "display-p3"}}}}})).ok());
  const auto p3 = builtin_profile("display-p3");
  for (const char *format : {"png", "jpeg", "psd"}) {
    Call out = env.call("document.export", {{"document_id", doc}, {"format", format}});
    REQUIRE(out.ok());
    CHECK_EQ(out.result()["profile"].get<std::string>(), std::string("Display P3"));
    const std::string id = out.result()["asset_id"];
    const std::vector<std::uint8_t> file = read_asset(env, id);
    const std::vector<std::uint8_t> icc =
        std::string(format) == "psd" ? psd_icc(file.data(), file.size()) : embedded_icc(file.data(), file.size());
    CHECK(icc == p3->icc);
    Call probe = env.call("asset.profile", {{"asset_id", id}});
    REQUIRE(probe.ok());
    CHECK(probe.result()["embedded"].get<bool>());
    CHECK_EQ(probe.result()["name"].get<std::string>(), std::string("Display P3"));
    CHECK(!probe.result()["srgb"].get<bool>());

    Call kept = env.call("document.open", {{"asset_id", id}});
    REQUIRE(kept.ok());
    CHECK_EQ(profile_name(kept.result()), std::string("Display P3"));
    CHECK_EQ(kept.result()["profile_report"]["action"].get<std::string>(), std::string("kept"));

    Call converted = env.call("document.open", {{"asset_id", id}, {"profile_policy", "convert"}});
    REQUIRE(converted.ok());
    CHECK_EQ(profile_name(converted.result()), std::string("sRGB IEC61966-2.1"));
    std::vector<std::uint8_t> px = env.read_composite(converted.result()["document_id"]);
    if (std::string(format) != "jpeg") {
      CHECK(px[0] >= 254);
      CHECK(px[1] <= 1);
      CHECK(px[2] <= 1);
    }
    Call dropped = env.call("document.open", {{"asset_id", id}, {"profile_policy", "discard"}});
    REQUIRE(dropped.ok());
    CHECK(!dropped.result()["color"]["profile"]["tagged"].get<bool>());
    CHECK_EQ(env.call("document.open", {{"asset_id", id}, {"profile_policy", "maybe"}}).code(),
             std::string("INVALID_ARGUMENT"));
  }
  Call srgb = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"convert_srgb", true}});
  REQUIRE(srgb.ok());
  CHECK_EQ(srgb.result()["profile"].get<std::string>(), std::string("sRGB IEC61966-2.1"));
  Call reopened = env.call("document.open", {{"asset_id", srgb.result()["asset_id"]}});
  REQUIRE(reopened.ok());
  std::vector<std::uint8_t> px = env.read_composite(reopened.result()["document_id"]);
  CHECK(px[0] >= 254 && px[1] <= 1 && px[2] <= 1);
  Call bare = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"embed_profile", false}});
  REQUIRE(bare.ok());
  CHECK(bare.result()["profile"].is_null());
  CHECK(!env.call("asset.profile", {{"asset_id", bare.result()["asset_id"]}}).result()["embedded"].get<bool>());
}

TEST(color_place_converts_embedded_profiles_to_the_document) {
  Env env;
  Json snap = red_doc(env);
  const std::string doc = snap["document_id"];
  REQUIRE(
      env.commit(doc, 0, Json::array({{{"op", "image.convert_profile"}, {"args", {{"profile", "display-p3"}}}}})).ok());
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"convert_srgb", true}});
  REQUIRE(out.ok());
  Json fresh = env.create(64, 32, Json::array({0, 0, 255, 255}));
  const std::string target = fresh["document_id"];
  REQUIRE(env.commit(target, 0, Json::array({{{"op", "image.assign_profile"}, {"args", {{"profile", "display-p3"}}}}}))
              .ok());
  Call placed = env.commit(target, 1,
                           Json::array({{{"op", "image.place"},
                                         {"target_id", ""},
                                         {"args", {{"asset_id", out.result()["asset_id"]}, {"x", 0}, {"y", 0}}}}}));
  REQUIRE(placed.ok());
  std::vector<std::uint8_t> px = env.read_composite(target);
  CHECK(std::abs(px[0] - 234) <= 1);
  CHECK(std::abs(px[1] - 51) <= 1);
  CHECK(std::abs(px[2] - 35) <= 1);
}

TEST(color_profile_survives_recovery) {
  std::string dir;
  std::string doc;
  {
    Env env;
    Json snap = red_doc(env);
    doc = snap["document_id"];
    REQUIRE(env.commit(doc, 0, Json::array({{{"op", "image.assign_profile"}, {"args", {{"profile", "prophoto-rgb"}}}}}))
                .ok());
    REQUIRE(env.commit(doc, 1, Json::array({{{"op", "image.convert_profile"}, {"args", {{"profile", "adobe-rgb"}}}}}))
                .ok());
    REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", 2}}).ok());
    env.journal.close_all();
    ThreadPool pool{2};
    Journal journal{env.dir};
    AssetStore assets{env.dir};
    Kernel kernel{pool, journal, assets};
    Service service{kernel};
    Json req{{"protocol_version", "1.0"},
             {"request_id", "q1"},
             {"method", "document.recover"},
             {"payload", {{"journal_id", doc}}}};
    InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    Json rec = Json::parse(service.handle(in).json);
    REQUIRE(rec.value("ok", false));
    CHECK_EQ(profile_name(rec["result"]), std::string("ProPhoto RGB"));
    journal.close_all();
  }
}

TEST(color_proof_gamut_cache_belongs_to_its_kernel) {
  ProofRun first;
  {
    Env env;
    const std::string doc = env.create(8, 8)["document_id"];
    first = synthetic_proof(env, doc, "none");
    CHECK(!first.cached);
    CHECK(synthetic_proof(env, doc, "paper").cached);
    const std::string other = env.create(4, 4)["document_id"];
    const ProofRun again = synthetic_proof(env, other, "none");
    CHECK(again.cached);
    CHECK_EQ(again.digest, first.digest);
  }
  Env env;
  const std::string doc = env.create(8, 8)["document_id"];
  const ProofRun second = synthetic_proof(env, doc, "none");
  CHECK(!second.cached);
  CHECK_EQ(second.digest, first.digest);
}
