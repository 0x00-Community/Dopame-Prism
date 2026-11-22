#include "editor/frame.hpp"
#include "editor/png_codec.hpp"

#include "json.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char **environ;

using Json = nlohmann::json;

namespace {

int g_failures = 0;

void expect(bool cond, const std::string &what) {
  if (!cond) {
    ++g_failures;
    std::fprintf(stderr, "  FAIL %s\n", what.c_str());
  } else {
    std::fprintf(stderr, "  ok   %s\n", what.c_str());
  }
}

struct Worker {
  pid_t pid = -1;
  int to_worker = -1;
  int from_worker = -1;
};

Worker spawn_worker(const std::string &path, const std::string &data_dir) {
  int in_pipe[2];
  int out_pipe[2];
  if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0) {
    std::perror("pipe");
    std::exit(1);
  }
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, in_pipe[0], 0);
  posix_spawn_file_actions_adddup2(&actions, out_pipe[1], 1);
  posix_spawn_file_actions_addclose(&actions, in_pipe[1]);
  posix_spawn_file_actions_addclose(&actions, out_pipe[0]);
  std::vector<std::string> args = {path, "--data-dir", data_dir};
  std::vector<char *> argv;
  for (auto &a : args) {
    argv.push_back(&a[0]);
  }
  argv.push_back(nullptr);
  Worker w;
  if (posix_spawn(&w.pid, path.c_str(), &actions, nullptr, argv.data(), environ) != 0) {
    std::perror("posix_spawn");
    std::exit(1);
  }
  posix_spawn_file_actions_destroy(&actions);
  close(in_pipe[0]);
  close(out_pipe[1]);
  w.to_worker = in_pipe[1];
  w.from_worker = out_pipe[0];
  return w;
}

int request_counter = 0;

void send(Worker &w, const std::string &method, const Json &payload, const std::vector<std::uint8_t> &bin = {}) {
  Json req{{"protocol_version", "1.0"}, {"request_id", "r" + std::to_string(++request_counter)},
           {"session_id", "e2e"},       {"trace_id", "t-e2e"},
           {"method", method},          {"payload", payload}};
  if (!editor::write_frame(w.to_worker, req.dump(), bin.data(), bin.size())) {
    std::fprintf(stderr, "write to worker failed\n");
    std::exit(1);
  }
}

struct Response {
  Json json;
  std::vector<std::uint8_t> binary;
};

Response receive(Worker &w) {
  editor::InFrame in;
  editor::ReadStatus st = editor::read_frame(w.from_worker, in, std::size_t{16} << 20, std::size_t{256} << 20);
  if (st != editor::ReadStatus::Ok) {
    std::fprintf(stderr, "read from worker failed (%d)\n", static_cast<int>(st));
    std::exit(1);
  }
  return {Json::parse(in.json), std::move(in.binary)};
}

Response call(Worker &w, const std::string &method, const Json &payload, const std::vector<std::uint8_t> &bin = {}) {
  send(w, method, payload, bin);
  return receive(w);
}

