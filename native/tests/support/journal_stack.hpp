#pragma once

#include "durable_ledger.hpp"
#include "service_env.hpp"
#include "wal_lines.hpp"

#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace test_support {

inline std::vector<std::string> wal_chain(const editor::Journal &journal, const std::string &id) {
  std::vector<std::string> out{journal.path_for(id)};
  while (out.size() < 64) {
    std::string next;
    for (const editor::Json &r : wal_json(out.back())) {
      if (r.is_object() && r.contains("segment") && r["segment"].contains("next")) {
        next = r["segment"]["next"].get<std::string>();
      }
    }
    if (next.empty()) {
      break;
    }
    out.push_back(journal.segment_path(next));
  }
  return out;
}

struct JournalStack {
  editor::ThreadPool pool{2};
  editor::Journal journal;
  editor::AssetStore assets;
  editor::Kernel kernel;
  editor::Service service;
  int counter = 0;

  explicit JournalStack(const std::string &dir) : journal(dir), assets(dir), kernel(pool, journal, assets), service(kernel) {}
  ~JournalStack() { journal.close_all(); }

  void settle(const std::string &doc) { kernel.persistence().settle(kernel.documents().find(doc)); }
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

struct PowerCut {
  explicit PowerCut(const std::string &root) : ledger(root, store.path()) { install_ledger(&ledger); }
  ~PowerCut() { install_ledger(nullptr); }
  PowerCut(const PowerCut &) = delete;
  PowerCut &operator=(const PowerCut &) = delete;

  const std::string &survivor() {
    survivors.push_back(std::make_unique<TempDir>("editor-cut"));
    ledger.materialise(survivors.back()->path());
    return survivors.back()->path();
  }

  TempDir store{"editor-ledger"};
  DurableLedger ledger;
  std::vector<std::unique_ptr<TempDir>> survivors;
};

}
