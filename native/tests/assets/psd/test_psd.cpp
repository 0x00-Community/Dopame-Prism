#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/assets/store/asset_store.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/layer_tree.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/operators/composite/overflow.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include "../../../src/assets/codecs/compression_internal.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;

Bytes header_only_psd(int channels, int w, int h) {
  Bytes b = {'8', 'B', 'P', 'S', 0, 1, 0, 0, 0, 0, 0, 0};
  auto u16 = [&b](int v) {
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v));
  };
  auto u32 = [&](int v) {
    u16(v >> 16);
    u16(v & 0xffff);
  };
  u16(channels);
  u32(h);
  u32(w);
  u16(8);
  u16(3);
  u32(0);
  u32(0);
  u32(0);
  u16(0);
  b.resize(b.size() + static_cast<std::size_t>(channels) * static_cast<std::size_t>(w * h), 90);
  return b;
}

ThreadPool &ppool() {
  static ThreadPool p(4);
  return p;
}

TextEngine &ptypeset() {
  static TextEngine t;
  return t;
}

std::string upload(Env &env, const Bytes &bytes) {
  Call b = env.call("asset.begin", {{"name", "in.psd"}, {"size", bytes.size()}, {"chunk_bytes", kMinChunkBytes}});
  if (!b.ok()) {
    return "";
  }
  std::string id = b.result()["asset_id"];
  for (std::size_t at = 0; at < bytes.size(); at += kMinChunkBytes) {
    Bytes part(bytes.begin() + static_cast<std::ptrdiff_t>(at),
               bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), at + kMinChunkBytes)));
    env.call("asset.chunk", {{"asset_id", id}, {"offset", at}, {"sha256", to_hex(sha256(part.data(), part.size()))}},
             part);
  }
  env.call("asset.commit", {{"asset_id", id}});
  return id;
}

Bytes download(Env &env, const std::string &id, std::size_t size) {
  Bytes file;
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", id}, {"offset", at}, {"length", 300000}});
    if (!r.ok()) {
      break;
    }
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  return file;
}

