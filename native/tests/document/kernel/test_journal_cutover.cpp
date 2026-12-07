#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace editor;
using service_env::Call;
using test_support::ArmedFault;
using test_support::FaultMode;
using test_support::JournalStack;
using test_support::PowerCut;

namespace {

Json create_payload() { return {{"name", "Cutover"}, {"width", 160}, {"height", 120}, {"background", "white"}}; }

Json fill(const std::string &layer, int x, std::uint8_t r) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {r, 90, 200, 255}}, {"rect", {{"x", x}, {"y", 20}, {"w", 60}, {"h", 50}}}}}}});
}

struct Base {
  std::string doc;
  std::string layer;
  std::uint64_t revision = 0;
};

void need(bool ok, const std::string &what) {
  if (!ok) {
    throw std::runtime_error(what);
  }
}

Base prepare(JournalStack &s, const std::string &tag = "") {
  Base b;
  Call created = s.call("document.create", create_payload());
  need(created.ok(), "create failed: " + created.response.dump());
  b.doc = created.result()["document_id"];
  Call layer = s.commit(b.doc, 0, Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}), "cx-layer" + tag);
  need(layer.ok(), "layer failed");
  b.layer = s.call("document.snapshot", {{"document_id", b.doc}}).result()["nodes"][1]["id"];
  need(s.commit(b.doc, 1, fill(b.layer, 10, 200), "cx-base" + tag).ok(), "paint failed");
  b.revision = 2;
  return b;
}

std::string tiles(JournalStack &s, const std::string &doc) {
  Json snap = s.call("document.snapshot", {{"document_id", doc}}).result();
  std::string all;
  for (const Json &n : snap["nodes"]) {
    Call l = s.call("layer.read", {{"document_id", doc}, {"layer_id", n["id"]}});
    all += "|" + to_hex(sha256(l.binary.bytes(), l.binary.size));
  }
  return all;
}

Json journals(JournalStack &s) { return s.call("journal.list", Json::object()).result(); }

const Json *listed(const Json &list, const std::string &id) {
  for (const Json &j : list["journals"]) {
    if (j["journal_id"] == id) {
      return &j;
    }
  }
  return nullptr;
}

std::set<std::string> kept_names(const Json &list) {
  std::set<std::string> out;
  for (const Json &k : list["health"]["kept_files"]) {
    out.insert(k["name"].get<std::string>());
  }
  return out;
}

std::string journal_dir(const std::string &dir) { return dir + "/journal"; }

bool exists(const std::string &path) { return std::filesystem::exists(path); }

int run_child(const std::function<void()> &body) {
  std::fflush(nullptr);
  const pid_t pid = ::fork();
  if (pid == 0) {
    int code = 3;
    try {
      body();
      code = 0;
    } catch (...) {
      code = 4;
    }
    _exit(code);
  }
  int status = 0;
  if (pid < 0 || ::waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) {
    return -1;
  }
  return WEXITSTATUS(status);
}

bool killed(int exit, const std::string &what, const char *file, int line) {
  if (exit != test_support::kKilledExit) {
    testing::report(file, line, what + ": the kill point was not reached (child exit " + std::to_string(exit) + ")");
    return false;
  }
  return true;
}

std::size_t request_lines(const std::string &dir) { return test_support::wal_lines(journal_dir(dir) + "/requests.log").size(); }

// Fills the request log with rejected receipts until it holds `total` lines; the last one has key "cx-last".
void pad_requests(const std::string &dir, std::size_t total) {
  const std::size_t have = request_lines(dir);
  need(have < total, "the request log is already longer than asked");
  std::ofstream out(journal_dir(dir) + "/requests.log", std::ios::binary | std::ios::app);
  for (std::size_t i = have; i < total; ++i) {
    const bool last = i + 1 == total;
    const Json line{{"idempotency_key", last ? std::string("cx-last") : "cx-pad-" + std::to_string(i)},
                    {"method", "edit.commit"},
                    {"payload_sha256", std::string(64, 'a')},
                    {"outcome", "rejected"},
                    {"revision", 0},
                    {"time_ms", 1},
                    {"error_code", "REVISION_CONFLICT"},
                    {"key_epoch", 1}};
    out << frame_wal_record(line.dump());
  }
}

