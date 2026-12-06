#include "harness.hpp"
#include "service_env.hpp"

#include "editor/document/kernel/transaction.hpp"
#include "editor/document/precision.hpp"

#include <set>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

Json op(const char *name, const std::string &target, Json args) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

bool lossy_shape(const PrecisionPath &p) { return p.input == Bits::High8 || low_from_high(p.low); }

struct Doc {
  Env &env;
  std::string id;
  std::string layer;
  std::uint64_t rev = 0;

  Json commit(Json ops, const std::vector<std::uint8_t> &bin = {}) {
    Call c = env.commit(id, rev, std::move(ops), Json::object(), bin);
    if (!c.ok()) {
      return Json();
    }
    rev = c.result()["revision"];
    return c.result()["precision"];
  }
};

Doc gradient_doc(Env &env, int depth) {
  Json snap = env.create(96, 64);
  Doc d{env, snap["document_id"], snap["nodes"][0]["id"]};
  d.commit({op("gradient.apply", d.layer,
               {{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", 96}, {"y1", 64}, {"from", {10, 40, 90, 255}},
                {"to", {240, 200, 120, 255}}, {"opacity", 1}})});
  if (depth == 16) {
    d.commit({op("image.mode", "", {{"depth", 16}})});
  }
  return d;
}

bool has_loss(const Json &notes, const std::string &op, const std::string &loss) {
  if (!notes.is_array()) {
    return false;
  }
  for (const Json &n : notes) {
    if (n.value("op", "") == op && n.value("loss", "") == loss) {
      return true;
    }
  }
  return false;
}

}

TEST(op_precision_declares_every_registered_op) {
  std::set<std::string> registered(supported_ops().begin(), supported_ops().end());
  std::set<std::string> declared;
  std::set<std::string> tests;
  for (const testing::TestCase &t : testing::registry()) {
    tests.insert(t.name);
  }
  std::size_t lossy = 0;
  for (const OpPrecision &d : op_precision_table()) {
    CHECK(declared.insert(d.op).second);
    CHECK(registered.count(d.op) == 1);
    if (d.writes != Writes::Nothing) {
      CHECK(select_precision_path(d, Json::object(), 8) != nullptr);
      CHECK(select_precision_path(d, Json::object(), 16) != nullptr);
    } else {
      CHECK(d.paths.empty());
    }
    for (const PrecisionPath &p : d.paths) {
      CHECK(p.depth == 0 || p.depth == 8 || p.depth == 16);
      if (p.depth != 8 && lossy_shape(p)) {
        ++lossy;
        CHECK(p.loss[0] != '\0');
      }
      if (p.verified_by[0] != '\0') {
        CHECK(tests.count(p.verified_by) == 1);
      }
    }
  }
  for (const std::string &name : registered) {
    CHECK(declared.count(name) == 1);
  }
  CHECK_EQ(declared.size(), registered.size());
  CHECK(lossy > 40);
}

TEST(op_precision_selects_variants_from_the_arguments) {
  const OpPrecision *adjust = find_op_precision("adjust.apply");
  REQUIRE(adjust != nullptr);
  CHECK_EQ(std::string(select_precision_path(*adjust, {{"kind", "gradient_map"}}, 16)->when), std::string("gradient map"));
  CHECK_EQ(std::string(select_precision_path(*adjust, {{"kind", "gradient_map"}}, 16)->loss), std::string());
  std::vector<int> identity(256);
  for (int i = 0; i < 256; ++i) {
    identity[static_cast<std::size_t>(i)] = i;
  }
  const Json points = Json::array({Json::array({0, 0}), Json::array({255, 255})});
  CHECK_EQ(std::string(select_precision_path(*adjust, {{"kind", "curves"}, {"lut", identity}, {"points", points}}, 16)->when),
           std::string("curves from points"));
  identity[128] = 140;
  CHECK_EQ(std::string(select_precision_path(*adjust, {{"kind", "curves"}, {"lut", identity}, {"points", points}}, 16)->when),
           std::string("curves from a table"));
  CHECK_EQ(std::string(select_precision_path(*adjust, {{"kind", "curves"}, {"lut", Json::array()}}, 16)->when),
           std::string("curves from a table"));
  CHECK_EQ(std::string(select_precision_path(*adjust, {{"kind", "levels"}}, 16)->loss), std::string());
  const OpPrecision *rotate = find_op_precision("image.rotate");
  REQUIRE(rotate != nullptr);
  CHECK(select_precision_path(*rotate, {{"rotation", "arbitrary"}, {"angle", 30}}, 16)->low == LowBytes::Rebuilt);
  CHECK(select_precision_path(*rotate, {{"rotation", "cw90"}}, 16)->low == LowBytes::Moved);
  const OpPrecision *fill = find_op_precision("fill.apply");
  REQUIRE(fill != nullptr);
  CHECK(select_precision_path(*fill, Json::object(), 16)->low == LowBytes::Computed);
  CHECK(fallback_precision_path(*fill) == nullptr);
  const OpPrecision *filter = find_op_precision("filter.apply");
  REQUIRE(filter != nullptr);
  CHECK(select_precision_path(*filter, {{"kind", "gaussian_blur"}, {"radius", 2}}, 16)->low == LowBytes::Computed);
  REQUIRE(fallback_precision_path(*filter) != nullptr);
  CHECK_EQ(std::string(fallback_precision_path(*filter)->loss), std::string("computed at 8 bits per channel"));
}

