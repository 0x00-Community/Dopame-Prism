#pragma once

#include "durable_ledger.hpp"
#include "service_env.hpp"
#include "wal_lines.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace test_support {

inline std::vector<std::string> wal_chain(const editor::Journal &journal, const std::string &id) {
  return journal_for(journal.directory(), id).logs;
}

// Rewrites the journal of `doc` in the layout of M455 and earlier: <doc>.wal, linked <doc>-<rev>-<n>.seg files
// and one <doc>.pack. A new file starts after each record index in `splits`; with `embed`, the link of the first
// split rides in the first record (an old checkpoint) instead of a separate segment record.
inline std::vector<std::string> make_legacy(const std::string &dir, const std::string &doc,
                                            const std::vector<std::size_t> &splits = {}, bool embed = false) {
  const JournalFiles f = journal_for(dir, doc);
  std::vector<std::string> lines;
  for (const std::string &log : f.logs) {
    for (const std::string &line : wal_lines(log)) {
      if (line.find("\"kind\":\"header\"") == std::string::npos) {
        lines.push_back(line);
      }
    }
  }
  std::string pack;
  for (const std::string &p : f.packs) {
    pack += file_text(p);
  }
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(dir, ec)) {
    const std::string name = e.path().filename().string();
    if (name.compare(0, f.uuid.size(), f.uuid) == 0) {
      std::filesystem::remove(e.path(), ec);
    }
  }
  std::vector<std::string> files{doc + ".wal"};
  std::vector<std::string> bodies(1);
  std::size_t next_split = 0;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    editor::Json rec = editor::Json::parse(lines[i]);
    const bool split = next_split < splits.size() && splits[next_split] == i && i + 1 < lines.size();
    std::string seg;
    if (split) {
      const std::uint64_t rev = rec["revision"].get<std::uint64_t>();
      seg = doc + "-" + std::to_string(rev) + "-" + std::to_string(next_split + 1);
    }
    if (split && embed && next_split == 0) {
      rec["segment"] = editor::Json{{"next", seg}, {"packs", editor::Json::array()}};
    }
    bodies.back() += editor::frame_wal_record(rec.dump());
    if (split) {
      if (!(embed && next_split == 0)) {
        const editor::Json link{{"kind", "segment"},          {"document_id", doc},
                                {"journal_id", "j-" + rec["revision"].dump()}, {"revision", rec["revision"]},
                                {"time_ms", 1},               {"segment", {{"next", seg}}}};
        bodies.back() += editor::frame_wal_record(link.dump());
      }
      files.push_back(seg + ".seg");
      bodies.emplace_back();
      ++next_split;
    }
  }
  for (std::size_t i = 0; i < files.size(); ++i) {
    std::ofstream(dir + "/" + files[i], std::ios::binary | std::ios::trunc) << bodies[i];
  }
  std::ofstream(dir + "/" + doc + ".pack", std::ios::binary | std::ios::trunc) << pack;
  return files;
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
