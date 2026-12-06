#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/psd/psd_smart.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cmath>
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

template <typename Caller>
std::string upload(Caller &env, const Bytes &bytes) {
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

template <typename Caller>
Bytes exported(Caller &env, const std::string &doc, Json *report = nullptr) {
  Call out = env.call("document.export", {{"document_id", doc}, {"format", "psd"}});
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

const Json *node_named(const Json &nodes, const std::string &name) {
  for (const Json &n : nodes) {
    if (n["name"] == name) {
      return &n;
    }
  }
  return nullptr;
}

Bytes linked_data(const PsdLinkedFile &f) {
  return Bytes(f.block->begin() + static_cast<std::ptrdiff_t>(f.data),
               f.block->begin() + static_cast<std::ptrdiff_t>(f.data + f.data_size));
}

Bytes decoded(const Bytes &image, int &w, int &h) {
  Bytes out;
  CHECK(image_dimensions(image.data(), image.size(), w, h));
  out.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  std::string error;
  const int width = w;
  CHECK(decode_image(
      image.data(), image.size(),
      [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
        for (int r = 0; r < rows; ++r) {
          std::copy(rgba + static_cast<std::size_t>(r) * stride, rgba + static_cast<std::size_t>(r) * stride + width * 4,
                    out.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y + r) * width * 4));
        }
      },
      error));
  return out;
}

bool near_matrix(const Json &got, const std::vector<double> &want) {
  if (got.size() != want.size()) {
    return false;
  }
  for (std::size_t i = 0; i < want.size(); ++i) {
    if (std::fabs(got[i].get<double>() - want[i]) > 1e-9) {
      return false;
    }
  }
  return true;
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

const std::vector<double> kPerspective = {0.9, 0.2, 3.0, -0.1, 0.8, 4.0, 0.002, 0.001, 1.0};

}

TEST(psd_smart_object_from_photoshop_opens_as_a_smart_object_and_saves_unchanged) {
  Env env;
  const Bytes file = fixture("psd-tools-smartobject-layer.psd");
  REQUIRE(!file.empty());
  const PsdDocument original = parsed(file);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const Json &report = opened.result()["import_report"];
  CHECK(report["degraded"].empty());
  CHECK(mentions(report["preserved"], "1 smart objects with their embedded contents and transforms"));
  const Json *layer = node_named(opened.result()["nodes"], "Smart object");
  REQUIRE(layer != nullptr);
  REQUIRE(layer->contains("smart"));
  CHECK((*layer)["kind"] == "smart");
  CHECK((*layer)["smart"]["w"] == 32);
  CHECK((*layer)["smart"]["h"] == 32);
  CHECK(near_matrix((*layer)["smart"]["matrix"], {1, 0, 0, 0, 1, 0, 0, 0, 1}));
  CHECK((*layer)["smart"]["file"]["name"] == "A.png");
  CHECK((*layer)["smart"]["file"]["id"] == "903957cc-082d-464a-b13e-d55023442674");
  CHECK((*layer)["smart"]["file"]["size"] == 378);
  const std::string doc = opened.result()["document_id"];
  const std::string id = (*layer)["id"];

  const Bytes pixels = env.read_layer(doc, id);
  const PsdLayer &l = original.layers[0];
  Bytes want(32 * 32 * 4, 0);
  for (int y = 0; y < l.pixels.h; ++y) {
    std::copy(l.rgba.begin() + y * l.pixels.w * 4, l.rgba.begin() + (y + 1) * l.pixels.w * 4,
              want.begin() + ((l.pixels.y + y) * 32 + l.pixels.x) * 4);
  }
  CHECK(pixels == want);

  Call source = env.call("layer.read", {{"document_id", doc}, {"layer_id", id}, {"channel", "smart_source"}});
  REQUIRE(source.ok());
  const PsdLinkedFile *png = nullptr;
  std::vector<PsdLinkedFile> files;
  for (const PsdBlock &g : original.globals) {
    if (g.key == "lnk2") {
      files = psd_linked_files(g.data);
    }
  }
  REQUIRE(files.size() == 1);
  png = &files[0];
  int w = 0;
  int h = 0;
  const Bytes contents = decoded(linked_data(*png), w, h);
  CHECK(Bytes(source.binary.bytes(), source.binary.bytes() + source.binary.size) == contents);

  Json saved;
  const PsdDocument back = parsed(exported(env, doc, &saved));
  CHECK(saved["degraded"].empty());
  REQUIRE(back.layers.size() == 1);
  REQUIRE(block(back.layers[0].kept, "SoLd") != nullptr);
  CHECK(block(back.layers[0].kept, "SoLd")->data == block(original.layers[0].kept, "SoLd")->data);
  CHECK(block(back.layers[0].kept, "PlLd")->data == block(original.layers[0].kept, "PlLd")->data);
  REQUIRE(block(back.globals, "lnk2") != nullptr);
  CHECK(block(back.globals, "lnk2")->data == block(original.globals, "lnk2")->data);
}