Bytes read_mask(Env &env, const std::string &doc, const std::string &layer, int w, int h) {
  Call c = env.call("mask.read",
                    {{"document_id", doc}, {"layer_id", layer}, {"rect", {{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}}});
  return c.ok() ? Bytes(c.binary.bytes(), c.binary.bytes() + c.binary.size) : Bytes{};
}

bool mentions(const Json &list, const std::string &text) {
  for (const Json &line : list) {
    if (line.get<std::string>().find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

class Builder {
public:
  void u8(std::uint8_t v) { out.push_back(v); }
  void u16(std::uint16_t v) {
    u8(static_cast<std::uint8_t>(v >> 8));
    u8(static_cast<std::uint8_t>(v));
  }
  void u32(std::uint32_t v) {
    u16(static_cast<std::uint16_t>(v >> 16));
    u16(static_cast<std::uint16_t>(v));
  }
  void key(const char *k) { out.insert(out.end(), k, k + 4); }
  void bytes(const Bytes &b) { out.insert(out.end(), b.begin(), b.end()); }
  Bytes out;
};

struct TestLayer {
  std::string name;
  IRect rect;
  std::uint8_t opacity = 255;
  bool hidden = false;
  bool clipping = false;
  std::string blend = "norm";
  int section = -1;
  std::vector<std::string> blocks;
  Bytes rgba;
  Bytes low;
};

Bytes build_psd(int w, int h, int depth, const std::vector<TestLayer> &layers) {
  const int bpc = depth / 8;
  Builder info;
  info.u16(static_cast<std::uint16_t>(layers.size()));
  std::vector<Bytes> channels;
  for (const TestLayer &l : layers) {
    info.u32(static_cast<std::uint32_t>(l.rect.y));
    info.u32(static_cast<std::uint32_t>(l.rect.x));
    info.u32(static_cast<std::uint32_t>(l.rect.bottom()));
    info.u32(static_cast<std::uint32_t>(l.rect.right()));
    info.u16(4);
    const int ids[4] = {-1, 0, 1, 2};
    const int lanes[4] = {3, 0, 1, 2};
    for (int c = 0; c < 4; ++c) {
      Builder ch;
      ch.u16(0);
      for (int i = 0; i < l.rect.w * l.rect.h; ++i) {
        const std::uint8_t v = l.rgba.empty() ? 0 : l.rgba[static_cast<std::size_t>(i) * 4 + lanes[c]];
        ch.u8(v);
        if (bpc == 2) {
          ch.u8(l.low.empty() ? v : l.low[static_cast<std::size_t>(i) * 4 + lanes[c]]);
        }
      }
      info.u16(static_cast<std::uint16_t>(ids[c]));
      info.u32(static_cast<std::uint32_t>(ch.out.size()));
      channels.push_back(ch.out);
    }
    info.key("8BIM");
    info.key(l.blend.c_str());
    info.u8(l.opacity);
    info.u8(l.clipping ? 1 : 0);
    info.u8(static_cast<std::uint8_t>(0x08 | (l.hidden ? 0x02 : 0)));
    info.u8(0);
    Builder extra;
    extra.u32(0);
    extra.u32(0);
    extra.u8(static_cast<std::uint8_t>(l.name.size()));
    extra.out.insert(extra.out.end(), l.name.begin(), l.name.end());
    while ((extra.out.size() - 8) % 4 != 0) {
      extra.u8(0);
    }
    if (l.section >= 0) {
      extra.key("8BIM");
      extra.key("lsct");
      extra.u32(12);
      extra.u32(static_cast<std::uint32_t>(l.section));
      extra.key("8BIM");
      extra.key("pass");
    }
    for (const std::string &b : l.blocks) {
      extra.key("8BIM");
      extra.key(b.c_str());
      extra.u32(4);
      extra.u32(0);
    }
    info.u32(static_cast<std::uint32_t>(extra.out.size()));
    info.bytes(extra.out);
  }
  for (const Bytes &ch : channels) {
    info.bytes(ch);
  }
  if (info.out.size() % 2 != 0) {
    info.u8(0);
  }
  Builder f;
  f.key("8BPS");
  f.u16(1);
  for (int i = 0; i < 6; ++i) {
    f.u8(0);
  }
  f.u16(3);
  f.u32(static_cast<std::uint32_t>(h));
  f.u32(static_cast<std::uint32_t>(w));
  f.u16(static_cast<std::uint16_t>(depth));
  f.u16(3);
  f.u32(0);
  f.u32(0);
  f.u32(static_cast<std::uint32_t>(4 + info.out.size() + 4));
  f.u32(static_cast<std::uint32_t>(info.out.size()));
  f.bytes(info.out);
  f.u32(0);
  f.u16(0);
  for (int c = 0; c < 3; ++c) {
    for (int i = 0; i < w * h * bpc; ++i) {
      f.u8(255);
    }
  }
  return f.out;
}

Bytes solid(int w, int h, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
  Bytes out(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < out.size(); i += 4) {
    out[i] = r;
    out[i + 1] = g;
    out[i + 2] = b;
    out[i + 3] = a;
  }
  return out;
}

}

namespace {

bool reference_packbits(const std::uint8_t *src, std::size_t len, std::uint8_t *dst, std::size_t want) {
  std::size_t i = 0;
  std::size_t o = 0;
  while (i < len && o < want) {
    const auto n = static_cast<std::int8_t>(src[i++]);
    if (n >= 0) {
      const std::size_t run = static_cast<std::size_t>(n) + 1;
      const std::size_t count = std::min(run, want - o);
      if (count > len - i) {
        return false;
      }
      std::memcpy(dst + o, src + i, count);
      i += std::min(run, len - i);
      o += count;
    } else if (n != -128) {
      if (i >= len) {
        return false;
      }
      const std::size_t count = std::min(static_cast<std::size_t>(1 - n), want - o);
      std::memset(dst + o, src[i++], count);
      o += count;
    }
  }
  return o == want;
}

}

TEST(packbits_decode_matches_the_reference_on_random_and_damaged_streams) {
  std::mt19937 rng(374);
  int decoded = 0;
  int refused = 0;
  for (int round = 0; round < 20000; ++round) {
    const std::size_t want = rng() % 300;
    Bytes line(want);
    const int kind = static_cast<int>(rng() % 3);
    for (std::size_t x = 0; x < want;) {
      const std::size_t n = std::min<std::size_t>(want - x, 1 + rng() % (kind == 0 ? 4 : 140));
      const bool flat = rng() % 2 == 0;
      const auto v = static_cast<std::uint8_t>(rng());
      for (std::size_t k = 0; k < n; ++k) {
        line[x + k] = flat ? v : static_cast<std::uint8_t>(rng());
      }
      x += n;
    }
    ByteBuffer packed;
    packbits_encode(line.data(), want, packed);
    Bytes src(packed.begin(), packed.end());
    const int damage = static_cast<int>(rng() % 4);
    if (damage == 1 && !src.empty()) {
      src.resize(rng() % src.size());
    } else if (damage == 2) {
      for (int k = 0; k < 3 && !src.empty(); ++k) {
        src[rng() % src.size()] = static_cast<std::uint8_t>(rng());
      }
    } else if (damage == 3) {
      src.resize(rng() % 400);
      for (std::uint8_t &b : src) {
        b = static_cast<std::uint8_t>(rng());
      }
    }
    const std::size_t ask = damage == 0 ? want : rng() % 300;
    Bytes got(ask + 64, 0xa5);
    Bytes ref(ask + 64, 0xa5);
    std::unique_ptr<std::uint8_t[]> tight_src(new std::uint8_t[src.size()]);
    std::unique_ptr<std::uint8_t[]> tight_dst(new std::uint8_t[ask]);
    std::copy(src.begin(), src.end(), tight_src.get());
    const bool ok = packbits_decode(tight_src.get(), src.size(), got.data(), ask);
    CHECK_EQ(packbits_decode(tight_src.get(), src.size(), tight_dst.get(), ask), ok);
    const bool ref_ok = reference_packbits(src.data(), src.size(), ref.data(), ask);
    CHECK_EQ(ok, ref_ok);
    for (std::size_t k = ask; k < got.size(); ++k) {
      CHECK_EQ(static_cast<int>(got[k]), 0xa5);
    }
    if (ok) {
      CHECK(std::equal(got.begin(), got.begin() + static_cast<std::ptrdiff_t>(ask), ref.begin()));
      ++decoded;
    } else {
      ++refused;
    }
    if (damage == 0) {
      CHECK(ok);
      CHECK(std::equal(got.begin(), got.begin() + static_cast<std::ptrdiff_t>(want), line.begin()));
    }
  }
  CHECK(decoded > 5000);
  CHECK(refused > 1000);
}

TEST(psd_export_then_open_round_trips_layers_masks_and_pixels) {
  Env env;
  const int w = 300;
  const int h = 260;
  Json snap = env.create(w, h);
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops, const Bytes &bin = {}) {
    Call c = env.commit(doc, rev, std::move(ops), Json::object(), bin);
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "图层 ✓ one"}}}}}).ok());
  std::string a = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
  REQUIRE(commit({{{"op", "fill.apply"},
                   {"target_id", a},
                   {"args", {{"color", {200, 40, 90, 140}}, {"rect", {{"x", 30}, {"y", 20}, {"w", 150}, {"h", 120}}}}}},
                  {{"op", "layer.opacity.set"}, {"target_id", a}, {"args", {{"opacity", 0.6}}}},
                  {{"op", "layer.blend.set"}, {"target_id", a}, {"args", {{"mode", "multiply"}}}}})
              .ok());
  REQUIRE(commit({{{"op", "selection.set"},
                   {"args",
                    {{"mode", "replace"},
                     {"shape", {{"kind", "ellipse"}, {"x", 60}, {"y", 40}, {"w", 120}, {"h", 90}}},
                     {"antialias", true},
                     {"feather", 0}}}},
                  {{"op", "mask.add"}, {"target_id", a}, {"args", {{"from", "selection"}}}}})
              .ok());
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Hidden"}}}}}).ok());
  std::string b = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][2]["id"];
  REQUIRE(commit({{{"op", "selection.clear"}},
                  {{"op", "fill.apply"}, {"target_id", b}, {"args", {{"color", {10, 200, 30, 255}}}}},
                  {{"op", "layer.visibility.set"}, {"target_id", b}, {"args", {{"visible", false}}}},
                  {{"op", "mask.add"}, {"target_id", b}, {"args", {{"from", "reveal_all"}}}},
                  {{"op", "mask.enable"}, {"target_id", b}, {"args", {{"enabled", false}}}}})
              .ok());
  std::mt19937 rng(4);
  Bytes text(40 * 30 * 4);
  for (auto &v : text) {
    v = static_cast<std::uint8_t>(rng());
  }
  Json spec{{"content", "Hi"}, {"font", "Inter"}, {"size", 24},    {"color", {0, 0, 0}}, {"x", 250},
            {"y", 230},        {"align", "left"}, {"leading", 28}, {"antialias", true}};
  REQUIRE(commit({{{"op", "text.create"},
                   {"args",
                    {{"name", "Type"},
                     {"text", spec},
                     {"rect", {{"x", 270}, {"y", 240}, {"w", 40}, {"h", 30}}},
                     {"binary_index", 0}}}}},
                 text)
              .ok());

  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  CHECK_EQ(exported.result()["mime"].get<std::string>(), std::string("image/vnd.adobe.photoshop"));
  CHECK(mentions(exported.result()["export_report"]["preserved"], "1 type layers with their text"));
  CHECK(!mentions(exported.result()["export_report"]["degraded"], "type layer"));
  Bytes file = download(env, exported.result()["asset_id"], exported.result()["size"]);
  CHECK_EQ(to_hex(sha256(file.data(), file.size())), exported.result()["sha256"].get<std::string>());

  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const Json before = env.call("document.snapshot", {{"document_id", doc}}).result()["nodes"];
  const Json after = opened.result()["nodes"];
  std::string doc2 = opened.result()["document_id"];
  REQUIRE(after.size() == before.size());
  for (std::size_t i = 0; i < after.size(); ++i) {
    CHECK_EQ(after[i]["name"].get<std::string>(), before[i]["name"].get<std::string>());
    CHECK_EQ(after[i]["visible"].get<bool>(), before[i]["visible"].get<bool>());
    CHECK_EQ(after[i]["blend_mode"].get<std::string>(), before[i]["blend_mode"].get<std::string>());
    CHECK(std::abs(after[i]["opacity"].get<double>() - before[i]["opacity"].get<double>()) < 1.0 / 255.0 + 1e-9);
    CHECK(env.read_layer(doc2, after[i]["id"]) == env.read_layer(doc, before[i]["id"]));
    const bool had = before[i].contains("mask") && !before[i]["mask"].is_null();
    CHECK_EQ(after[i].contains("mask") && !after[i]["mask"].is_null(), had);
    if (had) {
      CHECK_EQ(after[i]["mask"]["enabled"].get<bool>(), before[i]["mask"]["enabled"].get<bool>());
      CHECK(read_mask(env, doc2, after[i]["id"], w, h) == read_mask(env, doc, before[i]["id"], w, h));
    }
  }
  CHECK(env.read_composite(doc2) == env.read_composite(doc));
  CHECK(mentions(opened.result()["import_report"]["preserved"], "4 layers"));
  CHECK(mentions(opened.result()["import_report"]["preserved"], "2 layer masks"));
  CHECK(mentions(opened.result()["import_report"]["preserved"], "1 type layers"));
  const Json &typed = after[after.size() - 1];
  REQUIRE(typed.contains("text"));
  CHECK_EQ(typed["text"]["content"].get<std::string>(), std::string("Hi"));
  CHECK(typed["text"]["x"] == 250);
  CHECK(typed["text"]["y"] == 230);
  CHECK(typed["text"]["size"] == 24);
}

