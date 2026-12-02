#include "alloc_fault.hpp"
#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/hex.hpp"
#include "editor/base/sha256.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/color/proof_lut.hpp"
#include "editor/document/psd/psd_layers.hpp"
#include "editor/document/psd/psd_text.hpp"
#include "../../src/assets/psd/psd_descriptor_internal.hpp"
#include "../../src/document/psd/psd_text_internal.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <new>
#include <string>
#include <vector>

using namespace editor;
using service_env::Env;
using test_support::AllocCount;
using test_support::AllocFault;
using test_support::kOutsideJson;

namespace {

using Bytes = std::vector<std::uint8_t>;

Bytes fixture(const std::string &name) {
  const std::string here = __FILE__;
  std::ifstream in(here.substr(0, here.rfind("/service/")) + "/fixtures/" + name, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

ThreadPool &tpool() {
  static ThreadPool p(2);
  return p;
}

PsdDocument parsed(const Bytes &file) {
  PsdDocument psd;
  std::string error;
  CHECK(read_psd(file.data(), file.size(), psd, error, tpool()));
  return psd;
}

InFrame request(const std::string &id, const std::string &method, const Json &payload) {
  InFrame in;
  in.json = Json{{"protocol_version", "1.0"}, {"request_id", id}, {"method", method}, {"payload", payload}}.dump();
  in.received = std::chrono::steady_clock::now();
  return in;
}

std::string upload(Env &env, const Bytes &bytes) {
  const service_env::Call begun =
      env.call("asset.begin", {{"name", "in.psd"}, {"size", bytes.size()}, {"chunk_bytes", kMinChunkBytes}});
  if (!begun.ok()) {
    return "";
  }
  const std::string id = begun.result()["asset_id"];
  for (std::size_t at = 0; at < bytes.size(); at += kMinChunkBytes) {
    const Bytes part(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                     bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), at + kMinChunkBytes)));
    env.call("asset.chunk", {{"asset_id", id}, {"offset", at}, {"sha256", to_hex(sha256(part.data(), part.size()))}},
             part);
  }
  env.call("asset.commit", {{"asset_id", id}});
  return id;
}

}

