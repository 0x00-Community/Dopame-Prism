#pragma once

#include "harness.hpp"
#include "worker_process.hpp"

#include "editor/assets/store/asset_store.hpp"
#include "editor/assets/store/journal.hpp"
#include "editor/base/hex.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/kernel/kernel.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/worker/service.hpp"

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

namespace service_env {

using namespace editor;

struct Call {
  Json response;
  Blob binary;
  bool ok() const { return response.value("ok", false); }
  const Json &result() const { return response["result"]; }
  std::string code() const { return response.contains("error") ? response["error"]["code"].get<std::string>() : ""; }
};

struct Env {
  explicit Env(unsigned threads = 4) : pool{threads} {}

  ThreadPool pool;
  test_support::TempDir temp{"editor-test"};
  std::string dir = temp.path();
  Journal journal{dir};
  AssetStore assets{dir};
  Kernel kernel{pool, journal, assets};
  Service service{kernel};
  int counter = 0;

  ~Env() { journal.close_all(); }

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

  std::string upload(const std::vector<std::uint8_t> &bytes) {
    Call b = call("asset.begin", {{"name", "in.bin"}, {"size", bytes.size()}, {"chunk_bytes", kMinChunkBytes}});
    if (!b.ok()) {
      return "";
    }
    const std::string id = b.result()["asset_id"];
    for (std::size_t at = 0; at < bytes.size(); at += kMinChunkBytes) {
      const std::size_t end = std::min(bytes.size(), at + kMinChunkBytes);
      const std::vector<std::uint8_t> part(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                                           bytes.begin() + static_cast<std::ptrdiff_t>(end));
      call("asset.chunk", {{"asset_id", id}, {"offset", at}, {"sha256", to_hex(sha256(part.data(), part.size()))}},
           part);
    }
    call("asset.commit", {{"asset_id", id}});
    return id;
  }

  std::vector<std::uint8_t> download(const Json &exported) {
    std::vector<std::uint8_t> file;
    const std::size_t size = exported["size"];
    for (std::size_t at = 0; at < size; at += std::size_t{1} << 20) {
      Call r = call("asset.read", {{"asset_id", exported["asset_id"]}, {"offset", at}, {"length", std::size_t{1} << 20}});
      if (!r.ok()) {
        break;
      }
      file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
    }
    return file;
  }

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