TEST(psd_import_maps_groups_and_reports_unsupported_content) {
  const int w = 8;
  const int h = 6;
  std::vector<TestLayer> layers;
  TestLayer end;
  end.name = "</Layer group>";
  end.section = 3;
  layers.push_back(end);
  TestLayer child;
  child.name = "Child";
  child.rect = {1, 1, 3, 2};
  child.rgba = solid(3, 2, 255, 0, 0, 255);
  layers.push_back(child);
  TestLayer group;
  group.name = "Group";
  group.section = 1;
  group.hidden = true;
  group.opacity = 128;
  layers.push_back(group);
  TestLayer levels;
  levels.name = "Levels 1";
  levels.blocks = {"levl"};
  layers.push_back(levels);
  TestLayer type;
  type.name = "Title";
  type.rect = {4, 2, 6, 3};
  type.rgba = solid(6, 3, 0, 0, 255, 200);
  type.blocks = {"TySh"};
  layers.push_back(type);
  TestLayer clip;
  clip.name = "Clipped";
  clip.rect = {-2, -1, 4, 3};
  clip.rgba = solid(4, 3, 0, 255, 0, 255);
  clip.clipping = true;
  clip.blend = "zzzz";
  layers.push_back(clip);
  for (int depth : {8, 16}) {
    Bytes file = build_psd(w, h, depth, layers);
    PsdDocument psd;
    std::string error;
    REQUIRE(read_psd(file.data(), file.size(), psd, error, ppool()));
    DocState state;
    state.width = w;
    state.height = h;
    std::uint64_t next = 0;
    std::uint64_t clock = 0;
    Json report = import_psd(psd, state, next, clock, ppool(), ptypeset());
    REQUIRE(state.layers.size() == 4);
    CHECK_EQ(state.layers[0].name, std::string("Child"));
    CHECK(state.layers[0].visible);
    CHECK_EQ(state.layers[0].parent, state.layers[1].id);
    CHECK(state.layers[1].group);
    CHECK_EQ(state.layers[1].name, std::string("Group"));
    CHECK(!state.layers[1].visible);
    CHECK(state.layers[1].pass_through);
    CHECK(std::abs(state.layers[1].opacity - 128.0 / 255.0) < 1e-9);
    CHECK(state.layers[2].parent.empty());
    const std::uint8_t *px = state.layers[0].raster.pixel(2, 2);
    REQUIRE(px != nullptr);
    CHECK(px[0] == 255 && px[1] == 0 && px[3] == 255);
    CHECK(state.layers[3].raster.pixel(0, 0) != nullptr);
    CHECK(state.layers[3].blend == BlendMode::Normal);
    CHECK(check_tree(state).empty());
    CHECK(mentions(report["preserved"], "1 layer groups"));
    CHECK(mentions(report["lost"], "adjustment layer 'Levels 1' (Levels, unreadable"));
    CHECK(mentions(report["degraded"], "type layer 'Title' imported as pixels"));
    CHECK(!mentions(report["degraded"], "clipping"));
    CHECK(state.layers.back().clipped);
    CHECK_EQ(state.layers.back().name, std::string("Clipped"));
    CHECK(mentions(report["degraded"], "blend mode 'zzzz' replaced by Normal"));
    CHECK(!mentions(report["degraded"], "pixels outside the canvas cropped"));
    REQUIRE(state.layers.back().outside != nullptr);
    const IRect kept = content_bounds(state.layers.back().raster, state.layers.back().outside);
    CHECK(kept.x == -2 && kept.y == -1 && kept.w == 4 && kept.h == 3);
    CHECK_EQ(mentions(report["preserved"], "16 bits per channel"), depth == 16);
  }
}

TEST(psd_rejects_unsupported_and_damaged_files) {
  std::vector<TestLayer> layers(1);
  layers[0].name = "A";
  layers[0].rect = {0, 0, 4, 4};
  layers[0].rgba = solid(4, 4, 1, 2, 3, 255);
  Bytes good = build_psd(4, 4, 8, layers);
  PsdDocument psd;
  std::string error;
  CHECK(read_psd(good.data(), good.size(), psd, error, ppool()));
  Bytes cmyk = good;
  cmyk[25] = 4;
  PsdDocument a;
  CHECK(!read_psd(cmyk.data(), cmyk.size(), a, error, ppool()));
  CHECK(error.find("CMYK") != std::string::npos);
  Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(good.size() / 2));
  PsdDocument b;
  CHECK(!read_psd(cut.data(), cut.size(), b, error, ppool()));
  CHECK(error.find("truncated") != std::string::npos);
  Bytes bad = good;
  bad[0] = 'X';
  PsdDocument c;
  CHECK(!read_psd(bad.data(), bad.size(), c, error, ppool()));
  CHECK(!psd_signature(bad.data(), bad.size()));
}

TEST(psd_flat_file_uses_the_rle_composite) {
  const int w = 5;
  const int h = 3;
  Builder f;
  f.key("8BPS");
  f.u16(1);
  for (int i = 0; i < 6; ++i) {
    f.u8(0);
  }
  f.u16(3);
  f.u32(h);
  f.u32(w);
  f.u16(8);
  f.u16(3);
  f.u32(0);
  f.u32(0);
  f.u32(0);
  f.u16(1);
  for (int i = 0; i < 3 * h; ++i) {
    f.u16(2);
  }
  for (int c = 0; c < 3; ++c) {
    for (int y = 0; y < h; ++y) {
      f.u8(static_cast<std::uint8_t>(257 - w));
      f.u8(static_cast<std::uint8_t>(10 * (c + 1) + y));
    }
  }
  PsdDocument psd;
  std::string error;
  REQUIRE(read_psd(f.out.data(), f.out.size(), psd, error, ppool()));
  DocState state;
  state.width = w;
  state.height = h;
  std::uint64_t next = 0;
  std::uint64_t clock = 0;
  import_psd(psd, state, next, clock, ppool(), ptypeset());
  REQUIRE(state.layers.size() == 1);
  const std::uint8_t *px = state.layers[0].raster.pixel(4, 2);
  REQUIRE(px != nullptr);
  CHECK(px[0] == 12 && px[1] == 22 && px[2] == 32 && px[3] == 255);
}