std::string rejected_status(JournalStack &s, const std::string &key) {
  return s.call("request.status", {{"idempotency_key", key}}).result().value("status", "");
}

}

TEST(cutover_a_cold_recover_alias_survives_a_checkpoint_and_a_restart) {
  test_support::TempDir temp("editor-cutover-alias");
  Base b;
  {
    JournalStack s(temp.path());
    b = prepare(s);
  }
  std::string to;
  std::string painted;
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", b.doc}});
    REQUIRE(rec.ok());
    to = rec.result()["document_id"];
    REQUIRE(to != b.doc);
    s.kernel.persistence().set_compaction(1, 0.0);
    REQUIRE(s.commit(to, 2, fill(b.layer, 80, 40), "cx-after").ok());
    s.settle(to);
    REQUIRE(s.commit(to, 3, fill(b.layer, 90, 50), "cx-after-2").ok());
    s.settle(to);
    const std::vector<Json> records = test_support::journal_records(s.journal.directory(), to);
    REQUIRE(!records.empty());
    CHECK_EQ(records.front().value("kind", ""), std::string("checkpoint"));
    bool recover_left = false;
    for (const Json &r : records) {
      recover_left = recover_left || r.value("kind", "") == "recover";
    }
    CHECK(!recover_left);
    painted = tiles(s, to);
  }
  const std::string dir = journal_dir(temp.path());
  const std::size_t records = test_support::journal_records(dir, to).size();
  for (int round = 0; round < 2; ++round) {
    JournalStack s(temp.path());
    const Json list = journals(s);
    REQUIRE(list["journals"].size() == 1);
    CHECK_EQ(list["journals"][0].value("journal_id", ""), to);
    Call again = s.call("document.recover", {{"journal_id", b.doc}});
    REQUIRE(again.ok());
    CHECK_EQ(again.result()["document_id"].get<std::string>(), to);
    CHECK(again.result()["recovery"].value("attached", false));
    CHECK_EQ(again.result()["revision"].get<std::uint64_t>(), std::uint64_t{4});
    CHECK(tiles(s, to) == painted);
    Call retried = s.commit(to, 1, fill(b.layer, 10, 200), "cx-base");
    CHECK(retried.ok() && retried.response.value("replayed", false));
  }
  CHECK_EQ(test_support::journal_records(dir, to).size(), records);
}