TEST(op_precision_receipts_warn_when_an_eight_bit_operator_writes_a_sixteen_bit_layer) {
  Env env;
  Doc deep = gradient_doc(env, 16);
  const Json noise = op("filter.apply", deep.layer,
                        {{"kind", "add_noise"}, {"amount", 0.2}, {"distribution", "uniform"}, {"monochromatic", false}, {"seed", 3}});
  const Json filtered = deep.commit({noise});
  CHECK(has_loss(filtered, "filter.apply", "computed at 8 bits per channel"));
  CHECK_EQ(filtered.size(), std::size_t{1});
  CHECK(deep.commit({op("adjust.apply", deep.layer, {{"kind", "invert"}})}).empty());
  CHECK(deep.commit({op("layer.translate", deep.layer, {{"dx", 3}, {"dy", 2}})}).empty());
  CHECK(deep.commit({op("fill.apply", deep.layer, {{"color", {20, 30, 40, 255}}, {"rect", {{"x", 4}, {"y", 4}, {"w", 9}, {"h", 9}}}})})
            .empty());
  const Json rotated = deep.commit({op("image.rotate", "", {{"rotation", "arbitrary"}, {"angle", 30}})});
  CHECK(has_loss(rotated, "image.rotate", "resampled at 8 bits per channel"));
  CHECK(deep.commit({op("image.rotate", "", {{"rotation", "cw90"}})}).empty());
  const std::vector<std::uint8_t> payload(static_cast<std::size_t>(8) * 8 * 4, 200);
  const Json rect{{"x", 2}, {"y", 2}, {"w", 8}, {"h", 8}};
  const Json pasted = deep.commit({{{"op", "pixels.paste"}, {"args", {{"rect", rect}, {"name", "Eight"}, {"index", 1}}}}}, payload);
  CHECK(has_loss(pasted, "pixels.paste", "pasted at 8 bits per channel"));
  std::vector<std::uint8_t> planes = payload;
  planes.insert(planes.end(), payload.size(), 7);
  CHECK(deep.commit({{{"op", "pixels.paste"}, {"args", {{"rect", rect}, {"name", "Sixteen"}, {"index", 2}, {"depth", 16}}}}}, planes)
            .empty());
  const Json both = deep.commit({noise, op("layer.translate", deep.layer, {{"dx", 1}, {"dy", 0}}), noise});
  CHECK_EQ(both.size(), std::size_t{1});

  Call history = env.call("history.list", {{"document_id", deep.id}});
  REQUIRE(history.ok());
  std::size_t marked = 0;
  for (const Json &e : history.result()["entries"]) {
    REQUIRE(e["precision"].is_array());
    marked += e["precision"].empty() ? 0 : 1;
    for (const Json &n : e["precision"]) {
      CHECK(n.value("when", "") != "undeclared");
    }
  }
  CHECK_EQ(marked, std::size_t{4});

  Doc eight = gradient_doc(env, 8);
  Json eight_noise = noise;
  eight_noise["target_id"] = eight.layer;
  const Json plain = eight.commit({eight_noise});
  REQUIRE(plain.is_array());
  CHECK(plain.empty());
}