TEST(psd_smart_object_with_an_identity_mesh_warp_opens_and_linked_files_keep_their_links) {
  Env env;
  const Bytes file = fixture("psd-tools-placedLayer.psd");
  REQUIRE(!file.empty());
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const Json &report = opened.result()["import_report"];
  CHECK(mentions(report["degraded"], "smart object 'linked-png' links to 'linked-layer.png', which is not in the file"));
  CHECK(mentions(report["degraded"], "smart object 'linked-psd' links to '1layer.psd', which is not in the file"));
  CHECK(report["degraded"].size() == 2);
  CHECK(mentions(report["preserved"], "2 linked smart objects with their links and cached pixels"));
  const Json *embedded = node_named(opened.result()["nodes"], "embedded-png");
  REQUIRE(embedded != nullptr);
  REQUIRE(embedded->contains("smart"));
  CHECK((*embedded)["smart"]["w"] == 64);
  CHECK(near_matrix((*embedded)["smart"]["matrix"], {1, 0, 96, 0, 1, 96, 0, 0, 1}));
  CHECK(!(*embedded)["smart"]["file"].contains("linked"));
  const Json *linked = node_named(opened.result()["nodes"], "linked-png");
  REQUIRE(linked != nullptr && linked->contains("smart"));
  CHECK((*linked)["kind"] == "smart");
  CHECK((*linked)["smart"]["file"]["linked"] == true);
  CHECK((*linked)["smart"]["file"]["name"] == "linked-layer.png");
  CHECK((*linked)["smart"]["file"]["id"] == "5a96c402-ab9c-1177-97ef-96ca454b82b7");
  CHECK((*linked)["smart"]["file"]["size"] == 0);
  const PsdDocument original = parsed(file);
  Json saved;
  const PsdDocument back = parsed(exported(env, opened.result()["document_id"], &saved));
  CHECK(saved["degraded"].empty());
  CHECK(mentions(saved["preserved"], "2 linked smart objects with their links"));
  REQUIRE(block(back.globals, "lnk2") != nullptr);
  REQUIRE(block(back.globals, "lnkE") != nullptr);
  CHECK(block(back.globals, "lnk2")->data == block(original.globals, "lnk2")->data);
  CHECK(block(back.globals, "lnkE")->data == block(original.globals, "lnkE")->data);
  REQUIRE(back.layers.size() == original.layers.size());
  for (std::size_t i = 0; i < original.layers.size(); ++i) {
    for (const char *key : {"SoLE", "SoLd", "PlLd"}) {
      const PsdBlock *was = block(original.layers[i].kept, key);
      const PsdBlock *now = block(back.layers[i].kept, key);
      CHECK((was == nullptr) == (now == nullptr));
      CHECK(!was || !now || was->data == now->data);
    }
  }
}

namespace {

struct LinkedDoc {
  Env env;
  PsdDocument original;
  std::string doc;
  std::string id;
  std::uint64_t rev = 0;
  Bytes pixels;

