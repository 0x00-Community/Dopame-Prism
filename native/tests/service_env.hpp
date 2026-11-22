#pragma once

#include "harness.hpp"

#include "editor/journal.hpp"
#include "editor/kernel.hpp"
#include "editor/service.hpp"
#include "editor/thread_pool.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace service_env {

using namespace editor;

inline std::string make_temp_dir() {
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
  AssetStore assets{dir};
  Kernel kernel{pool, journal, assets};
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

  Call validate(const std::string &doc, std::uint64_t rev, Json ops, const std::vector<std::uint8_t> &bin = {}) {
    Json tx{{"schema_version", "1.0"},
            {"transaction_id", "tx-validate-" + std::to_string(counter + 1)},
            {"document_id", doc},
            {"expected_revision", rev},
            {"origin", "human"},
            {"label", "test"},
            {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
            {"operations", ops}};
    return call("edit.validate", {{"document_id", doc}, {"transaction", tx}}, bin);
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

}