TEST(psd_keeps_layer_pixels_outside_the_canvas) {
  Env env;
  Json snap = env.create(32, 32, Json::array({0, 0, 0, 0}));
  std::string doc = snap["document_id"];
  std::uint64_t rev = 0;
  auto commit = [&](const std::string &id, Json ops) {
    Call c = env.commit(id, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  };
  REQUIRE(commit(doc, Json::array({{{"op", "layer.create"}, {"args", {{"name", "Block"}}}}})).ok());
  const std::string layer = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(
      commit(doc, Json::array(
                      {{{"op", "fill.apply"},
                        {"target_id", layer},
                        {"args", {{"color", {0, 0, 255, 255}}, {"rect", {{"x", 20}, {"y", 4}, {"w", 8}, {"h", 8}}}}}}}))
          .ok());
  const Bytes original = env.read_layer(doc, layer);
  REQUIRE(
      commit(doc, Json::array({{{"op", "layer.translate"}, {"target_id", layer}, {"args", {{"dx", 20}, {"dy", 0}}}}}))
          .ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes file = download(env, exported.result()["asset_id"], exported.result()["size"]);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const Json node = opened.result()["nodes"][1];
  CHECK_EQ(node["content_bounds"]["x"].get<int>(), 40);
  CHECK(!mentions(opened.result()["import_report"]["degraded"], "cropped"));
  const std::string doc2 = opened.result()["document_id"];
  rev = opened.result()["revision"];
  REQUIRE(
      commit(doc2,
             Json::array({{{"op", "layer.translate"}, {"target_id", node["id"]}, {"args", {{"dx", -20}, {"dy", 0}}}}}))
          .ok());
  CHECK(env.read_layer(doc2, node["id"]) == original);
}

TEST(psd_round_trips_guides) {
  Env env;
  Json snap = env.create(40, 30);
  std::string doc = snap["document_id"];
  Call set = env.commit(doc, 0,
                        Json::array({{{"op", "document.guides.set"},
                                      {"target_id", ""},
                                      {"args", {{"h", {7.5, 20}}, {"v", {-3, 12.25}}}}}}));
  REQUIRE(set.ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  CHECK(mentions(exported.result()["export_report"]["preserved"], "4 guides"));
  Bytes file = download(env, exported.result()["asset_id"], exported.result()["size"]);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  CHECK_EQ(opened.result()["guides"], Json({{"h", {7.5, 20}}, {"v", {-3, 12.25}}}));
  CHECK(mentions(opened.result()["import_report"]["preserved"], "4 guides"));
}

TEST(psd_16_bit_round_trips_the_low_bytes) {
  const int w = 6;
  const int h = 4;
  TestLayer layer;
  layer.name = "Deep";
  layer.rect = {0, 0, w, h};
  layer.rgba = solid(w, h, 10, 20, 30, 255);
  layer.low = solid(w, h, 200, 7, 128, 255);
  layer.low[(1 * w + 2) * 4 + 0] = 99;
  Env env;
  Bytes file = build_psd(w, h, 16, {layer});
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  CHECK_EQ(opened.result()["bit_depth"].get<int>(), 16);
  CHECK(mentions(opened.result()["import_report"]["preserved"], "16 bits per channel"));
  const std::string doc = opened.result()["document_id"];
  auto low_at = [&](const std::string &id, int x, int y, int ch) {
    const Layer &l = env.kernel.documents().get(id)->state.layers[0];
    return std::make_pair(static_cast<int>(l.raster.pixel(x, y)[ch]), static_cast<int>(l.low.pixel(x, y)[ch]));
  };
  CHECK(low_at(doc, 0, 0, 0) == std::make_pair(10, 200));
  CHECK(low_at(doc, 2, 1, 0) == std::make_pair(10, 99));
  CHECK(low_at(doc, 3, 3, 1) == std::make_pair(20, 7));
  CHECK(low_at(doc, 3, 3, 2) == std::make_pair(30, 128));

  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  REQUIRE(out.size() > 26);
  CHECK_EQ((out[22] << 8) | out[23], 16);
  Call again = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(again.ok());
  const std::string doc2 = again.result()["document_id"];
  CHECK_EQ(again.result()["bit_depth"].get<int>(), 16);
  CHECK(low_at(doc2, 0, 0, 0) == std::make_pair(10, 200));
  CHECK(low_at(doc2, 2, 1, 0) == std::make_pair(10, 99));
  CHECK(low_at(doc2, 5, 3, 2) == std::make_pair(30, 128));
  CHECK(low_at(doc2, 5, 3, 3) == std::make_pair(255, 255));
}

TEST(psd_grayscale_documents_export_and_open_as_grayscale) {
  Env env;
  Json made = env.create(6, 4);
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {200, 40, 100, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 6}, {"h", 4}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  REQUIRE(env.commit(doc, 1, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"color", "gray"}}}}}).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  REQUIRE(out.size() > 26);
  CHECK_EQ((out[12] << 8) | out[13], 2);
  CHECK_EQ((out[24] << 8) | out[25], 1);
  Call again = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(again.ok());
  CHECK_EQ(again.result()["color_mode"].get<std::string>(), std::string("gray"));
  CHECK(mentions(again.result()["import_report"]["preserved"], "Grayscale mode"));
  const std::string doc2 = again.result()["document_id"];
  const Layer &l = env.kernel.documents().get(doc2)->state.layers[0];
  const std::uint8_t *p = l.raster.pixel(3, 2);
  CHECK(p[0] >= 94 && p[0] <= 96 && p[0] == p[1] && p[1] == p[2]);
}

TEST(psd_grayscale_levels_take_the_gray_record_for_every_channel) {
  Env env;
  Json made = env.create(4, 2);
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {100, 100, 100, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 2}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  REQUIRE(env.commit(doc, 1, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"color", "gray"}}}}}).ok());
  Json levels{{"kind", "levels"}, {"red_in_black", 0}, {"red_in_white", 150}, {"red_gamma", 1.0}, {"red_out_black", 0},
              {"red_out_white", 255}};
  REQUIRE(env.commit(doc, 2, {{{"op", "adjustment.create"}, {"args", levels}}}).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  Call again = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(again.ok());
  const std::vector<std::uint8_t> shown = env.read_composite(again.result()["document_id"]);
  REQUIRE(shown.size() >= 4);
  CHECK(std::abs(shown[0] - 170) <= 1);
  CHECK_EQ(+shown[1], +shown[0]);
  CHECK_EQ(+shown[2], +shown[0]);
}