  LinkedDoc() {
    const Bytes file = fixture("psd-tools-placedLayer.psd");
    original = parsed(file);
    Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
    doc = opened.result()["document_id"];
    rev = opened.result()["revision"];
    id = node_named(opened.result()["nodes"], "linked-png")->at("id");
    pixels = env.read_layer(doc, id);
  }

  bool commit(const std::string &op, const Json &args = Json::object(), const Bytes &bin = {}) {
    return env.commit(doc, rev++, {{{"op", op}, {"target_id", id}, {"args", args}}}, Json::object(), bin).ok();
  }

  bool step(const char *method) { return env.call(method, {{"document_id", doc}, {"expected_revision", rev++}}).ok(); }

  const Bytes &sole() const { return block(original.layers[1].kept, "SoLE")->data; }
};

std::vector<std::string> link_ids(const PsdDocument &psd, const std::string &key) {
  std::vector<std::string> ids;
  if (const PsdBlock *b = block(psd.globals, key)) {
    for (const PsdLinkedFile &f : psd_linked_files(b->data)) {
      ids.push_back(f.id);
    }
  }
  return ids;
}

bool has(const std::vector<std::string> &ids, const std::string &id) {
  return std::find(ids.begin(), ids.end(), id) != ids.end();
}

}

TEST(psd_linked_smart_object_refuses_pixel_edits_and_comes_back_whole_after_rasterize_undo_and_recovery) {
  LinkedDoc d;
  const std::string uuid = "5a96c402-ab9c-1177-97ef-96ca454b82b7";
  Call fill = d.env.commit(d.doc, d.rev,
                           {{{"op", "fill.apply"},
                             {"target_id", d.id},
                             {"args", {{"color", {250, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 256}, {"h", 256}}}}}}});
  CHECK(!fill.ok());
  CHECK(fill.response["error"]["message"].get<std::string>().find("rasterize the smart object first") != std::string::npos);
  CHECK(d.env.read_layer(d.doc, d.id) == d.pixels);

  REQUIRE(d.commit("layer.rasterize"));
  CHECK(!d.env.snapshot(d.doc)["nodes"][1].contains("smart"));
  Json saved;
  PsdDocument back = parsed(exported(d.env, d.doc, &saved));
  CHECK(block(back.layers[1].kept, "SoLE") == nullptr);
  CHECK(saved["degraded"].empty());
  CHECK(!has(link_ids(back, "lnkE"), uuid));
  CHECK(has(link_ids(back, "lnkE"), "5a96c403-ab9c-1177-97ef-96ca454b82b7"));
  CHECK(d.env.read_layer(d.doc, d.id) == d.pixels);
  REQUIRE(d.commit("fill.apply", {{"color", {250, 0, 0, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 256}, {"h", 256}}}}));
  REQUIRE(d.step("edit.undo"));
  REQUIRE(d.step("edit.undo"));
  const Json snapshot = d.env.snapshot(d.doc);
  CHECK(snapshot["nodes"][1]["smart"]["file"]["id"] == uuid);
  back = parsed(exported(d.env, d.doc, &saved));
  CHECK(saved["degraded"].empty());
  REQUIRE(block(back.layers[1].kept, "SoLE") != nullptr);
  CHECK(block(back.layers[1].kept, "SoLE")->data == d.sole());
  CHECK(block(back.globals, "lnkE")->data == block(d.original.globals, "lnkE")->data);
  CHECK(d.env.read_layer(d.doc, d.id) == d.pixels);
  REQUIRE(d.step("edit.redo"));
  CHECK(block(parsed(exported(d.env, d.doc)).layers[1].kept, "SoLE") == nullptr);
  REQUIRE(d.step("edit.undo"));

  Restarted second(d.env.dir);
  Call rec = second.call("document.recover", {{"journal_id", d.doc}});
  REQUIRE(rec.ok());
  const Json *node = node_named(rec.result()["nodes"], "linked-png");
  REQUIRE(node != nullptr && node->contains("smart"));
  CHECK((*node)["smart"]["file"]["linked"] == true);
  CHECK((*node)["smart"]["file"]["name"] == "linked-layer.png");
  const PsdDocument again = parsed(exported(second, rec.result()["document_id"].get<std::string>(), &saved));
  CHECK(saved["degraded"].empty());
  REQUIRE(block(again.layers[1].kept, "SoLE") != nullptr);
  CHECK(block(again.layers[1].kept, "SoLE")->data == d.sole());
  CHECK(block(again.globals, "lnkE")->data == block(d.original.globals, "lnkE")->data);
}