TEST(cutover_a_retried_commit_must_name_the_same_document_inside_the_transaction) {
  test_support::TempDir temp("editor-cutover-nested");
  JournalStack s(temp.path());
  Base a = prepare(s, "-a");
  Base other = prepare(s, "-b");
  REQUIRE(s.commit(a.doc, 2, fill(a.layer, 70, 9), "cx-nested").ok());
  Json t{{"schema_version", "1.0"},
         {"transaction_id", "cx-nested"},
         {"document_id", other.doc},
         {"expected_revision", 2},
         {"origin", "human"},
         {"label", "test"},
         {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
         {"operations", fill(a.layer, 70, 9)}};
  Call crossed = s.call("edit.commit", {{"document_id", a.doc}, {"transaction", t}}, "cx-nested");
  CHECK_EQ(crossed.code(), std::string("IDEMPOTENCY_CONFLICT"));
  t["document_id"] = a.doc;
  Call same = s.call("edit.commit", {{"document_id", a.doc}, {"transaction", t}}, "cx-nested");
  CHECK(same.ok() && same.response.value("replayed", false));
  CHECK_EQ(s.call("document.snapshot", {{"document_id", other.doc}}).result()["revision"].get<std::uint64_t>(), std::uint64_t{2});
}

TEST(cutover_cleanup_removes_only_listed_kept_files_and_they_stay_gone) {
  test_support::TempDir temp("editor-cutover-cleanup");
  Base b;
  {
    JournalStack s(temp.path());
    b = prepare(s);
  }
  const std::string dir = journal_dir(temp.path());
  const test_support::JournalFiles live = test_support::journal_for(dir, b.doc);
  REQUIRE(!live.logs.empty());
  const std::string stray = "0123456789abcdef0123456789abcdef.4.0badf00d.jlog";
  std::ofstream(dir + "/" + stray, std::ios::binary) << "not a journal";
  std::ofstream(dir + "/D1.wal.cut-1", std::ios::binary) << "cut copy";
  std::ofstream(dir + "/leftover.tmp", std::ios::binary) << "temporary";
  const std::set<std::string> planted{stray, "D1.wal.cut-1", "leftover.tmp"};
  {
    JournalStack s(temp.path());
    const Json list = journals(s);
    CHECK(kept_names(list) == planted);
    std::set<std::string> reasons;
    for (const Json &k : list["health"]["kept_files"]) {
      reasons.insert(k.value("reason", ""));
      CHECK(k["bytes"].get<std::uint64_t>() > 0);
    }
    CHECK((reasons == std::set<std::string>{"unreferenced", "cut copy", "temporary"}));
    const std::string own = std::filesystem::path(live.logs.front()).filename().string();
    Json files = Json::array({stray, "D1.wal.cut-1", "leftover.tmp", own, "requests.log", "../outside"});
    Call done = s.call("journal.cleanup", {{"files", files}});
    REQUIRE(done.ok());
    CHECK_EQ(done.result()["removed"].size(), std::size_t{3});
    CHECK_EQ(done.result()["removed_bytes"].get<std::uint64_t>(), std::uint64_t{13 + 8 + 9});
    CHECK_EQ(done.result()["refused"].size(), std::size_t{3});
    CHECK(done.result()["failed"].empty());
    CHECK(exists(live.logs.front()));
    CHECK(exists(dir + "/requests.log"));
    CHECK(kept_names(journals(s)).empty());
    CHECK_EQ(s.call("journal.cleanup", {{"files", "x"}}).code(), std::string("INVALID_ARGUMENT"));
  }
  for (const std::string &name : planted) {
    CHECK(!exists(dir + "/" + name));
  }
  JournalStack s(temp.path());
  const Json list = journals(s);
  CHECK(kept_names(list).empty());
  CHECK_EQ(list["health"].value("status", ""), std::string("ok"));
  REQUIRE(listed(list, b.doc) != nullptr);
  CHECK(s.call("document.recover", {{"journal_id", b.doc}}).ok());
}

TEST(cutover_cleanup_of_quarantined_files_keeps_the_recovered_document) {
  test_support::TempDir temp("editor-cutover-quarantine");
  Base b;
  {
    JournalStack s(temp.path());
    b = prepare(s);
    REQUIRE(s.commit(b.doc, 2, fill(b.layer, 60, 140), "cx-first").ok());
  }
  const std::string dir = journal_dir(temp.path());
  const std::string log = test_support::tail_log(dir, b.doc);
  {
    std::fstream f(log, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(-20, std::ios::end);
    f.put('#');
  }
  std::string to;
  {
    JournalStack s(temp.path());
    Call refused = s.call("document.recover", {{"journal_id", b.doc}});
    CHECK_EQ(refused.code(), std::string("INTERRUPTED"));
    CHECK(refused.response.dump().find("Later edits may still exist") != std::string::npos);
    Call rec = s.call("document.recover", {{"journal_id", b.doc}, {"truncate_corrupt", true}});
    REQUIRE(rec.ok());
    to = rec.result()["document_id"];
    CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), std::uint64_t{2});
    CHECK(exists(log));
    REQUIRE(s.commit(to, 2, fill(b.layer, 100, 10), "cx-after").ok());
    const std::string name = std::filesystem::path(log).filename().string();
    CHECK(kept_names(journals(s)).count(name) == 0);
    s.kernel.persistence().set_compaction(1, 0.0);
    REQUIRE(s.commit(to, 3, fill(b.layer, 110, 20), "cx-after-2").ok());
    s.settle(to);
    const Json list = journals(s);
    REQUIRE(kept_names(list).count(name) == 1);
    Call done = s.call("journal.cleanup", {{"files", Json::array({name})}});
    REQUIRE(done.ok());
    CHECK_EQ(done.result()["removed"].size(), std::size_t{1});
    CHECK_EQ(done.result()["removed"][0].value("reason", ""), std::string("quarantined"));
    REQUIRE(s.commit(to, 4, fill(b.layer, 120, 30), "cx-after-3").ok());
  }
  CHECK(!exists(log));
  JournalStack s(temp.path());
  const Json list = journals(s);
  const Json *entry = listed(list, to);
  REQUIRE(entry != nullptr);
  CHECK(!entry->contains("damaged"));
  CHECK_EQ((*entry)["revision"].get<std::uint64_t>(), std::uint64_t{5});
  CHECK(kept_names(list).empty());
}