TEST(psd_indexed_documents_round_trip_through_a_color_table) {
  Env env;
  Json made = env.create(9, 5);
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {200, 40, 100, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 5}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  REQUIRE(env.commit(doc, 1, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"color", "indexed"}, {"palette", "exact"}, {"colors", 16}}}}}).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  CHECK(mentions(exported.result()["export_report"]["preserved"], "Indexed Color mode (2 colors)"));
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  REQUIRE(out.size() > 26 + 4 + 768);
  CHECK_EQ((out[12] << 8) | out[13], 1);
  CHECK_EQ((out[22] << 8) | out[23], 8);
  CHECK_EQ((out[24] << 8) | out[25], 2);
  CHECK_EQ((out[26] << 24) | (out[27] << 16) | (out[28] << 8) | out[29], 768);
  Call again = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(again.ok());
  CHECK_EQ(again.result()["color_mode"].get<std::string>(), std::string("indexed"));
  CHECK_EQ(again.result()["palette"].size(), static_cast<std::size_t>(2));
  CHECK(mentions(again.result()["import_report"]["preserved"], "Indexed Color mode (2 colors)"));
  const std::string doc2 = again.result()["document_id"];
  const Layer &l = env.kernel.documents().get(doc2)->state.layers[0];
  CHECK_EQ(+l.raster.pixel(1, 2)[0], 200);
  CHECK_EQ(+l.raster.pixel(1, 2)[1], 40);
  CHECK_EQ(+l.raster.pixel(1, 2)[2], 100);
  CHECK_EQ(+l.raster.pixel(7, 2)[0], 255);
}

TEST(psd_bitmap_documents_round_trip_as_one_bit_pixels) {
  Env env;
  Json made = env.create(11, 3);
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {0, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 9}, {"h", 1}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  REQUIRE(env.commit(doc, 1, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"color", "gray"}}}}}).ok());
  REQUIRE(env.commit(doc, 2, {{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"color", "bitmap"}, {"method", "threshold"}}}}}).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  CHECK_EQ((out[22] << 8) | out[23], 1);
  CHECK_EQ((out[24] << 8) | out[25], 0);
  const std::size_t tail = out.size() - 2 * 3;
  CHECK_EQ(+out[tail], 0xFF);
  CHECK_EQ(+out[tail + 1], 0x80);
  CHECK_EQ(+out[tail + 2], 0x00);
  Call again = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(again.ok());
  CHECK_EQ(again.result()["color_mode"].get<std::string>(), std::string("bitmap"));
  const std::string doc2 = again.result()["document_id"];
  const Layer &l = env.kernel.documents().get(doc2)->state.layers[0];
  CHECK_EQ(+l.raster.pixel(8, 0)[0], 0);
  CHECK_EQ(+l.raster.pixel(9, 0)[0], 255);
  CHECK_EQ(+l.raster.pixel(0, 1)[0], 255);
}

TEST(psd_layer_color_labels_round_trip_and_journal) {
  Env env;
  Json made = env.create(8, 8);
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  REQUIRE(env.commit(doc, 0, {{{"op", "layer.color.set"}, {"target_id", bg}, {"args", {{"color", "violet"}}}}}).ok());
  CHECK_EQ(env.snapshot(doc)["nodes"][0]["color_label"].get<std::string>(), std::string("violet"));
  CHECK_EQ(env.commit(doc, 1, {{{"op", "layer.color.set"}, {"target_id", bg}, {"args", {{"color", "pink"}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  bool found = false;
  for (std::size_t i = 0; i + 14 < out.size(); ++i) {
    if (std::memcmp(out.data() + i, "8BIMlclr", 8) == 0) {
      found = out[i + 12] == 0 && out[i + 13] == 6;
      break;
    }
  }
  CHECK(found);
  Call again = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(again.ok());
  CHECK_EQ(again.result()["nodes"][0]["color_label"].get<std::string>(), std::string("violet"));
}

TEST(export_png_scales_and_mattes_on_request) {
  Env env;
  Json made = env.create(40, 20, "transparent");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {200, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 20}, {"h", 20}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"width", 20}, {"height", 10}, {"matte", {0, 0, 255}}});
  REQUIRE(exported.ok());
  CHECK_EQ(exported.result()["width"].get<int>(), 20);
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  Image img;
  std::string error;
  REQUIRE(decode_png(out.data(), out.size(), img, error));
  CHECK_EQ(img.width, 20);
  CHECK_EQ(img.height, 10);
  const std::uint8_t *left = img.rgba.data() + (5 * 20 + 2) * 4;
  const std::uint8_t *right = img.rgba.data() + (5 * 20 + 17) * 4;
  CHECK(left[0] > 190 && left[2] < 10 && left[3] == 255);
  CHECK(right[0] < 10 && right[2] > 245 && right[3] == 255);
  CHECK_EQ(env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"width", 0}}).code(), std::string("INVALID_ARGUMENT"));
}

TEST(export_gif_writes_a_palette_image_with_transparency) {
  Env env;
  Json made = env.create(30, 10, "transparent");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {20, 200, 60, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 15}, {"h", 10}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "gif"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  REQUIRE(out.size() > 13);
  const std::size_t t = 3u * (2u << (out[10] & 7));
  CHECK_EQ(t, std::size_t{6});
  REQUIRE(out.size() > 13 + t + 4);
  CHECK(std::memcmp(out.data(), "GIF89a", 6) == 0);
  CHECK_EQ(out[6] | (out[7] << 8), 30);
  CHECK_EQ(out[8] | (out[9] << 8), 10);
  CHECK_EQ(+out[13], 20);
  CHECK_EQ(+out[14], 200);
  CHECK_EQ(+out[15], 60);
  CHECK(out[13 + t] == 0x21 && out[14 + t] == 0xF9 && (out[16 + t] & 1) == 1);
  CHECK_EQ(+out.back(), 0x3B);
}

TEST(open_gif_as_an_indexed_document) {
  Env env;
  Json made = env.create(30, 10, "transparent");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {20, 200, 60, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 15}, {"h", 10}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "gif"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  Call opened = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(opened.ok());
  CHECK_EQ(opened.result()["width"].get<int>(), 30);
  CHECK_EQ(opened.result()["color_mode"].get<std::string>(), std::string("indexed"));
  CHECK_EQ(opened.result()["palette"].size(), static_cast<std::size_t>(1));
  const std::string doc2 = opened.result()["document_id"];
  const Layer &l = env.kernel.documents().get(doc2)->state.layers[0];
  CHECK_EQ(+l.raster.pixel(3, 3)[1], 200);
  CHECK_EQ(+l.raster.pixel(3, 3)[3], 255);
  CHECK(l.raster.pixel(25, 3) == nullptr || l.raster.pixel(25, 3)[3] == 0);
}

TEST(save_a_copy_writes_tiff_and_bmp_and_bmp_reopens) {
  Env env;
  Json made = env.create(12, 6, "transparent");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {30, 60, 220, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 6}, {"h", 6}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  Call tiff = env.call("document.export", {{"document_id", doc}, {"format", "tiff"}});
  REQUIRE(tiff.ok());
  Bytes t = download(env, tiff.result()["asset_id"], tiff.result()["size"]);
  CHECK(t.size() > 12 * 6 * 4);
  CHECK(t[0] == 'I' && t[1] == 'I' && t[2] == 42 && t[3] == 0);
  CHECK(t[8] == 30 && t[9] == 60 && t[10] == 220 && t[11] == 255);
  Call bmp = env.call("document.export", {{"document_id", doc}, {"format", "bmp"}});
  REQUIRE(bmp.ok());
  Bytes b = download(env, bmp.result()["asset_id"], bmp.result()["size"]);
  CHECK(b[0] == 'B' && b[1] == 'M');
  Call opened = env.call("document.open", {{"asset_id", upload(env, b)}});
  REQUIRE(opened.ok());
  const Layer &l = env.kernel.documents().get(opened.result()["document_id"].get<std::string>())->state.layers[0];
  CHECK_EQ(+l.raster.pixel(2, 2)[2], 220);
  CHECK_EQ(+l.raster.pixel(9, 2)[0], 255);
}

