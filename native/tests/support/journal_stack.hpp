#pragma once

#include "service_env.hpp"

#include <string>

namespace test_support {

struct JournalStack {
  editor::ThreadPool pool{2};
  editor::Journal journal;
  editor::AssetStore assets;
  editor::Kernel kernel;
  editor::Service service;
  int counter = 0;

  explicit JournalStack(const std::string &dir) : journal(dir), assets(dir), kernel(pool, journal, assets), service(kernel) {}
  ~JournalStack() { journal.close_all(); }
  JournalStack(const JournalStack &) = delete;
  JournalStack &operator=(const JournalStack &) = delete;

  service_env::Call call(const std::string &method, const editor::Json &payload, const std::string &key = "") {
    editor::Json req{{"protocol_version", "1.0"},
                     {"request_id", "k" + std::to_string(++counter)},
                     {"method", method},
                     {"payload", payload}};
    if (!key.empty()) {
      req["idempotency_key"] = key;
    }
    editor::InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    editor::OutFrame out = service.handle(in);
    service_env::Call c;
    c.response = editor::Json::parse(out.json);
    c.binary = out.binary;
    return c;
  }

  service_env::Call commit(const std::string &doc, std::uint64_t rev, editor::Json ops, const std::string &tx) {
    editor::Json t{{"schema_version", "1.0"},
                   {"transaction_id", tx},
                   {"document_id", doc},
                   {"expected_revision", rev},
                   {"origin", "human"},
                   {"label", "test"},
                   {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
                   {"operations", std::move(ops)}};
    return call("edit.commit", {{"document_id", doc}, {"transaction", t}}, tx);
  }
};

}