TEST(cutover_the_request_log_is_compacted_only_past_8192_lines) {
  for (const std::size_t total : {std::size_t{4096}, std::size_t{8192}, std::size_t{8193}}) {
    test_support::TempDir temp("editor-cutover-requests");
    Base b;
    {
      JournalStack s(temp.path());
      b = prepare(s);
      CHECK_EQ(s.commit(b.doc, 1, fill(b.layer, 30, 9), "cx-stale").code(), std::string("REVISION_CONFLICT"));
    }
    pad_requests(temp.path(), total);
    REQUIRE(request_lines(temp.path()) == total);
    {
      JournalStack s(temp.path());
      CHECK_EQ(rejected_status(s, "cx-last"), std::string("rejected"));
      CHECK_EQ(rejected_status(s, "cx-pad-" + std::to_string(total - 2)), std::string("rejected"));
      const std::size_t now = request_lines(temp.path());
      if (total > 8192) {
        CHECK(now <= 4096 + 2);
        CHECK(now >= 4096);
      } else {
        CHECK_EQ(now, total);
      }
      CHECK(listed(journals(s), b.doc) != nullptr);
      CHECK_EQ(journals(s)["health"].value("request_log", ""), std::string("ok"));
    }
    JournalStack s(temp.path());
    CHECK_EQ(rejected_status(s, "cx-last"), std::string("rejected"));
    CHECK(listed(journals(s), b.doc) != nullptr);
    CHECK(kept_names(journals(s)).empty());
  }
}

TEST(cutover_a_kill_while_compacting_the_request_log_keeps_every_receipt) {
  for (const char *point : {"requests.temp", "requests.renamed"}) {
    test_support::TempDir temp("editor-cutover-requests-kill");
    Base b;
    {
      JournalStack s(temp.path());
      b = prepare(s);
    }
    pad_requests(temp.path(), 8193);
    PowerCut cut(temp.path());
    const int exit = run_child([&] {
      test_support::arm_fault(point, 1, FaultMode::Exit);
      JournalStack s(temp.path());
    });
    if (!killed(exit, point, __FILE__, __LINE__)) {
      continue;
    }
    const std::string after = cut.survivor();
    {
      JournalStack t(after);
      CHECK_EQ(rejected_status(t, "cx-last"), std::string("rejected"));
      CHECK(listed(journals(t), b.doc) != nullptr);
      CHECK(request_lines(after) <= 4096 + 2);
    }
    JournalStack t(after);
    CHECK_EQ(rejected_status(t, "cx-last"), std::string("rejected"));
    const Json list = journals(t);
    for (const Json &k : list["health"]["kept_files"]) {
      CHECK_EQ(k.value("reason", ""), std::string("temporary"));
    }
  }
  test_support::TempDir temp("editor-cutover-requests-fail");
  {
    JournalStack s(temp.path());
    (void)prepare(s);
  }
  pad_requests(temp.path(), 8193);
  {
    ArmedFault fail("requests.rename", 1, FaultMode::Fail);
    JournalStack s(temp.path());
    CHECK_EQ(test_support::fault_hits("requests.rename"), 1);
    CHECK_EQ(request_lines(temp.path()), std::size_t{8193});
    CHECK_EQ(rejected_status(s, "cx-last"), std::string("rejected"));
    CHECK(kept_names(journals(s)).empty());
    Base more = prepare(s, "-more");
    CHECK(!more.doc.empty());
  }
  JournalStack s(temp.path());
  CHECK(request_lines(temp.path()) <= 4096 + 4);
  CHECK_EQ(rejected_status(s, "cx-last"), std::string("rejected"));
}

