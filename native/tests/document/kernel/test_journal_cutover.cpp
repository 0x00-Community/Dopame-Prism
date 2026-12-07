#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

#include "editor/document/kernel/receipts.hpp"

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
    const std::set<std::string> kept = kept_names(list);
    REQUIRE(kept.count(name) == 1);
    // The damaged log's pack is kept with it even though the checkpoint no longer needs any of its tiles.
    const std::string pack = name.substr(0, name.size() - 5) + ".jpack";
    if (exists(journal_dir(temp.path()) + "/" + pack)) {
      CHECK(kept.count(pack) == 1);
    }
    Json names = Json::array();
    for (const std::string &k : kept) {
      names.push_back(k);
    }
    Call done = s.call("journal.cleanup", {{"files", names}});
    REQUIRE(done.ok());
    CHECK_EQ(done.result()["removed"].size(), kept.size());
    for (const Json &r : done.result()["removed"]) {
      CHECK_EQ(r.value("reason", ""), std::string("quarantined"));
    }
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
  // dir.synced is not listed: the startup directory sync reaches it before adoption does.
  for (const char *point : {"manifest.temp", "manifest.linked", "manifest.published"}) {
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

namespace {

std::set<std::string> artifact_names(const std::string &dir) {
  std::set<std::string> out;
  for (const auto &e : std::filesystem::directory_iterator(dir)) {
    const std::string name = e.path().filename().string();
    const JournalFileKind kind = journal_file_kind(name);
    if (kind == JournalFileKind::Manifest || kind == JournalFileKind::Log || kind == JournalFileKind::Pack ||
        kind == JournalFileKind::Legacy) {
      out.insert(name);
    }
  }
  return out;
}

void append_frame(const std::string &path, const Json &record) {
  std::ofstream(path, std::ios::binary | std::ios::app) << frame_wal_record(record.dump());
}

}

TEST(cutover_an_append_that_throws_midway_is_cut_off_before_the_next_commit) {
  for (const char *point : {"wal.mid_write", "wal.written"}) {
    test_support::TempDir temp("editor-cutover-append-throw");
    Base b;
    std::string painted;
    {
      JournalStack s(temp.path());
      b = prepare(s);
      {
        ArmedFault oom(point, 1, FaultMode::Throw);
        Call failed = s.commit(b.doc, 2, fill(b.layer, 60, 140), "cx-thrown");
        REQUIRE(test_support::fault_hits(point) == 1);
        CHECK(!failed.ok());
      }
      Call next = s.commit(b.doc, 2, fill(b.layer, 90, 30), "cx-next");
      REQUIRE(next.ok());
      painted = tiles(s, b.doc);
    }
    for (int round = 0; round < 2; ++round) {
      JournalStack s(temp.path());
      const Json list = journals(s);
      const Json *entry = listed(list, b.doc);
      REQUIRE(entry != nullptr);
      CHECK(!entry->contains("damaged"));
      CHECK_EQ((*entry)["revision"].get<std::uint64_t>(), std::uint64_t{3});
      if (round == 1) {
        Call rec = s.call("document.recover", {{"journal_id", b.doc}});
        REQUIRE(rec.ok());
        CHECK(tiles(s, rec.result()["document_id"]) == painted);
        CHECK(s.call("request.status", {{"idempotency_key", "cx-thrown"}}).result().value("status", "") != "committed");
      }
    }
  }
}

TEST(cutover_a_damaged_checkpoint_layout_leaves_the_older_generation_on_disk) {
  test_support::TempDir temp("editor-cutover-verify-gc");
  PowerCut cut(temp.path());
  const int exit = run_child([&] {
    JournalStack s(temp.path());
    Base b = prepare(s);
    s.kernel.persistence().set_compaction(1, 0.0);
    test_support::arm_fault("checkpoint.installed", 1, FaultMode::Exit);
    need(s.commit(b.doc, 2, fill(b.layer, 60, 140), "cx-cut").ok(), "commit");
    s.settle(b.doc);
  });
  if (!killed(exit, "checkpoint.installed", __FILE__, __LINE__)) {
    return;
  }
  const std::string after = cut.survivor();
  const std::string dir = journal_dir(after);
  std::vector<std::string> manifests;
  for (const std::string &name : artifact_names(dir)) {
    if (journal_file_kind(name) == JournalFileKind::Manifest) {
      manifests.push_back(name);
    }
  }
  REQUIRE(manifests.size() >= 2);
  std::sort(manifests.begin(), manifests.end(), [](const std::string &a, const std::string &b) {
    std::string ja;
    std::string jb;
    std::uint64_t ga = 0;
    std::uint64_t gb = 0;
    parse_manifest_name(a, ja, ga);
    parse_manifest_name(b, jb, gb);
    return ga < gb;
  });
  const std::vector<Json> layout = test_support::wal_json(dir + "/" + manifests.back());
  REQUIRE(!layout.empty());
  const std::string checkpoint = dir + "/" + layout[0]["logs"][0]["name"].get<std::string>();
  {
    std::fstream f(checkpoint, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(-30, std::ios::end);
    f.put('#');
  }
  const std::set<std::string> before = artifact_names(dir);
  for (int round = 0; round < 2; ++round) {
    JournalStack s(after);
    const Json list = journals(s);
    REQUIRE(list["journals"].size() == 1);
    CHECK(list["journals"][0].contains("damaged"));
    const std::set<std::string> now = artifact_names(dir);
    for (const std::string &name : before) {
      if (now.count(name) == 0) {
        testing::report(__FILE__, __LINE__, "round " + std::to_string(round) + ": startup removed " + name);
      }
    }
  }
}

TEST(cutover_an_interrupted_discard_of_an_adopted_journal_is_not_adopted_again) {
  test_support::TempDir temp("editor-cutover-legacy-discard");
  Base b;
  {
    JournalStack s(temp.path());
    b = prepare(s);
  }
  const std::string dir = journal_dir(temp.path());
  const std::vector<std::string> legacy = test_support::make_legacy(dir, b.doc, {1});
  REQUIRE(legacy.size() == 2);
  PowerCut cut(temp.path());
  const int exit = run_child([&] {
    JournalStack s(temp.path());
    need(listed(journals(s), b.doc) != nullptr, "adopted");
    // The first directory sync of the discard follows the unlink of its layout file.
    test_support::arm_fault("dir.synced", 1, FaultMode::Exit);
    (void)s.call("journal.discard", {{"journal_id", b.doc}}, "cx-discard");
  });
  if (!killed(exit, "the discard's layout unlink", __FILE__, __LINE__)) {
    return;
  }
  const std::string after = cut.survivor();
  const std::string survivor_dir = journal_dir(after);
  bool layout_left = false;
  for (const std::string &name : artifact_names(survivor_dir)) {
    layout_left = layout_left || journal_file_kind(name) == JournalFileKind::Manifest;
  }
  CHECK(!layout_left);
  REQUIRE(exists(survivor_dir + "/" + b.doc + ".wal"));
  for (int round = 0; round < 2; ++round) {
    JournalStack s(after);
    const Json list = journals(s);
    CHECK(list["journals"].empty());
    CHECK(kept_names(list).empty());
    CHECK_EQ(list["health"].value("status", ""), std::string("ok"));
    CHECK(list["health"]["adopted"].empty());
    CHECK_EQ(s.call("request.status", {{"idempotency_key", "cx-discard"}}).result().value("status", ""),
             std::string("committed"));
  }
  for (const std::string &name : legacy) {
    CHECK(!exists(survivor_dir + "/" + name));
  }
  CHECK(!exists(survivor_dir + "/" + b.doc + ".pack"));
}

TEST(cutover_a_half_renamed_older_journal_with_two_full_packs_is_not_adopted) {
  test_support::TempDir temp("editor-cutover-two-packs");
  Base b;
  {
    JournalStack s(temp.path());
    b = prepare(s);
  }
  const std::string dir = journal_dir(temp.path());
  test_support::make_legacy(dir, b.doc);
  append_frame(dir + "/" + b.doc + ".wal", Json{{"kind", "recover"}, {"document_id", b.doc}, {"from", b.doc}, {"to", "D7"},
                                               {"revision", 2}, {"journal_id", "j-2"}, {"time_ms", 1}});
  std::filesystem::rename(dir + "/" + b.doc + ".wal", dir + "/D7.wal");
  std::ofstream(dir + "/D7.pack", std::ios::binary) << "tiles of some other document";
  const std::set<std::string> planted{"D7.wal", "D7.pack", b.doc + ".pack"};
  for (int round = 0; round < 2; ++round) {
    JournalStack s(temp.path());
    const Json list = journals(s);
    CHECK(list["journals"].empty());
    CHECK(kept_names(list) == planted);
    for (const Json &k : list["health"]["kept_files"]) {
      CHECK_EQ(k.value("reason", ""), std::string("older format"));
    }
    for (const std::string &name : planted) {
      CHECK(exists(dir + "/" + name));
    }
  }
  CHECK_EQ(test_support::file_text(dir + "/D7.pack"), std::string("tiles of some other document"));
}

TEST(cutover_a_last_frame_with_a_longer_length_is_damage_not_a_torn_write) {
  test_support::TempDir temp("editor-cutover-length");
  Base b;
  {
    JournalStack s(temp.path());
    b = prepare(s);
  }
  const std::string log = test_support::tail_log(journal_dir(temp.path()), b.doc);
  std::string text = test_support::file_text(log);
  const std::size_t last = text.rfind("R1 ", text.size() - 2);
  REQUIRE(last != std::string::npos);
  const std::size_t space = text.find(' ', last + 3);
  const std::uint64_t length = std::stoull(text.substr(last + 3, space - last - 3));
  text.replace(last + 3, space - last - 3, std::to_string(length + 7));
  std::ofstream(log, std::ios::binary | std::ios::trunc) << text;
  JournalStack s(temp.path());
  const Json list = journals(s);
  const Json *entry = listed(list, b.doc);
  REQUIRE(entry != nullptr);
  CHECK(entry->contains("damaged"));
  CHECK_EQ(s.call("document.recover", {{"journal_id", b.doc}}).code(), std::string("INTERRUPTED"));
}

TEST(cutover_a_recovery_record_that_changes_content_or_overflows_time_is_damage) {
  const Json extras[] = {Json{{"canvas", {{"width", 1}, {"height", 1}}}},
                         Json{{"time_ms", static_cast<std::uint64_t>(UINT64_MAX)}}};
  for (const Json &extra : extras) {
    test_support::TempDir temp("editor-cutover-recover-fields");
    Base b;
    {
      JournalStack s(temp.path());
      b = prepare(s);
    }
    Json record{{"kind", "recover"}, {"document_id", b.doc}, {"from", b.doc}, {"to", "D99"},
                {"revision", 2},     {"journal_id", "j-2"},  {"time_ms", 1}};
    for (auto it = extra.begin(); it != extra.end(); ++it) {
      record[it.key()] = it.value();
    }
    const std::string log = test_support::tail_log(journal_dir(temp.path()), b.doc);
    append_frame(log, record);
    JournalStack s(temp.path());
    const Json list = journals(s);
    const Json *entry = listed(list, b.doc);
    if (!entry || !entry->contains("damaged") || (*entry)["revision"] != 2) {
      testing::report(__FILE__, __LINE__, extra.dump() + " -> " + (entry ? entry->dump() : std::string("not listed")).substr(0, 400));
    }
  }
}

TEST(cutover_a_malformed_target_on_a_retry_is_a_conflict) {
  test_support::TempDir temp("editor-cutover-malformed-target");
  JournalStack s(temp.path());
  Base a = prepare(s);
  REQUIRE(s.commit(a.doc, 2, fill(a.layer, 70, 9), "cx-target").ok());
  for (const Json &bad : {Json(17), Json(nullptr), Json::array()}) {
    Json t{{"schema_version", "1.0"},
           {"transaction_id", "cx-target"},
           {"document_id", bad},
           {"expected_revision", 2},
           {"origin", "human"},
           {"label", "test"},
           {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
           {"operations", fill(a.layer, 70, 9)}};
    CHECK_EQ(s.call("edit.commit", {{"document_id", a.doc}, {"transaction", t}}, "cx-target").code(),
             std::string("IDEMPOTENCY_CONFLICT"));
    t["document_id"] = a.doc;
    CHECK_EQ(s.call("edit.commit", {{"document_id", bad}, {"transaction", t}}, "cx-target").code(),
             std::string("IDEMPOTENCY_CONFLICT"));
  }
}

TEST(cutover_aliases_resolve_in_one_step_after_many_recoveries) {
  ReceiptIndex index;
  for (int i = 1; i < 80; ++i) {
    index.rename("D" + std::to_string(i), "D" + std::to_string(i + 1));
  }
  CHECK_EQ(index.alias("D1"), std::string("D80"));
  CHECK_EQ(index.alias("D40"), std::string("D80"));
  CHECK_EQ(index.alias("D80"), std::string("D80"));
}

TEST(cutover_a_discard_that_fails_after_its_record_fences_the_journal) {
  test_support::TempDir temp("editor-cutover-discard-fence");
  Base b;
  {
    JournalStack s(temp.path());
    b = prepare(s);
  }
  {
    JournalStack s(temp.path());
    {
      ArmedFault oom("discard.recorded", 1, FaultMode::Throw);
      Call failed = s.call("journal.discard", {{"journal_id", b.doc}}, "cx-discard");
      REQUIRE(test_support::fault_hits("discard.recorded") == 1);
      CHECK(!failed.ok());
    }
    Call rec = s.call("document.recover", {{"journal_id", b.doc}});
    CHECK(!rec.ok());
  }
  JournalStack s(temp.path());
  CHECK(listed(journals(s), b.doc) == nullptr);
  CHECK(!s.call("document.recover", {{"journal_id", b.doc}}).ok());
}

TEST(cutover_closing_a_recovered_document_keeps_the_files_set_aside_after_damage) {
  test_support::TempDir temp("editor-cutover-close-keeps");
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
  std::set<std::string> kept;
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", b.doc}, {"truncate_corrupt", true}});
    REQUIRE(rec.ok());
    const std::string to = rec.result()["document_id"];
    s.kernel.persistence().set_compaction(1, 0.0);
    REQUIRE(s.commit(to, 2, fill(b.layer, 100, 10), "cx-after").ok());
    s.settle(to);
    kept = kept_names(journals(s));
    REQUIRE(kept.count(std::filesystem::path(log).filename().string()) == 1);
    REQUIRE(s.call("document.close", {{"document_id", to}}).ok());
  }
  for (const std::string &name : kept) {
    CHECK(exists(dir + "/" + name));
  }
  for (int round = 0; round < 2; ++round) {
    JournalStack s(temp.path());
    const Json list = journals(s);
    CHECK(list["journals"].empty());
    CHECK(kept_names(list) == kept);
  }
}

TEST(cutover_a_sealed_log_that_lost_its_end_still_recovers_the_records_before_the_loss) {
  test_support::TempDir temp("editor-cutover-shortened");
  Base b;
  {
    JournalStack s(temp.path());
    b = prepare(s);
  }
  const std::string dir = journal_dir(temp.path());
  const std::string first = test_support::tail_log(dir, b.doc);
  std::string to;
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", b.doc}});
    REQUIRE(rec.ok());
    to = rec.result()["document_id"];
    REQUIRE(s.commit(to, 2, fill(b.layer, 100, 10), "cx-after").ok());
  }
  REQUIRE(test_support::tail_log(dir, to) != first);
  std::filesystem::resize_file(first, std::filesystem::file_size(first) - 10);
  JournalStack s(temp.path());
  const Json list = journals(s);
  REQUIRE(list["journals"].size() == 1);
  const Json &entry = list["journals"][0];
  REQUIRE(entry.contains("damaged"));
  CHECK(entry.value("recoverable", false));
  CHECK_EQ(entry["revision"].get<std::uint64_t>(), std::uint64_t{1});
  Call rec = s.call("document.recover", {{"journal_id", entry["journal_id"]}, {"truncate_corrupt", true}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), std::uint64_t{1});
}