TEST(psd_linked_smart_object_replaced_by_the_same_pixels_links_to_the_new_contents) {
  LinkedDoc d;
  const std::string uuid = "5a96c402-ab9c-1177-97ef-96ca454b82b7";
  REQUIRE(d.commit("layer.smart.replace", {{"w", 256}, {"h", 256}, {"binary_index", 0}}, d.pixels));
  CHECK(d.env.read_layer(d.doc, d.id) == d.pixels);
  Json saved;
  const PsdDocument back = parsed(exported(d.env, d.doc, &saved));
  CHECK(block(back.layers[1].kept, "SoLE") == nullptr);
  REQUIRE(block(back.layers[1].kept, "SoLd") != nullptr);
  const std::string fresh = psd_smart_id("SoLd", block(back.layers[1].kept, "SoLd")->data);
  CHECK(!fresh.empty() && fresh != uuid);
  CHECK(has(link_ids(back, "lnk2"), fresh));
  CHECK(!has(link_ids(back, "lnk2"), uuid));
  CHECK(!has(link_ids(back, "lnkE"), uuid));
  CHECK(has(link_ids(back, "lnkE"), "5a96c403-ab9c-1177-97ef-96ca454b82b7"));
  REQUIRE(block(back.layers[2].kept, "SoLE") != nullptr);
  CHECK(block(back.layers[2].kept, "SoLE")->data == block(d.original.layers[2].kept, "SoLE")->data);
}

TEST(psd_linked_smart_object_moved_is_saved_embedded_and_says_the_link_is_not_written) {
  LinkedDoc d;
  REQUIRE(d.commit("layer.translate", {{"dx", 5}, {"dy", 3}}));
  Json saved;
  const PsdDocument back = parsed(exported(d.env, d.doc, &saved));
  CHECK(block(back.layers[1].kept, "SoLE") == nullptr);
  CHECK(block(back.layers[1].kept, "SoLd") != nullptr);
  CHECK(mentions(saved["degraded"], "smart object 'linked-png': the link to 'linked-layer.png' not written"));
  REQUIRE(d.step("edit.undo"));
  const PsdDocument undone = parsed(exported(d.env, d.doc, &saved));
  CHECK(saved["degraded"].empty());
  REQUIRE(block(undone.layers[1].kept, "SoLE") != nullptr);
  CHECK(block(undone.layers[1].kept, "SoLE")->data == d.sole());
}