TEST(cutover_a_kill_while_adopting_an_older_journal_leaves_it_adoptable) {
  for (const char *point : {"manifest.temp", "manifest.linked", "dir.synced", "manifest.published"}) {
    test_support::TempDir temp("editor-cutover-adopt-kill");
    std::string reference;
    Base b;
    {
      JournalStack s(temp.path());
      b = prepare(s);
      REQUIRE(s.commit(b.doc, 2, fill(b.layer, 60, 140), "cx-first").ok());
      reference = tiles(s, b.doc);
    }
    const std::string dir = journal_dir(temp.path());
    const std::vector<std::string> files = test_support::make_legacy(dir, b.doc, {1});
    REQUIRE(files.size() == 2);
    PowerCut cut(temp.path());
    const int exit = run_child([&] {
      test_support::arm_fault(point, 1, FaultMode::Exit);
      JournalStack s(temp.path());
    });
    if (!killed(exit, point, __FILE__, __LINE__)) {
      continue;
    }
    const std::string after = cut.survivor();
    for (int round = 0; round < 2; ++round) {
      JournalStack t(after);
      const Json list = journals(t);
      const Json *entry = listed(list, b.doc);
      if (!entry || entry->contains("damaged") || (*entry)["revision"] != 3 || list["journals"].size() != 1) {
        testing::report(__FILE__, __LINE__, std::string(point) + ": " + list.dump().substr(0, 600));
        break;
      }
      CHECK(kept_names(list).empty());
      if (round == 1) {
        Call rec = t.call("document.recover", {{"journal_id", b.doc}});
        REQUIRE(rec.ok());
        CHECK(tiles(t, rec.result()["document_id"]) == reference);
      }
    }
  }
}

TEST(cutover_a_kill_after_a_retire_record_finishes_the_close_at_the_next_start) {
  for (const char *method : {"document.close", "journal.discard"}) {
    for (int stage = 0; stage < 2; ++stage) {
      test_support::TempDir temp("editor-cutover-retire");
      Base b;
      Base kept;
      {
        JournalStack s(temp.path());
        kept = prepare(s, "-kept");
      }
      {
        JournalStack s(temp.path());
        b = prepare(s);
      }
      PowerCut cut(temp.path());
      const bool close = std::string(method) == "document.close";
      const std::string what = std::string(method) + (stage == 0 ? " at the record" : " at the first unlink");
      const int exit = run_child([&] {
        JournalStack s(temp.path());
        std::string open;
        if (close) {
          Call rec = s.call("document.recover", {{"journal_id", b.doc}});
          need(rec.ok(), "recover");
          open = rec.result()["document_id"];
        }
        const char *recorded = close ? "retire.recorded" : "discard.recorded";
        test_support::arm_fault(stage == 0 ? recorded : "gc.unlinked", 1, FaultMode::Exit);
        if (close) {
          (void)s.call("document.close", {{"document_id", open}});
        } else {
          (void)s.call("journal.discard", {{"journal_id", b.doc}}, "cx-discard");
        }
      });
      if (!killed(exit, what, __FILE__, __LINE__)) {
        continue;
      }
      const std::string after = cut.survivor();
      PowerCut again(after);
      const int second = run_child([&] {
        test_support::arm_fault("gc.unlinked", 1, FaultMode::Exit);
        JournalStack t(after);
      });
      if (!killed(second, what + ", then at the startup unlink", __FILE__, __LINE__)) {
        continue;
      }
      const std::string survivor_two = again.survivor();
      for (int round = 0; round < 2; ++round) {
        JournalStack t(survivor_two);
        const Json list = journals(t);
        if (listed(list, b.doc) != nullptr || listed(list, kept.doc) == nullptr || list["journals"].size() != 1) {
          testing::report(__FILE__, __LINE__, what + ": " + list.dump().substr(0, 600));
          break;
        }
        CHECK(kept_names(list).empty());
        CHECK_EQ(list["health"].value("status", ""), std::string("ok"));
        if (!close) {
          CHECK_EQ(t.call("request.status", {{"idempotency_key", "cx-discard"}}).result().value("status", ""),
                   std::string("committed"));
        }
      }
    }
  }
}