TEST(op_precision_warns_only_when_eight_bit_values_replace_low_bytes) {
  Env env;
  Doc d = gradient_doc(env, 16);
  d.commit({op("gradient.apply", d.layer,
               {{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", 96}, {"y1", 64}, {"from", {10, 40, 90, 255}},
                {"to", {240, 200, 120, 255}}, {"opacity", 1}})});
  const auto low_tiles = [&] {
    const Layer &l = env.kernel.documents().get(d.id)->state.layers[0];
    std::vector<const void *> out;
    for (int ty = 0; ty < l.low.tiles_y(); ++ty) {
      for (int tx = 0; tx < l.low.tiles_x(); ++tx) {
        out.push_back(l.low.tile_ptr(tx, ty).get());
      }
    }
    return out;
  };
  const std::vector<const void *> before = low_tiles();
  const Json blurred = d.commit({op("filter.apply", d.layer, {{"kind", "blur"}})});
  REQUIRE(blurred.is_array());
  CHECK_EQ(blurred.empty(), low_tiles() == before);
  const Json noisy = d.commit({op("filter.apply", d.layer,
                                  {{"kind", "add_noise"}, {"amount", 0.2}, {"distribution", "uniform"}, {"monochromatic", false}, {"seed", 5}})});
  CHECK(has_loss(noisy, "filter.apply", "computed at 8 bits per channel"));
  CHECK(low_tiles() != before);
}


TEST(precision_chain_accepts_every_declared_sixteen_bit_path) {
  std::size_t checked = 0;
  std::size_t narrowing = 0;
  for (const OpPrecision &d : op_precision_table()) {
    if (d.writes != Writes::Pixels) {
      continue;
    }
    for (const PrecisionPath &p : d.paths) {
      if (p.depth != 16) {
        continue;
      }
      try {
        narrowing += check_chain(Bits::U16, {path_stage(d.op, p)}).narrowed.size();
      } catch (const Error &e) {
        std::printf("    %s\n", e.what());
        CHECK(false);
      }
      ++checked;
    }
  }
  std::printf("    %zu 16-bit paths checked, %zu narrow with a declared loss\n", checked, narrowing);
  CHECK(checked > 60);
  CHECK(narrowing > 0);
  const OpPrecision *filter = find_op_precision("filter.apply");
  REQUIRE(filter != nullptr);
  const ChainCheck eight = check_chain(Bits::U16, {path_stage("filter.apply", *select_precision_path(*filter, {{"kind", "add_noise"}}, 16))});
  CHECK_EQ(eight.carried, 8);
  CHECK_EQ(eight.narrowed.size(), std::size_t{1});
  const ChainCheck blur = check_chain(Bits::U16, {path_stage("filter.apply", *select_precision_path(*filter, {{"kind", "gaussian_blur"}}, 16))});
  CHECK_EQ(blur.carried, 16);
  CHECK(blur.narrowed.empty());
}

TEST(precision_chain_rejects_an_undeclared_narrowing_and_names_the_step) {
  const std::vector<ChainStage> stages = {{"composite", Bits::U16, Bits::U16, "", false},
                                          {"resize", Bits::U8, Bits::U8, "", false},
                                          {"encode", Bits::U16, Bits::None, "", false}};
  std::string message;
  try {
    check_chain(Bits::U16, stages);
  } catch (const Error &e) {
    message = e.what();
  }
  CHECK(message.find("step 2 (resize)") != std::string::npos);
  CHECK(message.find("16-bit data to 8 bits") != std::string::npos);
  std::vector<ChainStage> declared = stages;
  declared[1].loss = "the export is resized";
  const ChainCheck ok = check_chain(Bits::U16, declared);
  CHECK_EQ(ok.carried, 8);
  REQUIRE(ok.narrowed.size() == std::size_t{1});
  CHECK_EQ(ok.narrowed[0], std::string("the export is resized"));
  CHECK(check_chain(Bits::U8, stages).narrowed.empty());
}

TEST(precision_chain_routes_exports_from_the_declared_stages) {
  const ExportRoute deep = route_export(16, 16, false, false, false);
  CHECK(deep.deep);
  CHECK(deep.check.narrowed.empty());
  CHECK_EQ(deep.check.carried, 16);
  const ExportRoute resized = route_export(16, 16, true, true, true);
  CHECK(!resized.deep);
  CHECK_EQ(resized.narrowed_by, std::string("the export is resized"));
  CHECK_EQ(resized.check.narrowed.size(), std::size_t{1});
  CHECK_EQ(route_export(16, 16, false, true, true).narrowed_by, std::string("the export is flattened onto a matte"));
  CHECK_EQ(route_export(16, 16, false, false, true).narrowed_by, std::string("the export is converted to sRGB"));
  CHECK_EQ(route_export(16, 8, false, false, false).narrowed_by, std::string("the format holds 8"));
  const ExportRoute eight = route_export(8, 16, true, false, false);
  CHECK(!eight.deep);
  CHECK(eight.check.narrowed.empty());
}