TEST(fault_dispatcher_answers_out_of_budget_when_queueing_a_request_fails) {
  Env env;
  ThreadPool read_pool{2};
  std::vector<std::string> replies;
  replies.reserve(512);
  Dispatcher dispatcher{env.service, &read_pool, [&](OutFrame &&out) { replies.push_back(std::move(out.json)); },
                        nullptr};
  const Json snap = env.create(1024, 768);
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  const Json tx{{"schema_version", "1.0"},
                {"transaction_id", "tx-long"},
                {"document_id", doc},
                {"expected_revision", 0},
                {"origin", "human"},
                {"label", "long"},
                {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
                {"operations",
                 Json::array({{{"op", "filter.apply"},
                               {"target_id", layer},
                               {"args", {{"kind", "radial_blur"}, {"amount", 100}, {"method", "zoom"}}}}})}};
  dispatcher.submit(request("long", "edit.commit", {{"document_id", doc}, {"transaction", tx}}));
  REQUIRE(dispatcher.running());
  bool hit = false;
  for (int i = 0; i < 256 && !hit; ++i) {
    const std::string id = "u" + std::to_string(i);
    InFrame in = request(id, "edit.undo", {{"document_id", doc}, {"expected_revision", 99}});
    std::size_t route_allocations = 0;
    {
      AllocCount count;
      REQUIRE(env.service.route(in, ReadStatus::Ok) == Route::Write);
      route_allocations = count.count();
    }
    const std::size_t waiting = dispatcher.waiting();
    const std::size_t answered = replies.size();
    bool fired = false;
    {
      AllocFault fault(route_allocations);
      dispatcher.submit(std::move(in));
      fired = fault.fired();
    }
    if (!fired) {
      CHECK_EQ(dispatcher.waiting(), waiting + 1);
      CHECK_EQ(replies.size(), answered);
      continue;
    }
    hit = true;
    CHECK_EQ(dispatcher.waiting(), waiting);
    REQUIRE(replies.size() == answered + 1);
    const Json reply = Json::parse(replies.back());
    CHECK_EQ(reply["request_id"].get<std::string>(), id);
    CHECK_EQ(reply["error"]["code"].get<std::string>(), std::string("OUT_OF_BUDGET"));
  }
  CHECK(hit);
  dispatcher.drain();
  CHECK(!dispatcher.running());
  CHECK_EQ(dispatcher.waiting(), std::size_t{0});
}

TEST(fault_psd_parsers_pass_allocation_failures_on_instead_of_reporting_bad_data) {
  const Bytes file = fixture("psd-tools-type-layer.psd");
  REQUIRE(!file.empty());
  const PsdDocument psd = parsed(file);
  const PsdLayer *text = nullptr;
  for (const PsdLayer &l : psd.layers) {
    for (const PsdBlock &b : l.kept) {
      text = !text && b.key == "TySh" ? &l : text;
    }
  }
  REQUIRE(text != nullptr);
  TextEngine typeset;
  test_support::sweep_faults("text_from_psd", kOutsideJson, [&] {
    const PsdTextImport t = text_from_psd(*text, typeset);
    return std::to_string(t.found) + std::to_string(t.ok) + t.why + t.spec.dump();
  });
  const PsdBlock *tysh = nullptr;
  for (const PsdBlock &b : text->kept) {
    tysh = b.key == "TySh" ? &b : tysh;
  }
  REQUIRE(tysh != nullptr);
  test_support::sweep_faults("read_descriptor", kOutsideJson, [&] {
    std::size_t pos = 2 + 48 + 2 + 4;
    Descriptor d;
    std::string error;
    const bool ok = read_descriptor(tysh->data.data(), tysh->data.size(), pos, d, error);
    return std::to_string(ok) + error + d.dump();
  });
  Descriptor outer;
  std::string error;
  std::size_t pos = 2 + 48 + 2 + 4;
  REQUIRE(read_descriptor(tysh->data.data(), tysh->data.size(), pos, outer, error));
  const Bytes engine = hex_decode(outer["EngineData"]["_hex"].get<std::string>());
  test_support::sweep_faults("parse_engine_data", kOutsideJson, [&] {
    Descriptor d;
    std::string why;
    const bool ok = parse_engine_data(engine.data(), engine.size(), d, why);
    return std::to_string(ok) + why + d.dump();
  });
  AdjustParams curves;
  curves.kind = AdjustKind::Curves;
  curves.points = {{0, 0}, {128, 150}, {255, 255}};
  std::vector<std::string> notes;
  const std::vector<PsdBlock> blocks = adjust_to_psd(curves, notes);
  REQUIRE(!blocks.empty());
  test_support::sweep_faults("adjust_from_psd", 0, [&] {
    const PsdAdjustImport a = adjust_from_psd(blocks);
    std::string out = std::to_string(a.found) + std::to_string(a.ok) + a.name;
    for (const std::string &n : a.notes) {
      out += "|" + n;
    }
    return out;
  });
}

TEST(fault_psd_open_answers_ok_or_out_of_budget_when_allocations_fail) {
  Env env;
  const Bytes file = fixture("psd-tools-type-layer.psd");
  REQUIRE(!file.empty());
  const std::string asset = upload(env, file);
  const InFrame first = request("open-0", "document.open", {{"asset_id", asset}});
  std::size_t total = 0;
  {
    AllocCount count(kOutsideJson);
    const OutFrame out = env.service.handle(first);
    total = count.count();
    CHECK(Json::parse(out.json)["ok"].get<bool>());
  }
  env.call("asset.release", {{"asset_id", asset}});
  REQUIRE(total > 4);
  int refused = 0;
  for (std::size_t k = 0; k < std::min<std::size_t>(total / 2, 12); ++k) {
    const std::string asset = upload(env, file);
    REQUIRE(!asset.empty());
    const InFrame in = request("open-" + std::to_string(k + 1), "document.open", {{"asset_id", asset}});
    OutFrame out;
    {
      AllocFault fault(k, kOutsideJson);
      out = env.service.handle(in);
    }
    env.call("asset.release", {{"asset_id", asset}});
    const Json reply = Json::parse(out.json);
    if (reply["ok"].get<bool>()) {
      continue;
    }
    ++refused;
    CHECK_EQ(reply["error"]["code"].get<std::string>(), std::string("OUT_OF_BUDGET"));
  }
  CHECK(refused > 0);
}

TEST(fault_proof_transform_survives_allocation_failures_without_leaking_lcms_handles) {
  ProofSettings settings;
  settings.proof_icc = synthetic_cmyk_profile();
  const std::vector<std::uint8_t> &srgb = srgb_profile()->icc;
  const std::uint16_t rgb[6] = {0, 65535, 0, 30000, 30000, 30000};
  test_support::sweep_faults("proof_transform", 0, [&] {
    std::uint16_t out[8] = {};
    std::string reason;
    const bool ok = proof_transform(srgb, srgb, settings, rgb, 2, out, reason);
    std::string summary = std::to_string(ok) + reason;
    for (std::uint16_t v : out) {
      summary += "," + std::to_string(v);
    }
    return summary;
  });
}