TEST(cutover_out_of_memory_at_each_journal_phase_leaves_a_usable_journal) {
  struct Phase {
    const char *point;
    int nth;
    bool create;
  };
  const Phase phases[] = {{"log.created", 1, true},   {"manifest.temp", 1, true},     {"manifest.link", 1, true},
                          {"manifest.published", 1, true}, {"pack.synced", 1, true}, {"log.created", 1, false},
                          {"log.seal", 1, false},     {"manifest.temp", 1, false},    {"checkpoint.temp", 1, false},
                          {"manifest.published", 2, false}, {"checkpoint.installed", 1, false}, {"gc.unlinked", 1, false}};
  for (const Phase &p : phases) {
    const std::string what = std::string(p.point) + "#" + std::to_string(p.nth) + (p.create ? " in create" : " in a checkpoint");
    test_support::TempDir temp("editor-cutover-oom");
    std::string doc;
    std::string painted;
    std::uint64_t revision = 0;
    {
      JournalStack s(temp.path());
      if (p.create) {
        {
          ArmedFault oom(p.point, p.nth, FaultMode::Throw);
          Call failed = s.call("document.create", create_payload());
          if (test_support::fault_hits(p.point) < p.nth) {
            testing::report(__FILE__, __LINE__, what + ": the phase was not reached");
            continue;
          }
          if (failed.ok()) {
            testing::report(__FILE__, __LINE__, what + ": a create that ran out of memory answered ok");
          }
        }
        Base b = prepare(s);
        doc = b.doc;
        revision = b.revision;
      } else {
        Base b = prepare(s);
        doc = b.doc;
        s.kernel.persistence().set_compaction(1, 0.0);
        {
          ArmedFault oom(p.point, p.nth, FaultMode::Throw);
          REQUIRE(s.commit(doc, 2, fill(b.layer, 60, 120), "cx-oom").ok());
          try {
            s.settle(doc);
          } catch (const std::exception &) {
          }
          if (test_support::fault_hits(p.point) < p.nth) {
            testing::report(__FILE__, __LINE__, what + ": the phase was not reached");
            continue;
          }
        }
        s.kernel.persistence().set_compaction(UINT64_MAX, 1e9);
        Call more = s.commit(doc, 3, fill(b.layer, 90, 20), "cx-more");
        revision = more.ok() ? 4 : 3;
        if (!more.ok() && more.code() != "PERMISSION_DENIED") {
          testing::report(__FILE__, __LINE__, what + ": the next commit answered " + more.response.dump().substr(0, 400));
        }
      }
      painted = tiles(s, doc);
    }
    JournalStack t(temp.path());
    const Json list = journals(t);
    const Json *entry = listed(list, doc);
    if (!entry || list["journals"].size() != 1 || entry->contains("damaged") || (*entry)["revision"] != revision) {
      testing::report(__FILE__, __LINE__, what + ": " + list.dump().substr(0, 600));
      continue;
    }
    Call rec = t.call("document.recover", {{"journal_id", doc}});
    REQUIRE(rec.ok());
    CHECK(tiles(t, rec.result()["document_id"]) == painted);
  }
}