Json tx(std::uint64_t rev, Json ops) {
  return Json{{"schema_version", "1.0"},
              {"transaction_id", "tx-" + std::to_string(rev)},
              {"expected_revision", rev},
              {"origin", "human"},
              {"label", "Brush Tool"},
              {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
              {"operations", ops}};
}

int wait_exit(Worker &w) {
  int status = 0;
  waitpid(w.pid, &status, 0);
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

std::string temp_dir() {
  const char *tmp = std::getenv("TMPDIR");
  std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/editor-e2e-XXXXXX";
  std::vector<char> buf(pattern.begin(), pattern.end());
  buf.push_back('\0');
  if (!mkdtemp(buf.data())) {
    std::perror("mkdtemp");
    std::exit(1);
  }
  return std::string(buf.data());
}

void session(const std::string &worker_path) {
  std::string dir = temp_dir();
  Worker w = spawn_worker(worker_path, dir);

  Response hs = call(w, "session.handshake", {{"client", "e2e"}, {"protocol_versions", {"1.0"}}});
  expect(hs.json["ok"] == true && hs.json["result"]["protocol_version"] == "1.0", "handshake");
  expect(hs.json["request_id"] == "r1" && hs.json["trace_id"] == "t-e2e", "request_id/trace_id echoed");

  Response created =
      call(w, "document.create", {{"name", "E2E"}, {"width", 512}, {"height", 512}, {"background", "white"}});
  expect(created.json["ok"] == true, "document.create");
  std::string doc = created.json["result"]["document_id"];

  Response layer =
      call(w, "edit.commit",
           {{"document_id", doc}, {"transaction", tx(0, {{{"op", "layer.create"}, {"args", {{"name", "Ink"}}}}})}});
  expect(layer.json["ok"] == true && layer.json["result"]["revision"] == 1, "commit layer.create");
  std::string ink = layer.json["result"]["affected"]["created"][0];

  Json stroke{{"op", "stroke.apply"},
              {"target_id", ink},
              {"args",
               {{"tool", "brush"},
                {"color", {10, 20, 30}},
                {"size", 50},
                {"hardness", 0.8},
                {"opacity", 1},
                {"flow", 1},
                {"clip", nullptr},
                {"dabs", {100.0, 100.0, 140.5, 120.25}}}}};
  Response painted = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(1, {stroke})}});
  expect(painted.json["ok"] == true && painted.json["result"]["revision"] == 2, "commit stroke.apply");
  expect(painted.json["result"]["affected"]["rects"].size() == 1, "receipt carries one rect");
  expect(painted.json.contains("worker_ms"), "worker_ms present");

  Json rect{{"x", 90}, {"y", 90}, {"w", 20}, {"h", 20}};
  Response read = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", rect}});
  expect(read.json["ok"] == true && read.binary.size() == 20 * 20 * 4, "layer.read size");
  std::size_t center = (10 * 20 + 10) * 4;
  expect(read.binary.size() == 1600 && read.binary[center] == 10 && read.binary[center + 1] == 20 &&
             read.binary[center + 2] == 30 && read.binary[center + 3] == 255,
         "layer.read pixel under the dab");

  send(w, "edit.undo", {{"document_id", doc}, {"expected_revision", 2}});
  send(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", rect}});
  send(w, "document.export_png", {{"document_id", doc}});
  Response undo = receive(w);
  Response after = receive(w);
  Response png = receive(w);
  expect(undo.json["request_id"] == "r6" && after.json["request_id"] == "r7" && png.json["request_id"] == "r8",
         "pipelined responses in order");
  expect(undo.json["ok"] == true && undo.json["result"]["revision"] == 3, "edit.undo");
  bool all_zero = after.binary.size() == 1600;
  for (std::uint8_t b : after.binary) {
    all_zero = all_zero && b == 0;
  }
  expect(all_zero, "layer.read after undo is transparent");
  editor::Image image;
  std::string error;
  expect(png.json["ok"] == true && editor::decode_png(png.binary.data(), png.binary.size(), image, error) &&
             image.width == 512 && image.rgba[0] == 255,
         "export_png decodes");

  Json flood{{"op", "fill.flood"},
             {"target_id", ink},
             {"args",
              {{"x", 10},
               {"y", 10},
               {"color", {200, 40, 10, 255}},
               {"tolerance", 0},
               {"contiguous", true},
               {"sample", "layer"}}}};
  Response flooded = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(3, {flood})}});
  const Json &fr = flooded.json["result"]["affected"]["rects"];
  expect(flooded.json["ok"] == true && flooded.json["result"]["revision"] == 4 && fr.size() == 1 && fr[0]["w"] == 512 &&
             fr[0]["h"] == 512,
         "commit fill.flood covers the empty layer");
  Json gradient{{"op", "gradient.apply"},
                {"target_id", ink},
                {"args",
                 {{"kind", "linear"},
                  {"x0", 0.5},
                  {"y0", 0},
                  {"x1", 100.5},
                  {"y1", 0},
                  {"from", {0, 0, 0, 255}},
                  {"to", {255, 255, 255, 255}},
                  {"opacity", 1},
                  {"clip", {{"x", 0}, {"y", 0}, {"w", 200}, {"h", 10}}}}}};
  Response graded = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(4, {gradient})}});
  const Json &gr = graded.json["result"]["affected"]["rects"];
  expect(graded.json["ok"] == true && graded.json["result"]["revision"] == 5 && gr.size() == 1 && gr[0]["w"] == 200 &&
             gr[0]["h"] == 10,
         "commit gradient.apply");
  Response row = call(w, "layer.read",
                      {{"document_id", doc}, {"layer_id", ink}, {"rect", {{"x", 0}, {"y", 0}, {"w", 512}, {"h", 11}}}});
  auto at = [&](int x, int y, int c) {
    return static_cast<int>(row.binary[(static_cast<std::size_t>(y) * 512 + x) * 4 + c]);
  };
  expect(row.binary.size() == 512 * 11 * 4 && at(0, 0, 0) == 0 && at(50, 5, 0) == 128 && at(150, 9, 1) == 255 &&
             at(300, 5, 0) == 200 && at(300, 10, 1) == 40 && at(50, 10, 0) == 200,
         "layer.read shows flood and gradient pixels");

  Json canvas{{"op", "canvas.resize"},
              {"target_id", ""},
              {"args", {{"width", 640}, {"height", 600}, {"anchor", {0.5, 0.5}}, {"fill", {255, 255, 255, 255}}}}};
  Response grown = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(5, {canvas})}});
  const Json &cr = grown.json["result"]["affected"];
  expect(grown.json["ok"] == true && grown.json["result"]["snapshot"]["width"] == 640 &&
             grown.json["result"]["snapshot"]["height"] == 600 && cr["structure"] == true && cr["rects"].size() == 2 &&
             cr["rects"][0]["w"] == 640 && grown.json["result"]["snapshot"]["nodes"][1]["bounds"]["x"] == 64,
         "commit canvas.resize");
  Response moved =
      call(w, "layer.read",
           {{"document_id", doc}, {"layer_id", ink}, {"rect", {{"x", 0}, {"y", 0}, {"w", 640}, {"h", 600}}}});
  auto px640 = [&](int x, int y, int c) {
    return static_cast<int>(moved.binary[(static_cast<std::size_t>(y) * 640 + x) * 4 + c]);
  };
  expect(moved.binary.size() == 640 * 600 * 4 && px640(64 + 300, 44 + 5, 0) == 200 && px640(63, 300, 3) == 0 &&
             px640(64 + 50, 44 + 5, 0) == 128,
         "layer.read after canvas.resize");
  Json resize_op{
      {"op", "image.resize"}, {"target_id", ""}, {"args", {{"width", 320}, {"height", 300}, {"resample", "bilinear"}}}};
  Response shrunk = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(6, {resize_op})}});
  expect(shrunk.json["ok"] == true && shrunk.json["result"]["snapshot"]["width"] == 320 &&
             shrunk.json["result"]["affected"]["rects"][1]["h"] == 300,
         "commit image.resize");
  Response small = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}});
  expect(small.binary.size() == 320 * 300 * 4 && small.binary[(150 * 320 + 160) * 4] == 200 &&
             small.binary[(150 * 320 + 160) * 4 + 3] == 255 && small.binary[(150 * 320 + 5) * 4 + 3] == 0,
         "layer.read after image.resize");
  Response back = call(w, "edit.undo", {{"document_id", doc}, {"expected_revision", 7}});
  expect(back.json["ok"] == true && back.json["result"]["snapshot"]["width"] == 640, "undo image.resize restores size");
  Json transform{{"op", "layer.transform"},
                 {"target_id", ink},
                 {"args", {{"matrix", {0.5, 0, 0, 0.5, 0, 0}}, {"resample", "bilinear"}}}};
  Response turned = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(8, {transform})}});
  const Json &tr = turned.json["result"]["affected"]["rects"];
  const Json &tb = turned.json["result"]["snapshot"]["nodes"][1]["bounds"];
  expect(turned.json["ok"] == true && tr.size() == 1 && tr[0]["x"] == 32 && tr[0]["y"] == 22 && tr[0]["w"] == 544 &&
             tr[0]["h"] == 534 && tb["x"] == 32 && tb["w"] == 256 && tb["h"] == 256,
         "commit layer.transform");
  Response half =
      call(w, "layer.read",
           {{"document_id", doc}, {"layer_id", ink}, {"rect", {{"x", 160}, {"y", 150}, {"w", 1}, {"h", 1}}}});
  expect(half.binary.size() == 4 && half.binary[0] == 200 && half.binary[1] == 40 && half.binary[3] == 255,
         "layer.read after layer.transform");

  Json marquee{{"op", "selection.set"},
               {"target_id", ""},
               {"args",
                {{"mode", "replace"},
                 {"shape", {{"kind", "ellipse"}, {"x", 100}, {"y", 100}, {"w", 200}, {"h", 100}}},
                 {"antialias", true},
                 {"feather", 0}}}};
  Response selected = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(9, {marquee})}});
  const Json &ss = selected.json["result"]["snapshot"]["selection"];
  expect(selected.json["ok"] == true && selected.json["result"]["affected"]["selection"] == true &&
             ss["bounds"] == Json{{"x", 100}, {"y", 100}, {"w", 200}, {"h", 100}} && ss["generation"].is_number(),
         "commit selection.set ellipse");
  Response mask = call(w, "selection.read", {{"document_id", doc}});
  auto m = [&](int x, int y) {
    return static_cast<int>(mask.binary[static_cast<std::size_t>(y - 100) * 200 + static_cast<std::size_t>(x - 100)]);
  };
  expect(mask.json["ok"] == true && mask.json["result"]["format"] == "r8" && mask.json["result"]["stride"] == 200 &&
             mask.binary.size() == 200 * 100 && m(200, 150) == 255 && m(100, 100) == 0 && m(299, 199) == 0 &&
             m(100, 150) == 255 && std::any_of(mask.binary.begin(), mask.binary.end(), [](std::uint8_t v) {
               return v > 0 && v < 255;
             }),
         "selection.read returns the r8 mask");
  Json row150{{"x", 0}, {"y", 150}, {"w", 640}, {"h", 1}};
  Response row_before = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", row150}});
  Json green{{"op", "fill.apply"}, {"target_id", ink}, {"args", {{"color", {0, 255, 0, 255}}}}};
  Response greened = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(10, {green})}});
  const Json &gr2 = greened.json["result"]["affected"]["rects"];
  expect(greened.json["ok"] == true && gr2.size() == 1 && gr2[0]["x"] == 100 && gr2[0]["w"] == 200,
         "commit fill.apply inside the selection");
  Response row_after = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", row150}});
  bool outside_same = row_before.binary.size() == 640 * 4 && row_after.binary.size() == 640 * 4;
  for (int x = 0; x < 640 && outside_same; ++x) {
    if (x < 100 || x >= 300) {
      outside_same = std::equal(row_before.binary.begin() + x * 4, row_before.binary.begin() + x * 4 + 4,
                                row_after.binary.begin() + x * 4);
    }
  }
  expect(outside_same && row_after.binary[200 * 4] == 0 && row_after.binary[200 * 4 + 1] == 255 &&
             row_after.binary[200 * 4 + 3] == 255,
         "fill.apply masked: outside bit-identical, inside green");
  Response undone = call(w, "edit.undo", {{"document_id", doc}, {"expected_revision", 11}});
  expect(undone.json["ok"] == true && undone.json["result"]["affected"]["selection"] == false &&
             undone.json["result"]["snapshot"]["selection"]["bounds"] == ss["bounds"],
         "undo fill keeps the selection");
  Response deselected = call(w, "edit.undo", {{"document_id", doc}, {"expected_revision", 12}});
  Response gone = call(w, "selection.read", {{"document_id", doc}});
  expect(deselected.json["ok"] == true && deselected.json["result"]["affected"]["selection"] == true &&
             deselected.json["result"]["snapshot"]["selection"].is_null() && gone.binary.empty() &&
             gone.json["result"]["rect"]["w"] == 0 &&
             gone.json["result"]["generation"].get<std::uint64_t>() > ss["generation"].get<std::uint64_t>(),
         "undo selection.set removes the selection");

  Response row_plain = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", row150}});
  Json invert{{"op", "adjust.apply"}, {"target_id", ink}, {"args", {{"kind", "invert"}}}};
  Response adjusted = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(13, {invert})}});
  Json ink_bounds;
  for (const Json &node : adjusted.json["result"]["snapshot"]["nodes"]) {
    if (node["id"] == ink) {
      ink_bounds = node["bounds"];
    }
  }
  const Json &ar = adjusted.json["result"]["affected"]["rects"];
  expect(adjusted.json["ok"] == true && ar.size() == 1 && ar[0]["layer_id"] == ink && ar[0]["x"] == ink_bounds["x"] &&
             ar[0]["y"] == ink_bounds["y"] && ar[0]["w"] == ink_bounds["w"] && ar[0]["h"] == ink_bounds["h"],
         "commit adjust.apply invert (rect = layer bounds)");
  Response row_inverted = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", row150}});
  bool inverted_ok = row_plain.binary.size() == 640 * 4 && row_inverted.binary.size() == 640 * 4;
  int opaque = 0;
  for (std::size_t i = 0; i < 640 * 4 && inverted_ok; i += 4) {
    const std::uint8_t *a = row_plain.binary.data() + i;
    const std::uint8_t *b = row_inverted.binary.data() + i;
    if (a[3] == 0) {
      inverted_ok = std::equal(a, a + 4, b);
    } else {
      ++opaque;
      inverted_ok = b[0] == 255 - a[0] && b[1] == 255 - a[1] && b[2] == 255 - a[2] && b[3] == a[3];
    }
  }
  expect(inverted_ok && opaque > 0, "adjust.apply inverts colour, keeps alpha and transparent pixels");
  Response unadjusted = call(w, "edit.undo", {{"document_id", doc}, {"expected_revision", 14}});
  Response row_back = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", row150}});
  expect(unadjusted.json["ok"] == true && row_back.binary == row_plain.binary, "undo adjust.apply is bit-identical");

  Json left{{"op", "selection.set"},
            {"target_id", ""},
            {"args", {{"mode", "replace"}, {"shape", {{"kind", "rect"}, {"x", 0}, {"y", 0}, {"w", 320}, {"h", 600}}}}}};
  Json add_mask{{"op", "mask.add"}, {"target_id", ink}, {"args", {{"from", "selection"}}}};
  Response masked = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(15, {left, add_mask})}});
  Json ink_mask;
  for (const Json &node : masked.json["result"]["snapshot"]["nodes"]) {
    if (node["id"] == ink) {
      ink_mask = node["mask"];
    }
  }
  const Json &mrects = masked.json["result"]["affected"]["rects"];
  expect(masked.json["ok"] == true && ink_mask.is_object() && ink_mask["default"] == 0 && ink_mask["enabled"] == true &&
             mrects.size() == 1 && mrects[0]["channel"] == "mask" && mrects[0]["w"] == 640,
         "commit selection.set + mask.add from selection");
  Json strip{{"x", 300}, {"y", 150}, {"w", 40}, {"h", 1}};
  Response mread = call(w, "mask.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", strip}});
  expect(mread.json["ok"] == true && mread.json["result"]["format"] == "r8" && mread.binary.size() == 40 &&
             mread.binary[19] == 255 && mread.binary[20] == 0 &&
             mread.json["result"]["generation"] == ink_mask["generation"],
         "mask.read returns the selection-shaped mask incl. default");
  Json probe{{"x", 400}, {"y", 150}, {"w", 1}, {"h", 1}};
  Response hidden = call(w, "composite.read", {{"document_id", doc}, {"rect", probe}});
  expect(hidden.binary.size() == 4 && hidden.binary[0] == 255 && hidden.binary[1] == 255 && hidden.binary[2] == 255,
         "composite.read hides the layer where the mask is 0");
  Json shove{{"op", "pixels.move"}, {"target_id", ink}, {"args", {{"dx", 10}, {"dy", 0}}}};
  Response shoved = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(16, {shove})}});
  expect(shoved.json["ok"] == true && shoved.json["result"]["affected"]["selection"] == true &&
             shoved.json["result"]["snapshot"]["selection"]["bounds"]["x"] == 10 &&
             shoved.json["result"]["snapshot"]["selection"]["bounds"]["w"] == 320,
         "commit pixels.move moves the selection");
  Json mask_dab{{"op", "stroke.apply"},
                {"target_id", ink},
                {"args",
                 {{"tool", "brush"},
                  {"color", {0, 0, 0}},
                  {"size", 20},
                  {"hardness", 1},
                  {"dabs", {100.5, 150.5}},
                  {"channel", "mask"}}}};
  Response dabbed = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(17, {mask_dab})}});
  const Json &dr = dabbed.json["result"]["affected"]["rects"];
  Json dot{{"x", 100}, {"y", 150}, {"w", 1}, {"h", 1}};
  Response dab_read = call(w, "mask.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", dot}});
  expect(dabbed.json["ok"] == true && dr.size() == 1 && dr[0]["channel"] == "mask" && dab_read.binary.size() == 1 &&
             dab_read.binary[0] == 0,
         "stroke.apply on the mask");
  Response mask_undo = call(w, "edit.undo", {{"document_id", doc}, {"expected_revision", 18}});
  Response undo_read = call(w, "mask.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", dot}});
  expect(mask_undo.json["ok"] == true && undo_read.binary.size() == 1 && undo_read.binary[0] == 255,
         "undo restores the mask");
  Json keep{{"x", 5}, {"y", 2}, {"w", 300}, {"h", 100}};
  Response pre = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", keep}});
  Response pre_mask = call(w, "mask.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", keep}});
  Json poster{{"op", "adjust.apply"}, {"target_id", ink}, {"args", {{"kind", "posterize"}, {"levels", 255}}}};
  Json bright{{"op", "adjust.apply"},
              {"target_id", ink},
              {"args", {{"kind", "brightness_contrast"}, {"brightness", 0}, {"contrast", 0}, {"channel", "mask"}}}};
  Response tuned = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(19, {poster, bright})}});
  Response mid = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", keep}});
  Response mid_mask = call(w, "mask.read", {{"document_id", doc}, {"layer_id", ink}, {"rect", keep}});
  expect(tuned.json["ok"] == true && mid_mask.binary.size() == pre_mask.binary.size() &&
             std::equal(mid_mask.binary.begin(), mid_mask.binary.end(), pre_mask.binary.begin()) &&
             mid.binary.size() == pre.binary.size(),
         "commit adjust.apply posterize + brightness_contrast on the mask");
  Json crop{{"op", "canvas.crop"}, {"target_id", ""}, {"args", keep}};
  Response cropped = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(20, {crop})}});
  const Json &cs = cropped.json["result"]["snapshot"];
  Response post = call(w, "layer.read", {{"document_id", doc}, {"layer_id", ink}});
  Response post_mask = call(w, "mask.read", {{"document_id", doc}, {"layer_id", ink}});
  expect(cropped.json["ok"] == true && cs["width"] == 300 && cs["height"] == 100 &&
             cropped.json["result"]["affected"]["structure"] == true && cs["selection"]["bounds"]["x"] == 5 &&
             cs["selection"]["bounds"]["w"] == 295 && post.binary.size() == mid.binary.size() &&
             std::equal(post.binary.begin(), post.binary.end(), mid.binary.begin()) &&
             post_mask.binary.size() == mid_mask.binary.size() &&
             std::equal(post_mask.binary.begin(), post_mask.binary.end(), mid_mask.binary.begin()),
         "commit canvas.crop keeps pixels, mask and selection bit-identical");
  Json type_attr{{"content", "Dopame"}, {"font", "Inter"}, {"size", 32},       {"color", {200, 10, 10}},
                 {"x", 40},             {"y", 60},         {"align", "left"}, {"leading", 38.4},
                 {"antialias", true}};
  std::vector<std::uint8_t> glyph_px(static_cast<std::size_t>(6) * 4 * 4, 0);
  for (std::size_t i = 0; i < glyph_px.size(); i += 4) {
    glyph_px[i] = 200;
    glyph_px[i + 1] = 10;
    glyph_px[i + 2] = 10;
    glyph_px[i + 3] = static_cast<std::uint8_t>(i % 8 ? 255 : 128);
  }
  Json type_op{{"op", "text.create"},
               {"target_id", ""},
               {"args",
                {{"name", "Dopame"},
                 {"text", type_attr},
                 {"rect", {{"x", 40}, {"y", 50}, {"w", 6}, {"h", 4}}},
                 {"binary_index", 0}}}};
  Response typed = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(21, {type_op})}}, glyph_px);
  std::string type_id = typed.json["result"]["affected"]["created"][0];
  Json type_rect{{"x", 40}, {"y", 50}, {"w", 6}, {"h", 4}};
  Response type_px = call(w, "layer.read", {{"document_id", doc}, {"layer_id", type_id}, {"rect", type_rect}});
  const Json &type_node = typed.json["result"]["snapshot"]["nodes"].back();
  expect(typed.json["ok"] == true && type_node["kind"] == "text" && type_node["text"] == type_attr &&
             type_px.binary == glyph_px,
         "commit text.create places the page-rendered pixels");
  Json refused_op{{"op", "pixels.clear"}, {"target_id", type_id}, {"args", Json::object()}};
  Response refused = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(22, {refused_op})}});
  std::string refused_msg = refused.json["error"].value("message", "");
  expect(refused.json["ok"] == false && refused.json["error"]["code"] == "INVALID_ARGUMENT" &&
             refused_msg.find("rasterize the type layer first") != std::string::npos,
         "pixel ops on a text layer are refused");
  Json raster_op{{"op", "layer.rasterize"}, {"target_id", type_id}, {"args", Json::object()}};
  Response rasterized = call(w, "edit.commit", {{"document_id", doc}, {"transaction", tx(22, {raster_op})}});
  expect(rasterized.json["ok"] == true && rasterized.json["result"]["snapshot"]["nodes"].back()["kind"] == "raster",
         "commit layer.rasterize");
  Response unraster = call(w, "edit.undo", {{"document_id", doc}, {"expected_revision", 23}});
  expect(unraster.json["ok"] == true && unraster.json["result"]["snapshot"]["nodes"].back()["kind"] == "text",
         "undo layer.rasterize restores the text layer");

  close(w.to_worker);
  editor::InFrame tail;
  editor::ReadStatus st = editor::read_frame(w.from_worker, tail, 1 << 20, 1 << 20);
  expect(st == editor::ReadStatus::Eof, "stdout reaches EOF after stdin EOF");
  close(w.from_worker);
  expect(wait_exit(w) == 0, "worker exits with code 0");

  std::ifstream journal(dir + "/journal/" + doc + ".wal");
  int lines = 0;
  bool parsed = true;
  std::string line;
  while (std::getline(journal, line)) {
    ++lines;
    parsed = parsed && Json::parse(line, nullptr, false).is_object();
  }
  expect(lines == 25 && parsed, "journal holds create + 17 commits + 7 undos");
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

void bad_magic(const std::string &worker_path) {
  std::string dir = temp_dir();
  Worker w = spawn_worker(worker_path, dir);
  const char garbage[] = "GET / HTTP/1.1\r\n\r\n";
  ssize_t n = write(w.to_worker, garbage, sizeof(garbage) - 1);
  (void)n;
  editor::InFrame in;
  editor::ReadStatus st = editor::read_frame(w.from_worker, in, 1 << 20, 1 << 20);
  expect(st == editor::ReadStatus::Ok && Json::parse(in.json)["error"]["code"] == "INVALID_ARGUMENT",
         "bad magic answered with an error frame");
  close(w.to_worker);
  close(w.from_worker);
  expect(wait_exit(w) == 2, "bad magic exits with code 2");
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

}

int main(int argc, char **argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: editor_e2e <path-to-editor-worker>\n");
    return 2;
  }
  session(argv[1]);
  bad_magic(argv[1]);
  std::fprintf(stderr, "%d failures\n", g_failures);
  return g_failures == 0 ? 0 : 1;
}