TEST(psd_smart_object_keeps_a_perspective_transform_and_its_contents_through_save_reopen_and_recovery) {
  Env env;
  const Bytes file = fixture("psd-tools-smartobject-layer.psd");
  const PsdDocument original = parsed(file);
  const Bytes png = linked_data(psd_linked_files(block(original.globals, "lnk2")->data)[0]);
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  std::uint64_t rev = opened.result()["revision"];
  const std::string id = node_named(opened.result()["nodes"], "Smart object")->at("id");
  REQUIRE(env.commit(doc, rev++,
                     {{{"op", "layer.transform"},
                       {"target_id", id},
                       {"args", {{"matrix", kPerspective}, {"resample", "bicubic"}}}}})
              .ok());
  const Bytes before = env.read_composite(doc);
  Json saved;
  const Bytes out = exported(env, doc, &saved);
  CHECK(saved["degraded"].empty());
  CHECK(mentions(saved["preserved"], "1 smart objects"));
  const PsdDocument back = parsed(out);
  REQUIRE(back.layers.size() == 1);
  const PsdBlock *sold = block(back.layers[0].kept, "SoLd");
  REQUIRE(sold != nullptr);
  CHECK(sold->data != block(original.layers[0].kept, "SoLd")->data);
  CHECK(psd_smart_id("SoLd", sold->data) == "903957cc-082d-464a-b13e-d55023442674");
  CHECK(psd_smart_id("PlLd", block(back.layers[0].kept, "PlLd")->data) == "903957cc-082d-464a-b13e-d55023442674");
  std::vector<PsdLinkedFile> files = psd_linked_files(block(back.globals, "lnk2")->data);
  REQUIRE(files.size() == 1);
  CHECK(files[0].kind == "liFD");
  CHECK(files[0].name == "A.png");
  CHECK(linked_data(files[0]) == png);

  Call reopened = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(reopened.ok());
  CHECK(reopened.result()["import_report"]["degraded"].empty());
  const Json *layer = node_named(reopened.result()["nodes"], "Smart object");
  REQUIRE(layer != nullptr && layer->contains("smart"));
  CHECK(near_matrix((*layer)["smart"]["matrix"], kPerspective));
  CHECK((*layer)["smart"]["file"]["sha256"] == to_hex(sha256(png.data(), png.size())));
  CHECK(env.read_composite(reopened.result()["document_id"]) == before);

  Restarted second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  const Json *recovered = node_named(rec.result()["nodes"], "Smart object");
  REQUIRE(recovered != nullptr && recovered->contains("smart"));
  CHECK((*recovered)["smart"]["file"]["name"] == "A.png");
  const PsdDocument again = parsed(exported(second, rec.result()["document_id"].get<std::string>()));
  files = psd_linked_files(block(again.globals, "lnk2")->data);
  REQUIRE(files.size() == 1);
  CHECK(linked_data(files[0]) == png);
}

TEST(psd_smart_object_made_in_the_editor_saves_its_contents_as_png_and_reopens_as_a_smart_object) {
  Env env;
  const Json created = env.create(40, 30, "transparent");
  const std::string doc = created["document_id"];
  std::uint64_t rev = created["revision"];
  const std::string layer = created["nodes"][0]["id"];
  REQUIRE(env.commit(doc, rev++,
                     {{{"op", "fill.apply"},
                       {"target_id", layer},
                       {"args", {{"color", {200, 40, 10, 255}}, {"rect", {{"x", 4}, {"y", 6}, {"w", 20}, {"h", 10}}}}}}})
              .ok());
  REQUIRE(env.commit(doc, rev++,
                     {{{"op", "fill.apply"},
                       {"target_id", layer},
                       {"args", {{"color", {10, 90, 220, 128}}, {"rect", {{"x", 14}, {"y", 2}, {"w", 6}, {"h", 20}}}}}}})
              .ok());
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.smart.convert"}, {"target_id", layer}}})).ok());
  const std::vector<double> rotate = {0.8, -0.3, 6.0, 0.3, 0.8, 2.0, 0.0, 0.0, 1.0};
  REQUIRE(env.commit(doc, rev++,
                     {{{"op", "layer.transform"}, {"target_id", layer}, {"args", {{"matrix", rotate}, {"resample", "bicubic"}}}}})
              .ok());
  Call source = env.call("layer.read", {{"document_id", doc}, {"layer_id", layer}, {"channel", "smart_source"}});
  REQUIRE(source.ok());
  const Bytes contents(source.binary.bytes(), source.binary.bytes() + source.binary.size);
  const Json smart = env.snapshot(doc)["nodes"][0]["smart"];
  const Bytes before = env.read_composite(doc);
  Json saved;
  const Bytes out = exported(env, doc, &saved);
  CHECK(saved["degraded"].empty());
  const PsdDocument back = parsed(out);
  const std::vector<PsdLinkedFile> files = psd_linked_files(block(back.globals, "lnk2")->data);
  REQUIRE(files.size() == 1);
  CHECK(files[0].type == "png ");
  int w = 0;
  int h = 0;
  CHECK(decoded(linked_data(files[0]), w, h) == contents);
  CHECK(w == smart["w"].get<int>());
  CHECK(h == smart["h"].get<int>());
  CHECK(psd_smart_id("SoLd", block(back.layers[0].kept, "SoLd")->data) == files[0].id);

  Call reopened = env.call("document.open", {{"asset_id", upload(env, out)}});
  REQUIRE(reopened.ok());
  CHECK(reopened.result()["import_report"]["degraded"].empty());
  const Json &node = reopened.result()["nodes"][0];
  REQUIRE(node.contains("smart"));
  CHECK(near_matrix(node["smart"]["matrix"], smart["matrix"].get<std::vector<double>>()));
  const std::string again = reopened.result()["document_id"];
  Call source2 = env.call("layer.read", {{"document_id", again}, {"layer_id", node["id"]}, {"channel", "smart_source"}});
  CHECK(Bytes(source2.binary.bytes(), source2.binary.bytes() + source2.binary.size) == contents);
  CHECK(env.read_composite(again) == before);
  const Bytes twice = exported(env, again);
  const PsdDocument back2 = parsed(twice);
  CHECK(block(back2.layers[0].kept, "SoLd")->data == block(back.layers[0].kept, "SoLd")->data);
  CHECK(block(back2.globals, "lnk2")->data == block(back.globals, "lnk2")->data);
}