TEST(open_tiff_round_trips_the_tiff_writer) {
  Env env;
  Json made = env.create(9, 5, "transparent");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json fill{{"op", "fill.apply"},
            {"target_id", bg},
            {"args", {{"color", {240, 120, 10, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 5}}}}}};
  REQUIRE(env.commit(doc, 0, {fill}).ok());
  Call tiff = env.call("document.export", {{"document_id", doc}, {"format", "tiff"}});
  REQUIRE(tiff.ok());
  Bytes t = download(env, tiff.result()["asset_id"], tiff.result()["size"]);
  Call opened = env.call("document.open", {{"asset_id", upload(env, t)}});
  REQUIRE(opened.ok());
  CHECK_EQ(opened.result()["width"].get<int>(), 9);
  CHECK_EQ(opened.result()["height"].get<int>(), 5);
  const Layer &l = env.kernel.documents().get(opened.result()["document_id"].get<std::string>())->state.layers[0];
  CHECK_EQ(+l.raster.pixel(1, 1)[0], 240);
  CHECK_EQ(+l.raster.pixel(1, 1)[1], 120);
  CHECK_EQ(+l.raster.pixel(1, 1)[3], 255);
  CHECK(l.raster.pixel(7, 1) == nullptr || l.raster.pixel(7, 1)[3] == 0);
  Bytes broken(t.begin(), t.begin() + 40);
  CHECK(!env.call("document.open", {{"asset_id", upload(env, broken)}}).ok());
}

TEST(file_info_round_trips_through_psd_xmp_and_the_journal) {
  Env env;
  Json made = env.create(8, 8);
  const std::string doc = made["document_id"];
  Json info{{"title", "Harbour <dawn> & mist"},
            {"author", "A. Painter"},
            {"description", "Study"},
            {"keywords", {"sea", "boats"}},
            {"copyright_status", "copyrighted"},
            {"copyright_notice", "(c) 2026"},
            {"copyright_url", "https://example.com/rights"}};
  REQUIRE(env.commit(doc, 0, {{{"op", "document.info.set"}, {"args", {{"info", info}}}}}).ok());
  CHECK(env.snapshot(doc)["info"] == info);
  CHECK_EQ(env.commit(doc, 1, {{{"op", "document.info.set"}, {"args", {{"info", {{"copyright_status", "maybe"}}}}}}}).code(),
           std::string("INVALID_ARGUMENT"));
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  Call again = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(again.ok());
  CHECK(again.result()["info"] == info);
  CHECK(mentions(again.result()["import_report"]["preserved"], "file info (XMP)"));
}

TEST(export_layer_alone_trims_to_its_pixels_and_skips_empty_layers) {
  Env env;
  Json made = env.create(20, 10, "transparent");
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "fill.apply"}, {"target_id", bg}, {"args", {{"color", {220, 30, 40, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 4}, {"h", 4}}}}}}}));
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Top"}, {"index", 1}}}}}));
  const std::string top = env.snapshot(doc)["nodes"][1]["id"];
  REQUIRE(commit({{{"op", "fill.apply"}, {"target_id", top}, {"args", {{"color", {20, 60, 230, 255}}, {"rect", {{"x", 10}, {"y", 5}, {"w", 6}, {"h", 3}}}}}}}));
  REQUIRE(commit({{{"op", "layer.visibility.set"}, {"target_id", top}, {"args", {{"visible", false}}}}}));
  REQUIRE(commit({{{"op", "layer.create"}, {"args", {{"name", "Empty"}, {"index", 2}}}}}));
  const std::string empty = env.snapshot(doc)["nodes"][2]["id"];
  auto open = [&](const Call &c) {
    Bytes png = download(env, c.result()["asset_id"], c.result()["size"]);
    return env.call("document.open", {{"asset_id", upload(env, png)}});
  };
  auto layer0 = [&](const Call &opened) -> const Layer & {
    return env.kernel.documents().get(opened.result()["document_id"].get<std::string>())->state.layers[0];
  };
  Call t = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"layer", top}, {"trim", true}});
  REQUIRE(t.ok());
  CHECK_EQ(t.result()["width"].get<int>(), 6);
  CHECK_EQ(t.result()["height"].get<int>(), 3);
  Call to = open(t);
  REQUIRE(to.ok());
  const Layer &tl = layer0(to);
  CHECK_EQ(+tl.raster.pixel(0, 0)[2], 230);
  CHECK_EQ(+tl.raster.pixel(5, 2)[3], 255);
  Call b = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"layer", bg}});
  REQUIRE(b.ok());
  CHECK_EQ(b.result()["width"].get<int>(), 20);
  Call bo = open(b);
  REQUIRE(bo.ok());
  const Layer &bl = layer0(bo);
  CHECK_EQ(+bl.raster.pixel(1, 1)[0], 220);
  CHECK(bl.raster.pixel(12, 6) == nullptr || bl.raster.pixel(12, 6)[3] == 0);
  Call e = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"layer", empty}, {"trim", true}});
  REQUIRE(e.ok());
  CHECK(e.result()["empty"] == true);
  CHECK(!e.result().contains("asset_id"));
  CHECK(env.snapshot(doc)["nodes"][1]["visible"] == false);
  CHECK_EQ(env.call("document.export", {{"document_id", doc}, {"format", "psd"}, {"layer", top}}).code(), std::string("INVALID_ARGUMENT"));
  Call scaled = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"layer", top}, {"trim", true}, {"scale", 2.0}});
  REQUIRE(scaled.ok());
  CHECK_EQ(scaled.result()["width"].get<int>(), 12);
  CHECK_EQ(scaled.result()["height"].get<int>(), 6);
  Call so = open(scaled);
  REQUIRE(so.ok());
  const Layer &sl = layer0(so);
  CHECK_EQ(+sl.raster.pixel(6, 3)[2], 230);
  CHECK_EQ(+sl.raster.pixel(11, 5)[3], 255);
  Call sized = env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"layer", top}, {"trim", true}, {"width", 3}, {"height", 2}});
  REQUIRE(sized.ok());
  CHECK_EQ(sized.result()["width"].get<int>(), 3);
  CHECK_EQ(env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"scale", 2.0}, {"width", 4}}).code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(env.call("document.export", {{"document_id", doc}, {"format", "png"}, {"layer", "nope"}}).code(), std::string("NOT_FOUND"));
}

TEST(jpeg_tiff_and_png_carry_file_info_as_xmp_both_ways) {
  Env env;
  Json made = env.create(10, 6);
  const std::string doc = made["document_id"];
  Json info{{"title", "Pier & <gulls>"}, {"copyright_status", "copyrighted"}, {"copyright_notice", "(c) Studio"}};
  REQUIRE(env.commit(doc, 0, {{{"op", "document.info.set"}, {"args", {{"info", info}}}}}).ok());
  for (const char *format : {"jpeg", "tiff", "png"}) {
    Call c = env.call("document.export", {{"document_id", doc}, {"format", format}});
    REQUIRE(c.ok());
    Bytes b = download(env, c.result()["asset_id"], c.result()["size"]);
    const std::string s(b.begin(), b.end());
    const std::size_t from = s.find("<x:xmpmeta");
    const std::size_t to = s.find("</x:xmpmeta>");
    REQUIRE(from != std::string::npos && to != std::string::npos);
    CHECK(info_from_xmp(s.substr(from, to + 12 - from)) == info);
    if (std::string(format) == "jpeg") {
      CHECK(s.find("http://ns.adobe.com/xap/1.0/") != std::string::npos);
      CHECK_EQ(+b[s.find("http://ns.adobe.com/xap/1.0/") - 3], 0xE1);
    }
    Call opened = env.call("document.open", {{"asset_id", upload(env, b)}});
    REQUIRE(opened.ok());
    CHECK_EQ(opened.result()["width"].get<int>(), 10);
    CHECK(env.snapshot(opened.result()["document_id"].get<std::string>())["info"] == info);
  }
  Call plain = env.call("document.export", {{"document_id", made["document_id"]}, {"format", "png"}, {"embed_profile", false}});
  REQUIRE(plain.ok());
  Bytes p = download(env, plain.result()["asset_id"], plain.result()["size"]);
  CHECK(std::string(p.begin() + 37, p.begin() + 41) == "iTXt");
}

TEST(gif_export_limits_the_palette_to_the_requested_colors) {
  Env env;
  Json made = env.create(64, 16);
  const std::string doc = made["document_id"];
  const std::string bg = made["nodes"][0]["id"];
  Json ops = Json::array();
  for (int i = 0; i < 64; ++i) {
    ops.push_back({{"op", "fill.apply"}, {"target_id", bg}, {"args", {{"color", {i * 4, 255 - i * 4, (i * 37) % 256, 255}}, {"rect", {{"x", i}, {"y", 0}, {"w", 1}, {"h", 16}}}}}});
  }
  REQUIRE(env.commit(doc, 0, ops).ok());
  for (int colors : {256, 32, 8}) {
    Call c = env.call("document.export", {{"document_id", doc}, {"format", "gif"}, {"colors", colors}, {"dither", false}});
    REQUIRE(c.ok());
    Bytes g = download(env, c.result()["asset_id"], c.result()["size"]);
    REQUIRE(g.size() > 13);
    const int table = 2 << (g[10] & 7);
    CHECK(table <= std::max(colors, 2));
    CHECK(table >= std::min(colors, 64) / 2);
  }
  CHECK_EQ(env.call("document.export", {{"document_id", doc}, {"format", "gif"}, {"colors", 1}}).code(), std::string("INVALID_ARGUMENT"));
}

namespace {

Bytes psd_header(std::uint32_t w, std::uint32_t h, std::uint16_t channels) {
  Builder f;
  f.key("8BPS");
  f.u16(1);
  for (int i = 0; i < 6; ++i) {
    f.u8(0);
  }
  f.u16(channels);
  f.u32(h);
  f.u32(w);
  f.u16(8);
  f.u16(channels == 1 ? 1 : 3);
  return f.out;
}

}

TEST(open_rejects_an_oversized_psd_header_before_reading_pixels) {
  Env env;
  Builder f;
  f.bytes(psd_header(40000, 40000, 1));
  f.u32(0);
  f.u32(0);
  f.u32(0);
  f.u16(1);
  for (int y = 0; y < 40000; ++y) {
    f.u16(0);
  }
  Call opened = env.call("document.open", {{"asset_id", upload(env, f.out)}});
  CHECK(!opened.ok());
  CHECK_EQ(opened.code(), std::string("OUT_OF_BUDGET"));
  Bytes header_only = psd_header(40000, 40000, 3);
  Call bare = env.call("document.open", {{"asset_id", upload(env, header_only)}});
  CHECK_EQ(bare.code(), std::string("OUT_OF_BUDGET"));
}

TEST(psd_rle_channel_with_short_rows_fails_before_allocating_the_layer) {
  const int side = 200000;
  Builder layer;
  layer.u16(1);
  layer.u32(0);
  layer.u32(0);
  layer.u32(static_cast<std::uint32_t>(side));
  layer.u32(static_cast<std::uint32_t>(side));
  layer.u16(1);
  layer.u16(0);
  layer.u32(static_cast<std::uint32_t>(2 + side * 2));
  layer.key("8BIM");
  layer.key("norm");
  layer.u8(255);
  layer.u8(0);
  layer.u8(0x08);
  layer.u8(0);
  layer.u32(12);
  layer.u32(0);
  layer.u32(0);
  layer.u8(3);
  layer.bytes({'a', 'b', 'c'});
  layer.u16(1);
  for (int y = 0; y < side; ++y) {
    layer.u16(0);
  }
  Builder f;
  f.bytes(psd_header(64, 64, 1));
  f.u32(0);
  f.u32(0);
  f.u32(static_cast<std::uint32_t>(layer.out.size() + 4));
  f.u32(static_cast<std::uint32_t>(layer.out.size()));
  f.bytes(layer.out);
  PsdDocument psd;
  std::string error;
  CHECK(!read_psd(f.out.data(), f.out.size(), psd, error, ppool()));
  CHECK(error.find("truncated") != std::string::npos);
}