TEST(psd_smart_object_blocks_are_not_written_after_the_layer_is_rasterized) {
  Env env;
  Call opened = env.call("document.open", {{"asset_id", upload(env, fixture("psd-tools-smartobject-layer.psd"))}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  std::uint64_t rev = opened.result()["revision"];
  const std::string id = node_named(opened.result()["nodes"], "Smart object")->at("id");
  REQUIRE(env.commit(doc, rev++, Json::array({{{"op", "layer.rasterize"}, {"target_id", id}}})).ok());
  const PsdDocument back = parsed(exported(env, doc));
  REQUIRE(back.layers.size() == 1);
  CHECK(block(back.layers[0].kept, "SoLd") == nullptr);
  CHECK(block(back.layers[0].kept, "PlLd") == nullptr);
  CHECK(block(back.globals, "lnk2") == nullptr);
  CHECK(block(back.globals, "lnkE") == nullptr);
}

TEST(psd_smart_object_blocks_are_written_byte_for_byte_again_after_undo_and_recovery) {
  Env env;
  const Bytes file = fixture("psd-tools-smartobject-layer.psd");
  const PsdDocument original = parsed(file);
  const Bytes &sold = block(original.layers[0].kept, "SoLd")->data;
  Call opened = env.call("document.open", {{"asset_id", upload(env, file)}});
  REQUIRE(opened.ok());
  const std::string doc = opened.result()["document_id"];
  std::uint64_t rev = opened.result()["revision"];
  const std::string id = node_named(opened.result()["nodes"], "Smart object")->at("id");
  const std::uint64_t generation = node_named(opened.result()["nodes"], "Smart object")->at("generation");
  const Json transform = {{{"op", "layer.transform"},
                           {"target_id", id},
                           {"args", {{"matrix", kPerspective}, {"resample", "bicubic"}}}}};
  REQUIRE(env.commit(doc, rev++, transform).ok());
  CHECK(block(parsed(exported(env, doc)).layers[0].kept, "SoLd")->data != sold);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev++}}).ok());
  const Json snapshot = env.snapshot(doc);
  CHECK(node_named(snapshot["nodes"], "Smart object")->at("generation").get<std::uint64_t>() != generation);
  Json saved;
  CHECK(block(parsed(exported(env, doc, &saved)).layers[0].kept, "SoLd")->data == sold);
  CHECK(saved["degraded"].empty());
  REQUIRE(env.call("edit.redo", {{"document_id", doc}, {"expected_revision", rev++}}).ok());
  CHECK(block(parsed(exported(env, doc)).layers[0].kept, "SoLd")->data != sold);
  REQUIRE(env.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev++}}).ok());

  Restarted second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  const PsdDocument again = parsed(exported(second, rec.result()["document_id"].get<std::string>()));
  CHECK(block(again.layers[0].kept, "SoLd")->data == sold);
  CHECK(block(again.layers[0].kept, "PlLd")->data == block(original.layers[0].kept, "PlLd")->data);
}