TEST(psd_round_trips_layer_and_channel_names_outside_the_bmp) {
  Env env;
  Json made = env.create(16, 12);
  const std::string doc = made["document_id"];
  const std::string name = "图层 é 😀";
  REQUIRE(env.commit(doc, 0,
                     {{{"op", "layer.create"}, {"args", {{"name", name}}}},
                      {{"op", "channel.create"}, {"args", {{"name", "通道 😀"}}}}})
              .ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes file = download(env, exported.result()["asset_id"], exported.result()["size"]);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  REQUIRE(opened.result()["nodes"].size() == 2);
  CHECK_EQ(opened.result()["nodes"][1]["name"].get<std::string>(), name);
  REQUIRE(opened.result()["channels"].size() == 1);
  CHECK_EQ(opened.result()["channels"][0]["name"].get<std::string>(), std::string("通道 😀"));
}

TEST(psd_round_trips_every_blend_mode_key) {
  Env env;
  Json made = env.create(8, 8);
  const std::string doc = made["document_id"];
  const std::vector<std::string> &names = blend_mode_names();
  const char *keys[] = {"norm", "mul ", "scrn", "over", "dark", "lite", "div ", "idiv", "hLit",
                        "sLit", "diff", "smud", "lddg", "diss", "lbrn", "dkCl", "lgCl", "vLit",
                        "lLit", "pLit", "hMix", "fsub", "fdiv", "hue ", "sat ", "colr", "lum "};
  REQUIRE(names.size() == sizeof(keys) / sizeof(keys[0]));
  Json create = Json::array();
  for (const std::string &n : names) {
    create.push_back(Json{{"op", "layer.create"}, {"args", {{"name", n}}}});
  }
  REQUIRE(env.commit(doc, 0, create).ok());
  Json set = Json::array();
  const Json before = env.snapshot(doc);
  for (const Json &node : before["nodes"]) {
    const std::string name = node["name"];
    if (std::find(names.begin(), names.end(), name) == names.end()) {
      continue;
    }
    set.push_back(Json{{"op", "fill.apply"},
                       {"target_id", node["id"]},
                       {"args", {{"color", {200, 40, 90, 255}}, {"rect", {{"x", 1}, {"y", 1}, {"w", 3}, {"h", 3}}}}}});
    set.push_back(Json{{"op", "layer.blend.set"}, {"target_id", node["id"]}, {"args", {{"mode", name}}}});
  }
  REQUIRE(env.commit(doc, 1, set).ok());
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
  REQUIRE(exported.ok());
  Bytes out = download(env, exported.result()["asset_id"], exported.result()["size"]);
  for (const char *key : keys) {
    const std::string sig = std::string("8BIM") + key;
    bool found = false;
    for (std::size_t i = 0; i + 8 <= out.size() && !found; ++i) {
      found = std::memcmp(out.data() + i, sig.data(), 8) == 0;
    }
    CHECK(found);
    if (!found) {
      std::fprintf(stderr, "    blend key '%s' not written\n", key);
    }
  }
  Call opened = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(opened.ok());
  int matched = 0;
  const Json after = opened.result();
  for (const Json &node : after["nodes"]) {
    const std::string name = node["name"];
    if (std::find(names.begin(), names.end(), name) == names.end()) {
      continue;
    }
    CHECK_EQ(node["blend_mode"].get<std::string>(), name);
    ++matched;
  }
  CHECK_EQ(matched, static_cast<int>(names.size()));
  CHECK(!mentions(after["import_report"]["degraded"], "blend mode"));
}

TEST(psd_with_fewer_channels_than_its_color_mode_is_refused) {
  ThreadPool pool(2);
  for (PsdPixels pixels : {PsdPixels::Buffers, PsdPixels::Streamed}) {
    for (int channels : {0, 1, 2, 57}) {
      const Bytes b = header_only_psd(channels, 5, 4);
      PsdDocument psd;
      std::string error;
      CHECK(!read_psd(b.data(), b.size(), psd, error, pool, pixels));
      CHECK(error.find("channels") != std::string::npos);
    }
    const Bytes ok = header_only_psd(3, 5, 4);
    PsdDocument psd;
    std::string error;
    REQUIRE(read_psd(ok.data(), ok.size(), psd, error, pool, pixels));
    CHECK_EQ(psd.width, 5);
  }
  PsdDocument psd;
  std::string error;
  const Bytes merged = header_only_psd(3, 5, 4);
  REQUIRE(read_psd(merged.data(), merged.size(), psd, error, pool));
  CHECK_EQ(psd.merged.size(), std::size_t{5 * 4 * 4});
  CHECK_EQ(static_cast<int>(psd.merged[0]), 90);
}

TEST(psd_alpha_channel_that_is_also_the_composite_transparency_is_not_read_after_a_move) {
  Bytes b = {'8', 'B', 'P', 'S', 0, 1, 0, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 4, 0, 0, 0, 5, 0, 8, 0, 1, 0, 0, 0, 0};
  const Bytes resources = {'8', 'B', 'I', 'M', 0x03, 0xee, 0, 0, 0, 0, 0, 4, 1, 'A', 1, 'B'};
  b.insert(b.end(), {0, 0, 0, static_cast<std::uint8_t>(resources.size())});
  b.insert(b.end(), resources.begin(), resources.end());
  b.insert(b.end(), {0, 0, 0, 6, 0, 0, 0, 2, 0, 0});
  b.insert(b.end(), {0, 0});
  for (std::uint8_t v : {250, 40, 200}) {
    b.insert(b.end(), 20, v);
  }
  for (PsdPixels pixels : {PsdPixels::Buffers, PsdPixels::Streamed}) {
    PsdDocument psd;
    std::string error;
    REQUIRE(read_psd(b.data(), b.size(), psd, error, ppool(), pixels));
    CHECK(psd.has_layer_section);
    CHECK_EQ(psd.alpha_names.size(), std::size_t{2});
    if (pixels == PsdPixels::Buffers) {
      REQUIRE(psd.merged.size() == std::size_t{20 * 4});
      CHECK_EQ(static_cast<int>(psd.merged[0]), 223);
      CHECK_EQ(static_cast<int>(psd.merged[3]), 40);
      REQUIRE(psd.alpha_planes.size() == 2);
      CHECK(psd.alpha_planes[0] == Bytes(20, 40));
      CHECK(psd.alpha_planes[1] == Bytes(20, 200));
    } else {
      CHECK_EQ(psd.alpha_sources.size(), std::size_t{2});
    }
  }
}

TEST(psb_reads_every_global_block_with_an_8_byte_length) {
  Builder f;
  f.key("8BPS");
  f.u16(2);
  f.bytes(Bytes(6, 0));
  f.u16(3);
  f.u32(2);
  f.u32(2);
  f.u16(8);
  f.u16(3);
  f.u32(0);
  f.u32(0);
  Builder globals;
  const char *const keys[] = {"lnkE", "pths", "cinf", "Patt"};
  for (const char *key : keys) {
    const bool wide = std::string(key) != "Patt";
    globals.key("8BIM");
    globals.key(key);
    if (wide) {
      globals.u32(0);
    }
    globals.u32(4);
    globals.key(key);
  }
  f.u32(0);
  f.u32(static_cast<std::uint32_t>(8 + 4 + globals.out.size()));
  f.u32(0);
  f.u32(0);
  f.u32(0);
  f.bytes(globals.out);
  f.u16(0);
  f.bytes(Bytes(2 * 2 * 3, 77));
  PsdDocument psd;
  std::string error;
  REQUIRE(read_psd(f.out.data(), f.out.size(), psd, error, ppool()));
  REQUIRE(psd.globals.size() == 4u);
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK_EQ(psd.globals[i].key, std::string(keys[i]));
    CHECK(psd.globals[i].data == Bytes(keys[i], keys[i] + 4));
  }
}

TEST(psd_global_blocks_are_padded_by_their_length_not_by_the_file_offset) {
  Builder f;
  f.key("8BPS");
  f.u16(1);
  f.bytes(Bytes(6, 0));
  f.u16(3);
  f.u32(2);
  f.u32(2);
  f.u16(8);
  f.u16(3);
  f.u32(0);
  f.u32(0);
  Builder globals;
  globals.key("8BIM");
  globals.key("Patt");
  globals.u32(0);
  globals.key("8BIM");
  globals.key("CAI ");
  globals.u32(5);
  globals.bytes(Bytes{1, 2, 3, 4, 5});
  globals.bytes(Bytes(3, 0));
  globals.key("8BIM");
  globals.key("lnk2");
  globals.u32(4);
  globals.key("lnk2");
  f.u32(static_cast<std::uint32_t>(4 + 4 + globals.out.size()));
  f.u32(0);
  f.u32(0);
  f.bytes(globals.out);
  f.u16(0);
  f.bytes(Bytes(2 * 2 * 3, 77));
  PsdDocument psd;
  std::string error;
  REQUIRE(read_psd(f.out.data(), f.out.size(), psd, error, ppool()));
  REQUIRE(psd.globals.size() == 2u);
  CHECK_EQ(psd.globals[0].key, std::string("Patt"));
  CHECK_EQ(psd.globals[1].key, std::string("lnk2"));
  CHECK(psd.globals[1].data == Bytes({'l', 'n', 'k', '2'}));
}
