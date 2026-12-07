// The durability test matrix that M455, M457 and M458 left open (docs/native.md §6.121): request-log sizes and
// kills inside its rewrite, kills during startup followed by more restarts, a failure at every directory barrier,
// unsynced prefixes and rename outcomes after a power cut, and the declared gaps closed in M460. Every case checks
// that its kill or fault point was reached, that each key has exactly one logical durable record (or none), that
// files set aside keep their bytes, and that revisions and pixels match an uninterrupted run.

#include "alloc_fault.hpp"
#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

#include "editor/assets/codecs/png_codec.hpp"
#include "editor/document/kernel/receipts.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace editor;
using service_env::Call;
using test_support::ArmedFault;
using test_support::CutPlan;
using test_support::FailedSync;
using test_support::FaultMode;
using test_support::JournalStack;
using test_support::PowerCut;

namespace {

Json create_payload(const std::string &name = "Matrix") {
  return {{"name", name}, {"width", 160}, {"height", 120}, {"background", "white"}};
}

Json fill(const std::string &layer, int x, std::uint8_t r) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {r, 90, 200, 255}}, {"rect", {{"x", x}, {"y", 20}, {"w", 60}, {"h", 50}}}}}}});
}

void need(bool ok, const std::string &what) {
  if (!ok) {
    throw std::runtime_error(what);
  }
}

std::string journal_dir(const std::string &dir) { return dir + "/journal"; }

bool exists(const std::string &path) { return std::filesystem::exists(path); }

Json journals(JournalStack &s) { return s.call("journal.list", Json::object()).result(); }

const Json *listed(const Json &list, const std::string &id) {
  for (const Json &j : list["journals"]) {
    if (j["journal_id"] == id) {
      return &j;
    }
  }
  return nullptr;
}

std::string status(JournalStack &s, const std::string &key) {
  return s.call("request.status", {{"idempotency_key", key}}).result().value("status", "");
}

[[maybe_unused]] std::string outcome(const Call &c) {
  return c.response.contains("error") && c.response["error"].contains("details")
             ? c.response["error"]["details"].value("outcome", "")
             : "";
}

// Revision and the SHA-256 of every layer's pixels and of the composite.
std::string state_hash(JournalStack &s, const std::string &doc) {
  Json snap = s.call("document.snapshot", {{"document_id", doc}}).result();
  std::string all = std::to_string(snap["revision"].get<std::uint64_t>());
  for (const Json &n : snap["nodes"]) {
    Call l = s.call("layer.read", {{"document_id", doc}, {"layer_id", n["id"]}});
    all += "|" + to_hex(sha256(l.binary.bytes(), l.binary.size));
  }
  Call c = s.call("composite.read", {{"document_id", doc}});
  return all + "|" + to_hex(sha256(c.binary.bytes(), c.binary.size));
}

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

void copy_tree(const std::string &from, const std::string &to) {
  std::filesystem::copy(from, to, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
}

// The logical durable records of a key: in each journal, the distinct revisions its records (or the receipts a
// checkpoint carries over) give it, and the retirements whose receipt is its. A request applied once has exactly
// one; applied twice in the same journal it has two revisions there.
int logical_records(const std::string &dir, const std::string &key) {
  int n = 0;
  for (const test_support::JournalFiles &f : test_support::journal_layouts(journal_dir(dir))) {
    std::set<std::string> revisions;
    for (const std::string &log : f.logs) {
      for (const Json &r : test_support::wal_json(log)) {
        if (!r.is_object()) {
          continue;
        }
        if (r.contains("request") && r["request"].value("idempotency_key", "") == key) {
          revisions.insert(r.value("revision", Json()).dump());
        }
        if (r.contains("receipts")) {
          for (const Json &w : r["receipts"]) {
            if (w.value("idempotency_key", "") == key) {
              revisions.insert(w.value("revision", Json()).dump());
            }
          }
        }
      }
    }
    n += static_cast<int>(revisions.size());
  }
  std::set<std::string> retired;
  for (const std::string &line : test_support::wal_lines(journal_dir(dir) + "/requests.log")) {
    const Json j = Json::parse(line, nullptr, false);
    if (j.is_object() && j.value("kind", "") == "retire" && j.contains("receipt") &&
        j["receipt"].value("idempotency_key", "") == key) {
      retired.insert(j.value("journal", ""));
    }
    // A compacted log keeps a discard as its folded stamp once the retirement line leaves the window.
    if (j.is_object() && j.value("kind", "") == "stamp" && j.value("method", "") == "journal.discard" &&
        j.value("state", "") == "committed" && j.value("idempotency_key", "") == key) {
      retired.insert(j.value("journal", ""));
    }
  }
  return n + static_cast<int>(retired.size());
}

// The bytes of every file the journal sets aside or keeps (quarantined logs and packs, cut copies, temporaries),
// by name; a later start must leave each of them as it was.
std::map<std::string, std::string> kept_bytes(JournalStack &s, const std::string &dir) {
  std::map<std::string, std::string> out;
  const Json list = journals(s);
  for (const Json &k : list["health"]["kept_files"]) {
    const std::string name = k["name"];
    const std::string text = test_support::file_text(journal_dir(dir) + "/" + name);
    out[name] = to_hex(sha256(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
  }
  return out;
}

bool kept_unchanged(const std::map<std::string, std::string> &before, const std::string &dir, std::string &why) {
  for (const auto &kv : before) {
    const std::string path = journal_dir(dir) + "/" + kv.first;
    if (!exists(path)) {
      why = kv.first + " is gone";
      return false;
    }
    const std::string text = test_support::file_text(path);
    if (to_hex(sha256(reinterpret_cast<const std::uint8_t *>(text.data()), text.size())) != kv.second) {
      why = kv.first + " changed";
      return false;
    }
  }
  return true;
}

struct Doc {
  std::string id;
  std::string layer;
  std::uint64_t revision = 0;
};

Doc prepare(JournalStack &s, const std::string &tag, const std::string &create_key = "") {
  Doc d;
  Call created = s.call("document.create", create_payload(tag), create_key);
  need(created.ok(), "create failed: " + created.response.dump());
  d.id = created.result()["document_id"];
  Call layer = s.commit(d.id, 0, Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}),
                        "mx-layer-" + tag);
  need(layer.ok(), "layer failed: " + layer.response.dump());
  d.layer = s.call("document.snapshot", {{"document_id", d.id}}).result()["nodes"][1]["id"];
  need(s.commit(d.id, 1, fill(d.layer, 10, 200), "mx-paint-" + tag).ok(), "paint failed");
  d.revision = 2;
  return d;
}

// Recovers `id` and returns its state hash, or "" when it cannot be recovered.
std::string recovered_hash(JournalStack &s, const std::string &id) {
  Call rec = s.call("document.recover", {{"journal_id", id}});
  if (!rec.ok()) {
    return "";
  }
  return state_hash(s, rec.result()["document_id"]);
}

[[maybe_unused]] std::string first_layer(JournalStack &s, const std::string &doc) {
  return s.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][0]["id"];
}

}

// ---------------------------------------------------------------------------------------------------------------
// Row 1: request-log sizes through real requests, and kills inside the rewrite.

namespace {

struct LogState {
  std::string kept_doc;
  std::string kept_hash;
  std::string open_doc;
  std::string open_hash;
  std::string discarded;
  std::size_t lines = 0;
};

constexpr const char *kLogCreate = "mx-create";
constexpr const char *kLogDiscard = "mx-discard";
constexpr const char *kLogLast = "mx-last";

// A data folder whose request log holds `beyond` lines past its stamps, every one written by a request: a keyed
// create (a reservation), a keyed discard (a retirement with its receipt), then rejected keyed commits (REVISION_
// CONFLICT) until the size is reached. The last one has the key "mx-last".
LogState grow_requests(const std::string &dir, std::size_t beyond) {
  LogState st;
  std::string doomed;
  {
    JournalStack s(dir);
    const Doc kept = prepare(s, "kept", kLogCreate);
    st.kept_doc = kept.id;
    need(s.commit(kept.id, 2, fill(kept.layer, 70, 40), "mx-kept-3").ok(), "third commit failed");
    st.kept_hash = state_hash(s, kept.id);
    doomed = prepare(s, "doomed").id;
  }
  JournalStack s(dir);
  Call gone = s.call("journal.discard", {{"journal_id", doomed}}, kLogDiscard);
  need(gone.ok() && gone.result().value("removed", false), "discard failed: " + gone.response.dump());
  st.discarded = doomed;
  const Doc open = prepare(s, "open");
  st.open_doc = open.id;
  st.open_hash = state_hash(s, open.id);
  const std::size_t total = beyond + s.kernel.persistence().stamps();
  const std::size_t have = request_lines(dir);
  need(have < total, "the request log is already longer than asked");
  for (std::size_t i = have; i < total; ++i) {
    const std::string key = i + 1 == total ? std::string(kLogLast) : "mx-pad-" + std::to_string(i);
    Call c = s.commit(open.id, 99, fill(open.layer, 5, 9), key);
    need(c.code() == "REVISION_CONFLICT", "a padding commit was not rejected: " + c.response.dump());
  }
  st.lines = request_lines(dir);
  need(st.lines == total, "the request log has " + std::to_string(st.lines) + " lines, expected " + std::to_string(total));
  return st;
}

// What every start after grow_requests must answer, whatever became of the rewrite.
void check_log_state(JournalStack &t, const std::string &dir, const LogState &st, const std::string &what) {
  Call create = t.call("document.create", create_payload("kept"), kLogCreate);
  if (!create.ok() || !create.response.value("replayed", false) || create.result().value("document_id", "") != st.kept_doc) {
    testing::report(__FILE__, __LINE__, what + ": the keyed create answered " + create.response.dump().substr(0, 300));
  }
  Call discard = t.call("journal.discard", {{"journal_id", st.discarded}}, kLogDiscard);
  if (!discard.ok() || !discard.response.value("replayed", false)) {
    testing::report(__FILE__, __LINE__, what + ": the keyed discard answered " + discard.response.dump().substr(0, 300));
  }
  if (status(t, kLogLast) != "rejected") {
    testing::report(__FILE__, __LINE__, what + ": the last rejection reads " + status(t, kLogLast));
  }
  CHECK_EQ(logical_records(dir, kLogCreate), 1);
  CHECK_EQ(logical_records(dir, kLogDiscard), 1);
  const Json list = journals(t);
  CHECK(listed(list, st.discarded) == nullptr);
  CHECK_EQ(list["health"].value("request_log", ""), std::string("ok"));
}

}

TEST(matrix_request_log_sizes_4096_8192_8193_through_real_requests) {
  for (const std::size_t beyond : {std::size_t{4096}, std::size_t{8192}, std::size_t{8193}}) {
    const std::string what = "size " + std::to_string(beyond);
    test_support::TempDir temp("editor-matrix-log");
    const LogState st = grow_requests(temp.path(), beyond);
    for (int round = 0; round < 2; ++round) {
      JournalStack t(temp.path());
      const std::size_t now = request_lines(temp.path());
      if (beyond > 2 * kReceiptWindow) {
        // Rewritten once, at the first start: the window, the stamps and a header.
        CHECK(now < st.lines);
        CHECK(now <= kReceiptWindow + 8);
      } else {
        CHECK_EQ(now, st.lines);
      }
      check_log_state(t, temp.path(), st, what + " round " + std::to_string(round));
      CHECK_EQ(status(t, "mx-pad-" + std::to_string(st.lines - 2)), std::string("rejected"));
      if (round == 1) {
        CHECK(journals(t)["health"]["kept_files"].empty());
        CHECK_EQ(recovered_hash(t, st.kept_doc), st.kept_hash);
        CHECK_EQ(recovered_hash(t, st.open_doc), st.open_hash);
      }
    }
  }
}

TEST(matrix_a_power_cut_at_each_step_of_the_request_log_rewrite_keeps_every_record) {
  test_support::TempDir base("editor-matrix-log-base");
  const LogState st = grow_requests(base.path(), 2 * kReceiptWindow + 1);
  const std::pair<CutPlan, const char *> plans[] = {{CutPlan::drop_all(), "old names"}, {CutPlan::keep_all(), "new names"}};
  for (const char *point : {"requests.temp", "requests.renamed", "requests.dir_synced"}) {
    for (const auto &plan : plans) {
      const std::string what = std::string(point) + " (" + plan.second + ")";
      test_support::TempDir temp("editor-matrix-log-cut");
      copy_tree(base.path(), temp.path());
      PowerCut cut(temp.path());
      const int exit = run_child([&] {
        test_support::arm_fault(point, 1, FaultMode::Exit);
        JournalStack s(temp.path());
      });
      if (!killed(exit, what, __FILE__, __LINE__)) {
        continue;
      }
      test_support::TempDir chosen("editor-matrix-log-chosen");
      cut.ledger.materialise(chosen.path(), plan.first);
      std::map<std::string, std::string> kept;
      for (int round = 0; round < 2; ++round) {
        JournalStack t(chosen.path());
        if (round == 0) {
          kept = kept_bytes(t, chosen.path());
        } else {
          std::string why;
          if (!kept_unchanged(kept, chosen.path(), why)) {
            testing::report(__FILE__, __LINE__, what + ": " + why);
          }
        }
        check_log_state(t, chosen.path(), st, what);
        const Json health = journals(t)["health"];
        for (const Json &k : health["kept_files"]) {
          CHECK_EQ(k.value("reason", ""), std::string("temporary"));
        }
        if (round == 1) {
          CHECK(request_lines(chosen.path()) <= kReceiptWindow + 16);
          CHECK_EQ(recovered_hash(t, st.kept_doc), st.kept_hash);
          CHECK_EQ(recovered_hash(t, st.open_doc), st.open_hash);
        }
      }
    }
  }
}

TEST(matrix_a_request_log_whose_folder_sync_fails_after_the_rewrite_takes_no_record_until_it_syncs) {
  test_support::TempDir temp("editor-matrix-log-sync");
  const LogState st = grow_requests(temp.path(), 2 * kReceiptWindow + 1);
  PowerCut cut(temp.path());
  test_support::arm_fault("requests.dir_sync", 1, FaultMode::Fail);
  JournalStack s(temp.path());
  CHECK_EQ(test_support::fault_hits("requests.dir_sync"), 1);
  test_support::disarm_faults();
  CHECK_EQ(journals(s)["health"].value("request_log", ""), std::string("unsynced"));
  // A synced record after the failed folder sync: acknowledged, so it must outlive a power cut even though nothing
  // else synced the folder in between.
  const Json line{{"kind", "floor"}, {"highest_document", 777}};
  s.journal.append_request(line.dump(), true, nullptr);
  CHECK_EQ(journals(s)["health"].value("request_log", ""), std::string("ok"));
  const std::string after = cut.survivor();
  bool found = false;
  for (const std::string &l : test_support::wal_lines(journal_dir(after) + "/requests.log")) {
    found = found || l == line.dump();
  }
  if (!found) {
    testing::report(__FILE__, __LINE__, "a record synced after the failed folder sync was lost with the power cut");
  }
  JournalStack t(after);
  check_log_state(t, after, st, "after the cut");
}

// ---------------------------------------------------------------------------------------------------------------
// Row 2: a kill while a start is still recovering (adoption, finishing a retirement, collecting older layouts,
// sweeping empty files, sealing a torn request-log tail), then a second kill at the same place during the next
// start, then two clean starts.

namespace {

struct StartupBase {
  std::vector<std::string> keys;
};

// Copies back the files of journal `uuid` that a later start removed, so that the work they stand for is still
// waiting at the next start.
void restore_missing(const std::string &saved, const std::string &dir, const std::string &uuid) {
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(saved, ec)) {
    const std::string name = e.path().filename().string();
    if (name.compare(0, uuid.size(), uuid) == 0 && !exists(journal_dir(dir) + "/" + name)) {
      std::filesystem::copy_file(e.path(), journal_dir(dir) + "/" + name);
    }
  }
}

// One folder that gives a start every kind of recovery work at once. Each kind is made by a child killed at the
// right point; since the next child's own start would finish that work, the files it removed are put back.
StartupBase startup_base(const std::string &dir) {
  StartupBase b;
  std::string legacy;
  std::string closing;
  std::string rotated;
  std::string rotated_uuid;
  std::string closing_uuid;
  {
    JournalStack s(dir);
    legacy = prepare(s, "legacy", "sx-create-legacy").id;
    rotated = prepare(s, "rotated", "sx-create-rotated").id;
    closing = prepare(s, "closing", "sx-create-closing").id;
  }
  rotated_uuid = test_support::journal_for(journal_dir(dir), rotated).uuid;
  closing_uuid = test_support::journal_for(journal_dir(dir), closing).uuid;
  b.keys = {"sx-create-legacy", "sx-create-rotated", "sx-create-closing", "sx-recover-rotated", "sx-orphan"};
  // An older generation and its superseded files: a checkpoint killed right after its layout was published.
  int exit = run_child([&] {
    JournalStack s(dir);
    Call rec = s.call("document.recover", {{"journal_id", rotated}}, "sx-recover-rotated");
    need(rec.ok(), "recover failed");
    const std::string id = rec.result()["document_id"];
    const std::string layer = s.call("document.snapshot", {{"document_id", id}}).result()["nodes"][1]["id"];
    need(s.commit(id, 2, fill(layer, 80, 60), "sx-rotated-3").ok(), "commit failed");
    test_support::arm_fault("checkpoint.installed", 1, FaultMode::Exit);
    s.kernel.persistence().checkpoint(s.kernel.documents().find(id));
  });
  need(exit == test_support::kKilledExit, "the checkpoint was not killed after its layout");
  test_support::TempDir after_checkpoint("editor-matrix-start-a");
  copy_tree(journal_dir(dir), after_checkpoint.path());
  // A close whose retirement is recorded but whose files are still there.
  exit = run_child([&] {
    JournalStack s(dir);
    Call rec = s.call("document.recover", {{"journal_id", closing}});
    need(rec.ok(), "recover for close failed");
    test_support::arm_fault("retire.recorded", 1, FaultMode::Exit);
    (void)s.call("document.close", {{"document_id", rec.result()["document_id"]}});
  });
  need(exit == test_support::kKilledExit, "the close was not killed after its retirement");
  test_support::TempDir after_close("editor-matrix-start-b");
  copy_tree(journal_dir(dir), after_close.path());
  // A create that left only an empty log behind.
  exit = run_child([&] {
    JournalStack s(dir);
    test_support::arm_fault("log.created", 1, FaultMode::Exit);
    (void)s.call("document.create", create_payload("orphan"), "sx-orphan");
  });
  need(exit == test_support::kKilledExit, "the create was not killed after its log");
  restore_missing(after_checkpoint.path(), dir, rotated_uuid);
  restore_missing(after_close.path(), dir, closing_uuid);
  // An older-format journal to adopt, and a torn record at the end of the request log.
  (void)test_support::make_legacy(journal_dir(dir), legacy, {1});
  std::ofstream(journal_dir(dir) + "/requests.log", std::ios::binary | std::ios::app) << "R1 400 0badc0de {\"idempotency_key\":\"sx-to";
  return b;
}

// Everything a start leaves visible: the listed journals with their revisions and damage, the answer for each key,
// and the state each journal recovers to.
std::string startup_summary(JournalStack &s, const std::string &dir, const StartupBase &b) {
  const Json list = journals(s);
  std::vector<std::string> rows;
  for (const Json &j : list["journals"]) {
    rows.push_back(j["journal_id"].get<std::string>() + "@" + std::to_string(j["revision"].get<std::uint64_t>()) +
                   (j.contains("damaged") ? "!" : ""));
  }
  std::sort(rows.begin(), rows.end());
  std::string out;
  for (const std::string &r : rows) {
    out += r + " ";
  }
  for (const std::string &key : b.keys) {
    out += key + "=" + status(s, key) + "/" + std::to_string(logical_records(dir, key)) + " ";
  }
  out += "health=" + list["health"].value("request_log", "");
  for (const Json &k : list["health"]["kept_files"]) {
    // A start killed while writing leaves its temporary file; it is kept and reported, never part of a journal.
    if (k.value("reason", "") != "temporary") {
      out += " kept:" + k.value("reason", "");
    }
  }
  for (const Json &j : list["journals"]) {
    out += " " + j["journal_id"].get<std::string>() + ":" + recovered_hash(s, j["journal_id"]);
  }
  return out;
}

}

TEST(matrix_a_kill_during_startup_recovery_then_another_then_two_restarts_match_an_uninterrupted_start) {
  test_support::TempDir base("editor-matrix-start-base");
  const StartupBase b = startup_base(base.path());
  // The uninterrupted reference, and how often a start passes each point.
  const char *const points[] = {"truncate.synced", "manifest.temp", "manifest.linked", "manifest.published",
                                "gc.unlinked", "dir.synced"};
  std::map<std::string, int> hits;
  std::string reference;
  {
    test_support::TempDir ref("editor-matrix-start-ref");
    copy_tree(base.path(), ref.path());
    test_support::disarm_faults();
    {
      JournalStack s(ref.path());
      for (const char *p : points) {
        hits[p] = test_support::fault_hits(p);
      }
    }
    JournalStack s(ref.path());
    reference = startup_summary(s, ref.path(), b);
  }
  REQUIRE(hits["manifest.linked"] >= 1);
  REQUIRE(hits["gc.unlinked"] >= 3);
  REQUIRE(hits["truncate.synced"] == 1);
  int cases = 0;
  // Cases whose second start was killed at the same place too, not only the first.
  int doubled = 0;
  for (const char *point : points) {
    for (int nth = 1; nth <= hits[point]; ++nth) {
      for (const int mode : {0, 1, 2}) {
        if (mode > 0 && nth > 1) {
          continue;
        }
        const char *const modes[] = {" (synced only)", " (new names, all bytes)", " (only new layout names)"};
        const std::string what = std::string(point) + "#" + std::to_string(nth) + modes[mode];
        const CutPlan plan = mode == 0   ? CutPlan::drop_all()
                             : mode == 1 ? CutPlan::keep_all()
                                         : CutPlan::names_only([](const std::string &n) {
                                             return n.size() > 5 && n.compare(n.size() - 5, 5, ".jman") == 0;
                                           });
        test_support::TempDir first("editor-matrix-start-1");
        copy_tree(base.path(), first.path());
        test_support::TempDir second("editor-matrix-start-2");
        {
          PowerCut cut(first.path());
          const int exit = run_child([&] {
            test_support::arm_fault(point, nth, FaultMode::Exit);
            JournalStack s(first.path());
          });
          if (!killed(exit, what, __FILE__, __LINE__)) {
            continue;
          }
          cut.ledger.materialise(second.path(), plan);
        }
        test_support::TempDir third("editor-matrix-start-3");
        {
          // The second start dies at the same place if it gets there; either way only what it synced survives.
          PowerCut cut(second.path());
          const int exit = run_child([&] {
            test_support::arm_fault(point, nth, FaultMode::Exit);
            JournalStack s(second.path());
          });
          if (exit != test_support::kKilledExit && exit != 0) {
            testing::report(__FILE__, __LINE__, what + ": the second start failed (exit " + std::to_string(exit) + ")");
            continue;
          }
          doubled += exit == test_support::kKilledExit ? 1 : 0;
          cut.ledger.materialise(third.path(), plan);
        }
        std::map<std::string, std::string> kept;
        {
          JournalStack t(third.path());
          kept = kept_bytes(t, third.path());
        }
        JournalStack t(third.path());
        std::string why;
        if (!kept_unchanged(kept, third.path(), why)) {
          testing::report(__FILE__, __LINE__, what + ": " + why);
        }
        const std::string got = startup_summary(t, third.path(), b);
        if (got != reference) {
          testing::report(__FILE__, __LINE__, what + ":\n  got       " + got + "\n  reference " + reference);
        }
        ++cases;
      }
    }
  }
  CHECK(cases >= 12);
  std::fprintf(stderr, "startup kills: %d cases, %d killed twice\n", cases, doubled);
  CHECK(doubled >= 12);
}

// ---------------------------------------------------------------------------------------------------------------
// Row 3: a failure at each directory barrier and at each step around it (the first mkdir and its parent sync,
// every folder sync, every unlink, every truncation), each followed by one retry with the same key, then a power
// cut and two starts.

namespace {

struct BarrierRun {
  std::map<std::string, bool> acked;
  std::map<std::uint64_t, std::string> hashes;
  std::string closed;
};

const char *const kBarrierKeys[] = {"bx-create", "bx-layer", "bx-fill", "bx-after", "bx-create-b", "bx-recover", "bx-final"};

bool persists(const std::string &key) { return key != "bx-create-b"; }

BarrierRun barrier_scenario(const std::string &data) {
  BarrierRun r;
  auto twice = [&](const std::string &key, const std::function<Call()> &send) {
    Call c = send();
    if (!c.ok()) {
      c = send();
    }
    r.acked[key] = c.ok();
    return c;
  };
  std::string doc;
  std::string layer;
  {
    JournalStack s(data);
    Call created = twice("bx-create", [&] { return s.call("document.create", create_payload("barrier"), "bx-create"); });
    if (!created.ok()) {
      return r;
    }
    doc = created.result()["document_id"];
    r.hashes[0] = state_hash(s, doc);
    const Json make = Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}});
    if (!twice("bx-layer", [&] { return s.commit(doc, 0, make, "bx-layer"); }).ok()) {
      return r;
    }
    r.hashes[1] = state_hash(s, doc);
    layer = s.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
    if (!twice("bx-fill", [&] { return s.commit(doc, 1, fill(layer, 10, 200), "bx-fill"); }).ok()) {
      return r;
    }
    r.hashes[2] = state_hash(s, doc);
    for (int attempt = 0; attempt < 2; ++attempt) {
      try {
        s.kernel.persistence().checkpoint(s.kernel.documents().find(doc));
        break;
      } catch (const std::exception &) {
      }
    }
    if (!twice("bx-after", [&] { return s.commit(doc, 2, fill(layer, 70, 30), "bx-after"); }).ok()) {
      return r;
    }
    r.hashes[3] = state_hash(s, doc);
    Call second = twice("bx-create-b", [&] { return s.call("document.create", create_payload("second"), "bx-create-b"); });
    if (second.ok()) {
      r.closed = second.result()["document_id"];
      if (!s.call("document.close", {{"document_id", r.closed}}).ok()) {
        (void)s.call("document.close", {{"document_id", r.closed}});
      }
    }
  }
  std::ofstream(data + "/journal/requests.log", std::ios::binary | std::ios::app) << "R1 300 00000000 {\"idemp";
  JournalStack s(data);
  Call rec = twice("bx-recover", [&] { return s.call("document.recover", {{"journal_id", doc}}, "bx-recover"); });
  if (!rec.ok()) {
    return r;
  }
  const std::string now = rec.result()["document_id"];
  if (twice("bx-final", [&] { return s.commit(now, 3, fill(layer, 120, 90), "bx-final"); }).ok()) {
    r.hashes[4] = state_hash(s, now);
  }
  return r;
}

void check_barrier_survivor(const std::string &data, const BarrierRun &run, const BarrierRun &ref, const std::string &what) {
  std::map<std::string, std::string> kept;
  for (int round = 0; round < 2; ++round) {
    JournalStack t(data);
    const Json list = journals(t);
    if (round == 0) {
      kept = kept_bytes(t, data);
    } else {
      std::string why;
      if (!kept_unchanged(kept, data, why)) {
        testing::report(__FILE__, __LINE__, what + ": " + why);
      }
    }
    for (const Json &k : list["health"]["kept_files"]) {
      const std::string reason = k.value("reason", "");
      if (reason != "temporary" && reason != "cut copy") {
        testing::report(__FILE__, __LINE__, what + ": kept " + k.dump());
      }
    }
    std::uint64_t acked_revision = 0;
    const std::uint64_t revisions[] = {0, 1, 2, 3, 0, 3, 4};
    for (std::size_t i = 0; i < std::size(kBarrierKeys); ++i) {
      const std::string key = kBarrierKeys[i];
      auto a = run.acked.find(key);
      const bool acked = a != run.acked.end() && a->second;
      const std::string st = status(t, key);
      const int records = logical_records(data, key);
      if (acked && st != "committed") {
        testing::report(__FILE__, __LINE__, what + ": " + key + " was acknowledged but reads " + st);
      }
      if (persists(key) && records != (st == "committed" ? 1 : 0)) {
        testing::report(__FILE__, __LINE__, what + ": " + key + " reads " + st + " with " + std::to_string(records) + " records");
      }
      if (acked && key != "bx-create-b" && key != "bx-recover") {
        acked_revision = std::max(acked_revision, revisions[i]);
      }
    }
    std::size_t found = 0;
    for (const Json &j : list["journals"]) {
      if (j.contains("damaged")) {
        testing::report(__FILE__, __LINE__, what + ": damaged journal " + j.dump().substr(0, 300));
      }
      if (j["journal_id"] == run.closed) {
        continue;
      }
      ++found;
      const std::uint64_t revision = j["revision"];
      if (revision < acked_revision) {
        testing::report(__FILE__, __LINE__, what + ": revision " + std::to_string(revision) + " after acknowledging " + std::to_string(acked_revision));
      }
      if (round == 1) {
        auto expected = ref.hashes.find(revision);
        if (expected == ref.hashes.end() || recovered_hash(t, j["journal_id"]) != expected->second) {
          testing::report(__FILE__, __LINE__, what + ": revision " + std::to_string(revision) + " differs from the uninterrupted run");
        }
      }
    }
    if (run.acked.count("bx-create") != 0 && run.acked.at("bx-create") && found != 1) {
      testing::report(__FILE__, __LINE__, what + ": " + std::to_string(found) + " journals for the document");
    }
  }
}

}

TEST(matrix_a_failure_at_each_directory_barrier_and_step_then_a_retry_and_a_power_cut_keeps_every_acknowledged_request) {
  const char *const kinds[] = {"dir.parent", "dir.sync", "journal.unlink", "truncate"};
  std::map<std::string, int> counts;
  BarrierRun ref;
  {
    test_support::TempDir root("editor-matrix-barrier-ref");
    test_support::disarm_faults();
    ref = barrier_scenario(root.path() + "/app");
    for (const char *k : kinds) {
      counts[k] = test_support::fault_hits(k);
    }
  }
  REQUIRE(ref.hashes.size() == 5);
  REQUIRE(counts["dir.parent"] >= 1);
  REQUIRE(counts["dir.sync"] >= 10);
  REQUIRE(counts["journal.unlink"] >= 3);
  REQUIRE(counts["truncate"] >= 1);
  int cases = 0;
  for (const char *kind : kinds) {
    // A failed folder sync may have reached the disk or not; the other steps fail before touching it.
    const bool either = std::string(kind) == "dir.sync";
    for (int nth = 1; nth <= counts[kind]; ++nth) {
      for (const FailedSync mode : {FailedSync::Lost, FailedSync::Persisted}) {
        if (!either && mode == FailedSync::Persisted) {
          continue;
        }
        const std::string what = std::string(kind) + "#" + std::to_string(nth) +
                                  (mode == FailedSync::Persisted ? " (sync reached the disk)" : "");
        test_support::TempDir root("editor-matrix-barrier");
        PowerCut cut(root.path());
        cut.ledger.set_failed_syncs(mode);
        BarrierRun run;
        {
          ArmedFault fault(kind, nth, FaultMode::Fail);
          run = barrier_scenario(root.path() + "/app");
          if (test_support::fault_hits(kind) < nth) {
            testing::report(__FILE__, __LINE__, what + ": the fault point was not reached");
            continue;
          }
        }
        for (const bool keep : {false, true}) {
          test_support::TempDir after("editor-matrix-barrier-cut");
          cut.ledger.materialise(after.path(), keep ? CutPlan::keep_all() : CutPlan::drop_all());
          check_barrier_survivor(after.path() + "/app", run, ref, what + (keep ? " (new names)" : " (synced only)"));
        }
        ++cases;
      }
    }
  }
  CHECK(cases >= 20);
}

// ---------------------------------------------------------------------------------------------------------------
// Row 5: power cuts that keep more than the synced state: a prefix of each unsynced append, unsynced names old or
// new one by one, and syncs that reported EIO but reached the disk anyway.

namespace {

struct NamedPlan {
  CutPlan plan;
  std::string name;
};

std::vector<NamedPlan> cut_plans() {
  auto with = [](std::function<bool(const std::string &)> names, std::function<std::size_t(const std::string &, std::size_t)> bytes) {
    CutPlan p;
    p.new_name = std::move(names);
    p.keep_bytes = std::move(bytes);
    return p;
  };
  auto all = [](const std::string &) { return true; };
  auto layouts = [](const std::string &rel) { return rel.find(".jman") != std::string::npos; };
  auto not_layouts = [](const std::string &rel) { return rel.find(".jman") == std::string::npos; };
  return {
      {CutPlan::drop_all(), "nothing unsynced"},
      {CutPlan::keep_all(), "everything written"},
      {with(all, [](const std::string &, std::size_t n) { return std::min<std::size_t>(n, 1); }), "one unsynced byte"},
      {with(all, [](const std::string &, std::size_t n) { return n / 2; }), "half the unsynced bytes"},
      {with(all, [](const std::string &, std::size_t n) { return n > 0 ? n - 1 : 0; }), "all but the last unsynced byte"},
      {CutPlan::names_only(all), "new names, no unsynced byte"},
      {CutPlan::names_only(layouts), "new layout names only"},
      {CutPlan::names_only(not_layouts), "new names except layouts"},
  };
}

// The states an uninterrupted run passes through, by revision.
struct CommitRef {
  std::map<std::uint64_t, std::string> hashes;
};

CommitRef commit_reference() {
  test_support::TempDir temp("editor-matrix-cut-ref");
  JournalStack s(temp.path());
  const Doc d = prepare(s, "cut", "mx-cut-create");
  CommitRef r;
  r.hashes[2] = state_hash(s, d.id);
  need(s.commit(d.id, 2, fill(d.layer, 70, 30), "mx-cut").ok(), "the reference commit failed");
  r.hashes[3] = state_hash(s, d.id);
  return r;
}

// After any cut of a run that sent commit "mx-cut" on revision 2 (acknowledged or not): the document is there at
// revision 2 or 3 with the pixels of that revision, the retry lands it exactly once, and after a checkpoint and two
// more starts the key still has one record and the state is the uninterrupted one.
void check_commit_survivor(const std::string &dir, const CommitRef &ref, bool acked, const std::string &what) {
  std::string doc;
  std::uint64_t revision = 0;
  std::map<std::string, std::string> kept;
  {
    JournalStack t(dir);
    const Json list = journals(t);
    kept = kept_bytes(t, dir);
    if (list["journals"].size() != 1) {
      testing::report(__FILE__, __LINE__, what + ": " + list.dump().substr(0, 400));
      return;
    }
    const Json &j = list["journals"][0];
    if (j.contains("damaged")) {
      testing::report(__FILE__, __LINE__, what + ": damaged " + j.dump().substr(0, 300));
    }
    revision = j["revision"];
    if (revision != 2 && revision != 3) {
      testing::report(__FILE__, __LINE__, what + ": revision " + std::to_string(revision));
      return;
    }
    if (acked && revision != 3) {
      testing::report(__FILE__, __LINE__, what + ": the acknowledged commit was lost");
    }
    const std::string st = status(t, "mx-cut");
    if (revision == 3 ? st != "committed" : (st == "committed" || st == "in_progress")) {
      testing::report(__FILE__, __LINE__, what + ": revision " + std::to_string(revision) + " but the key reads " + st);
    }
    CHECK_EQ(logical_records(dir, "mx-cut"), revision == 3 ? 1 : 0);
    Call rec = t.call("document.recover", {{"journal_id", j["journal_id"]}});
    REQUIRE(rec.ok());
    doc = rec.result()["document_id"];
    if (state_hash(t, doc) != ref.hashes.at(revision)) {
      testing::report(__FILE__, __LINE__, what + ": revision " + std::to_string(revision) + " differs from the uninterrupted run");
    }
    const std::string layer = t.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
    Call retry = t.commit(doc, 2, fill(layer, 70, 30), "mx-cut");
    if (!retry.ok() || retry.result().value("revision", std::uint64_t{0}) != 3 ||
        retry.response.value("replayed", false) != (revision == 3)) {
      testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump().substr(0, 300));
    }
    t.kernel.persistence().checkpoint(t.kernel.documents().find(doc));
  }
  for (int round = 0; round < 2; ++round) {
    JournalStack t(dir);
    std::string why;
    if (!kept_unchanged(kept, dir, why)) {
      testing::report(__FILE__, __LINE__, what + ": " + why);
    }
    CHECK_EQ(status(t, "mx-cut"), std::string("committed"));
    CHECK_EQ(logical_records(dir, "mx-cut"), 1);
    CHECK_EQ(logical_records(dir, "mx-cut-create"), 1);
    const Json list = journals(t);
    REQUIRE(list["journals"].size() == 1);
    CHECK_EQ(list["journals"][0]["revision"].get<std::uint64_t>(), std::uint64_t{3});
    if (round == 1 && recovered_hash(t, list["journals"][0]["journal_id"]) != ref.hashes.at(3)) {
      testing::report(__FILE__, __LINE__, what + ": the final state differs from the uninterrupted run");
    }
  }
}

}

TEST(matrix_each_commit_kill_point_under_every_cut_plan_applies_the_commit_once) {
  const CommitRef ref = commit_reference();
  const char *const points[] = {"pack.mid_write", "pack.synced", "wal.mid_write", "wal.written",
                                "wal.synced",     "commit.published", "reply.before"};
  int cases = 0;
  for (const char *point : points) {
    const bool acked_point = std::string(point) == "wal.synced" || std::string(point) == "commit.published" ||
                             std::string(point) == "reply.before";
    test_support::TempDir temp("editor-matrix-cut");
    PowerCut cut(temp.path());
    const int exit = run_child([&] {
      JournalStack s(temp.path());
      const Doc d = prepare(s, "cut", "mx-cut-create");
      test_support::arm_fault(point, 1, FaultMode::Exit);
      (void)s.commit(d.id, 2, fill(d.layer, 70, 30), "mx-cut");
    });
    if (!killed(exit, point, __FILE__, __LINE__)) {
      continue;
    }
    for (const NamedPlan &p : cut_plans()) {
      test_support::TempDir after("editor-matrix-cut-after");
      cut.ledger.materialise(after.path(), p.plan);
      check_commit_survivor(after.path(), ref, acked_point, std::string(point) + " (" + p.name + ")");
      ++cases;
    }
  }
  CHECK_EQ(cases, 7 * 8);
}

TEST(matrix_each_create_kill_point_under_every_cut_plan_makes_one_document) {
  std::string reference;
  {
    test_support::TempDir temp("editor-matrix-create-ref");
    JournalStack s(temp.path());
    Call made = s.call("document.create", create_payload("cut"), "mx-cut-create");
    REQUIRE(made.ok());
    reference = state_hash(s, made.result()["document_id"]);
  }
  const char *const points[] = {"reserve.synced", "log.created", "manifest.temp", "manifest.linked", "manifest.published",
                                "wal.mid_write",  "wal.written", "wal.synced",    "reply.before"};
  int cases = 0;
  for (const char *point : points) {
    const bool acked_point = std::string(point) == "wal.synced" || std::string(point) == "reply.before";
    test_support::TempDir temp("editor-matrix-create");
    PowerCut cut(temp.path());
    const int exit = run_child([&] {
      JournalStack s(temp.path());
      test_support::arm_fault(point, 1, FaultMode::Exit);
      (void)s.call("document.create", create_payload("cut"), "mx-cut-create");
    });
    if (!killed(exit, point, __FILE__, __LINE__)) {
      continue;
    }
    for (const NamedPlan &p : cut_plans()) {
      const std::string what = std::string(point) + " (" + p.name + ")";
      test_support::TempDir after("editor-matrix-create-after");
      cut.ledger.materialise(after.path(), p.plan);
      std::map<std::string, std::string> kept;
      std::string made;
      {
        JournalStack t(after.path());
        kept = kept_bytes(t, after.path());
        const Json list = journals(t);
        const std::string st = status(t, "mx-cut-create");
        const std::size_t count = list["journals"].size();
        if (count > 1 || (count == 1) != (st == "committed") || (acked_point && st != "committed")) {
          testing::report(__FILE__, __LINE__, what + ": the key reads " + st + " with " + list.dump().substr(0, 300));
        }
        for (const Json &k : list["health"]["kept_files"]) {
          if (k.value("reason", "") != "temporary") {
            testing::report(__FILE__, __LINE__, what + ": kept " + k.dump());
          }
        }
        Call retry = t.call("document.create", create_payload("cut"), "mx-cut-create");
        if (!retry.ok() || retry.response.value("replayed", false) != (st == "committed")) {
          testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump().substr(0, 300));
          continue;
        }
        made = retry.result()["document_id"];
        // A replayed create answers with the document the cut kept, which stays closed until it is recovered.
        const std::string now = st == "committed" ? recovered_hash(t, made) : state_hash(t, made);
        if (now != reference) {
          testing::report(__FILE__, __LINE__, what + ": the document differs from an uninterrupted create");
        }
      }
      for (int round = 0; round < 2; ++round) {
        JournalStack t(after.path());
        std::string why;
        if (!kept_unchanged(kept, after.path(), why)) {
          testing::report(__FILE__, __LINE__, what + ": " + why);
        }
        const Json list = journals(t);
        CHECK_EQ(list["journals"].size(), std::size_t{1});
        CHECK_EQ(status(t, "mx-cut-create"), std::string("committed"));
        CHECK_EQ(logical_records(after.path(), "mx-cut-create"), 1);
        if (round == 1 && recovered_hash(t, made) != reference) {
          testing::report(__FILE__, __LINE__, what + ": the recovered document differs from an uninterrupted create");
        }
      }
      ++cases;
    }
  }
  CHECK_EQ(cases, 9 * 8);
}

// An fsync that reports EIO may or may not have put the record on disk. When the rollback succeeds the commit was
// not made either way; when it fails too, the document turns read-only and the record's fate is whatever the disk
// kept, which the next start and the retry have to settle to exactly one commit.
TEST(matrix_a_log_sync_that_fails_after_reaching_the_disk_or_not_settles_to_one_commit) {
  const CommitRef ref = commit_reference();
  for (const FailedSync mode : {FailedSync::Lost, FailedSync::Persisted}) {
    for (const bool rollback_fails : {false, true}) {
      const std::string what = std::string(mode == FailedSync::Persisted ? "sync reached the disk" : "sync lost") +
                               (rollback_fails ? ", rollback failed" : ", rolled back");
      for (const NamedPlan &p : {cut_plans()[0], cut_plans()[1]}) {
        test_support::TempDir temp("editor-matrix-eio");
        PowerCut cut(temp.path());
        cut.ledger.set_failed_syncs(mode);
        {
          JournalStack s(temp.path());
          const Doc d = prepare(s, "cut", "mx-cut-create");
          Call c;
          {
            ArmedFault sync("wal.fsync", 1, FaultMode::Fail);
            std::unique_ptr<ArmedFault> rollback;
            if (rollback_fails) {
              rollback = std::make_unique<ArmedFault>("wal.rollback", 1, FaultMode::Fail);
            }
            c = s.commit(d.id, 2, fill(d.layer, 70, 30), "mx-cut");
            CHECK_EQ(test_support::fault_hits("wal.fsync"), 1);
          }
          CHECK(!c.ok());
          CHECK_EQ(outcome(c), std::string(rollback_fails ? "unknown" : "not_committed"));
          CHECK_EQ(s.journal.broken(d.id), rollback_fails);
          // A power cut while this worker still runs, before anything later syncs the log again.
          test_support::TempDir now("editor-matrix-eio-now");
          cut.ledger.materialise(now.path(), p.plan);
          JournalStack t(now.path());
          const Json list = journals(t)["journals"];
          REQUIRE(list.size() == 1);
          const std::uint64_t got = list[0]["revision"].get<std::uint64_t>();
          // Settled as not committed: a power cut must not bring it back. Unknown: the cut shows which way the
          // failed sync went, the commit when it reached the disk (or every unsynced byte stayed), else not.
          const bool kept_bytes_plan = p.name == cut_plans()[1].name;
          const std::uint64_t expected =
              !rollback_fails ? 2 : (mode == FailedSync::Persisted || kept_bytes_plan ? 3 : 2);
          if (got != expected) {
            testing::report(__FILE__, __LINE__, what + " (" + p.name + "): a cut now recovers revision " +
                                                    std::to_string(got) + ", expected " + std::to_string(expected));
          }
        }
        test_support::TempDir after("editor-matrix-eio-after");
        cut.ledger.materialise(after.path(), p.plan);
        check_commit_survivor(after.path(), ref, false, what + " (" + p.name + ")");
      }
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Declared gaps closed in M460.

// Gap: a layout could be linked before the names of the new files it lists were on disk, so a power cut that kept
// the layout's name and lost theirs left a layout naming missing files.
TEST(matrix_each_checkpoint_kill_point_under_every_cut_plan_keeps_the_acknowledged_state) {
  const CommitRef ref = commit_reference();
  const std::pair<const char *, int> points[] = {
      {"manifest.temp", 1},      {"manifest.linked", 1}, {"manifest.published", 1}, {"checkpoint.temp", 1},
      {"manifest.linked", 2},    {"manifest.published", 2}, {"checkpoint.installed", 1}, {"gc.unlinked", 1},
      {"checkpoint.retired", 1},
  };
  int cases = 0;
  for (const auto &point : points) {
    const std::string at = std::string(point.first) + "#" + std::to_string(point.second);
    test_support::TempDir temp("editor-matrix-checkpoint");
    PowerCut cut(temp.path());
    const int exit = run_child([&] {
      JournalStack s(temp.path());
      const Doc d = prepare(s, "cut", "mx-cut-create");
      need(s.commit(d.id, 2, fill(d.layer, 70, 30), "mx-cut").ok(), "the commit failed");
      test_support::arm_fault(point.first, point.second, FaultMode::Exit);
      s.kernel.persistence().checkpoint(s.kernel.documents().find(d.id));
    });
    if (!killed(exit, at, __FILE__, __LINE__)) {
      continue;
    }
    for (const NamedPlan &p : cut_plans()) {
      test_support::TempDir after("editor-matrix-checkpoint-after");
      cut.ledger.materialise(after.path(), p.plan);
      const std::string what = at + " (" + p.name + ")";
      {
        JournalStack t(after.path());
        const Json health = journals(t)["health"];
        // A kill after the checkpoint log is written and before a layout naming it is on disk leaves that log
        // unnamed; like every file no layout names, it is kept and reported (§6.116), never removed by a start.
        const bool unpublished = at == "checkpoint.temp#1" || at == "manifest.linked#2";
        for (const Json &k : health["kept_files"]) {
          const std::string reason = k.value("reason", "");
          const std::string name = k.value("name", "");
          const bool checkpoint_log = name.find(".3.") != std::string::npos;
          if (reason != "temporary" && !(unpublished && reason == "unreferenced" && checkpoint_log)) {
            testing::report(__FILE__, __LINE__, what + ": kept " + k.dump());
          }
        }
      }
      check_commit_survivor(after.path(), ref, true, what);
      ++cases;
    }
  }
  CHECK_EQ(cases, 9 * 8);
}

namespace {

// The request-log lines that carry `key`.
std::vector<std::size_t> lines_with(const std::string &text, const std::string &key) {
  std::vector<std::size_t> out;
  const std::string needle = "\"idempotency_key\":\"" + key + "\"";
  std::size_t start = 0;
  while (start < text.size()) {
    std::size_t end = text.find('\n', start);
    end = end == std::string::npos ? text.size() : end + 1;
    if (text.compare(start, 3, "R1 ") == 0 && text.substr(start, end - start).find(needle) != std::string::npos) {
      out.push_back(start);
    }
    start = end;
  }
  return out;
}

enum class Damage { Checksum, KeyName };

// Damages every request-log line that carries `key`: a wrong checksum (the key still reads), or a checksum and a
// field name both wrong (no key can be read from the line).
void damage_key_lines(const std::string &dir, const std::string &key, Damage how) {
  const std::string path = journal_dir(dir) + "/requests.log";
  std::string text = test_support::file_text(path);
  const std::vector<std::size_t> at = lines_with(text, key);
  need(!at.empty(), "no request-log line carries " + key);
  for (const std::size_t start : at) {
    const std::size_t crc = text.find(' ', start + 3) + 1;
    text[crc] = text[crc] == '0' ? '1' : '0';
    if (how == Damage::KeyName) {
      const std::size_t name = text.find("\"idempotency_key\"", crc);
      text[name + 1] = 'X';
    }
  }
  std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

std::size_t files_in(const std::string &dir) {
  std::size_t n = 0;
  std::error_code ec;
  for (auto it = std::filesystem::directory_iterator(journal_dir(dir), ec); it != std::filesystem::directory_iterator(); ++it) {
    ++n;
  }
  return n;
}

}

// Gap: a request-log line with a bad checksum, and a log whose layout is missing, read as absent, so a retry ran
// the request again. Now the key reads uncertain; a line whose key cannot be read makes every unseen key
// uncertain.
TEST(matrix_a_damaged_request_line_or_a_log_without_its_layout_makes_the_key_uncertain) {
  for (const Damage how : {Damage::Checksum, Damage::KeyName}) {
    const std::string what = how == Damage::Checksum ? "checksum" : "key name";
    test_support::TempDir temp("editor-matrix-damaged-line");
    {
      JournalStack s(temp.path());
      const Doc d = prepare(s, "closed", "g4-create");
      CHECK(s.call("document.close", {{"document_id", d.id}}).ok());
      CHECK_EQ(status(s, "g4-create"), std::string("committed"));
    }
    damage_key_lines(temp.path(), "g4-create", how);
    for (int round = 0; round < 2; ++round) {
      JournalStack t(temp.path());
      CHECK_EQ(journals(t)["health"].value("request_log", ""), std::string("damaged"));
      const std::string st = status(t, "g4-create");
      const std::string unseen = status(t, "g4-never-sent");
      if (st != "uncertain") {
        testing::report(__FILE__, __LINE__, what + ": the damaged key reads " + st);
      }
      CHECK_EQ(unseen, std::string(how == Damage::Checksum ? "unknown" : "uncertain"));
      if (how == Damage::Checksum) {
        const std::size_t before = journals(t)["journals"].size();
        Call retry = t.call("document.create", create_payload("closed"), "g4-create");
        if (retry.ok() || outcome(retry) != "unknown") {
          testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump().substr(0, 300));
        }
        CHECK_EQ(journals(t)["journals"].size(), before);
      }
    }
  }
  // A keyed create whose layout file is gone: its log keeps its bytes, and the key is not proven absent.
  test_support::TempDir temp("editor-matrix-no-layout");
  std::string uuid;
  {
    JournalStack s(temp.path());
    const Doc d = prepare(s, "orphan", "g4-orphan");
    uuid = test_support::journal_for(journal_dir(temp.path()), d.id).uuid;
  }
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(journal_dir(temp.path()), ec)) {
    const std::string name = e.path().filename().string();
    if (name.compare(0, uuid.size(), uuid) == 0 && name.find(".jman") != std::string::npos) {
      std::filesystem::remove(e.path());
    }
  }
  std::map<std::string, std::string> kept;
  for (int round = 0; round < 2; ++round) {
    JournalStack t(temp.path());
    if (round == 0) {
      kept = kept_bytes(t, temp.path());
      CHECK(!kept.empty());
    } else {
      std::string why;
      if (!kept_unchanged(kept, temp.path(), why)) {
        testing::report(__FILE__, __LINE__, "orphan: " + why);
      }
    }
    const std::string st = status(t, "g4-orphan");
    if (st != "uncertain") {
      testing::report(__FILE__, __LINE__, "a keyed create whose layout is gone reads " + st);
    }
    const std::size_t files = files_in(temp.path());
    Call retry = t.call("document.create", create_payload("orphan"), "g4-orphan");
    if (retry.ok()) {
      testing::report(__FILE__, __LINE__, "a keyed create whose layout is gone ran again: " + retry.response.dump().substr(0, 300));
    }
    CHECK_EQ(files_in(temp.path()), files);
    CHECK(journals(t)["journals"].empty());
  }
}

// Gap: a recovery folder that cannot be listed read as empty: no journals, every key absent, and new documents
// could reuse ids. Now the start refuses every journaled write and says why, until the folder can be read.
TEST(matrix_an_unreadable_recovery_folder_refuses_writes_and_says_so) {
  for (const bool permission : {true, false}) {
    const std::string what = permission ? "no read permission" : "listing fails";
    test_support::TempDir temp("editor-matrix-unreadable");
    std::string doc;
    {
      JournalStack s(temp.path());
      doc = prepare(s, "kept", "g2-create").id;
    }
    const std::string dir = journal_dir(temp.path());
    const std::size_t files = files_in(temp.path());
    {
      std::unique_ptr<ArmedFault> listing;
      if (permission) {
        REQUIRE(::chmod(dir.c_str(), 0300) == 0);
      } else {
        listing = std::make_unique<ArmedFault>("dir.list", 1, FaultMode::Fail);
      }
      JournalStack t(temp.path());
      const Json list = journals(t);
      if (list["health"].value("directory", "").empty() || list["health"].value("status", "") == "ok") {
        testing::report(__FILE__, __LINE__, what + ": the health does not say the folder is unreadable: " + list["health"].dump());
      }
      CHECK(list["journals"].empty());
      CHECK_EQ(status(t, "g2-create"), std::string("uncertain"));
      CHECK_EQ(status(t, "g2-never-sent"), std::string("uncertain"));
      Call created = t.call("document.create", create_payload("new"), "g2-new");
      if (created.ok()) {
        testing::report(__FILE__, __LINE__, what + ": a keyed create went through: " + created.response.dump().substr(0, 200));
      }
      Call unkeyed = t.call("document.create", create_payload("new"));
      if (unkeyed.ok()) {
        testing::report(__FILE__, __LINE__, what + ": an unkeyed create went through");
      }
      CHECK(::chmod(dir.c_str(), 0700) == 0);
      CHECK_EQ(files_in(temp.path()), files);
    }
    test_support::disarm_faults();
    JournalStack t(temp.path());
    const Json list = journals(t);
    CHECK(listed(list, doc) != nullptr);
    CHECK_EQ(list["health"].value("status", ""), std::string("ok"));
    CHECK_EQ(status(t, "g2-create"), std::string("committed"));
    CHECK_EQ(status(t, "g2-new"), std::string("unknown"));
    Call fresh = t.call("document.create", create_payload("new"), "g2-new");
    REQUIRE(fresh.ok());
    CHECK(fresh.result()["document_id"] != doc);
  }
}

// Gap: marking a document read-only after its layout could not be synced allocated, so running out of memory
// there left the document writable with its layout's fate unknown. Each run fails the k-th allocation after the
// failed sync, from the first one on, until a failure lands past the checkpoint's own failure handling (in the
// commit's reply, which has its own rules) or no allocation is left to fail.
TEST(matrix_a_layout_sync_failure_marks_the_document_read_only_even_without_memory) {
  const CommitRef ref = commit_reference();
  enum Exit { ReadOnly = 0, Writable = 5, NotFired = 6, CommitFailed = 7 };
  std::size_t covered = 0;
  for (std::size_t skip = 0; skip < 64; ++skip) {
    const std::string what = "allocation " + std::to_string(skip);
    test_support::TempDir temp("editor-matrix-broken-oom");
    PowerCut cut(temp.path());
    const int exit = run_child([&] {
      JournalStack s(temp.path());
      const Doc d = prepare(s, "cut", "mx-cut-create");
      s.kernel.persistence().set_compaction(1, 0.0, 2.0);
      Call c;
      bool fired = false;
      {
        ArmedFault sync("manifest.dir_sync", 1, FaultMode::FailOom, skip);
        c = s.commit(d.id, 2, fill(d.layer, 70, 30), "mx-cut");
        fired = test_support::allocation_failure_fired();
      }
      s.settle(d.id);
      int code = !fired ? NotFired : !c.ok() ? CommitFailed : ReadOnly;
      if (code == ReadOnly && (!s.journal.broken(d.id) ||
                               s.commit(d.id, 3, fill(d.layer, 10, 10), "mx-cut-later").code() != "PERMISSION_DENIED")) {
        code = Writable;
      }
      std::fflush(nullptr);
      _exit(code);
    });
    if (exit == Writable) {
      testing::report(__FILE__, __LINE__, what + ": the document is still writable after its layout sync failed");
    } else if (exit == CommitFailed) {
      testing::report(__FILE__, __LINE__, what + ": the acknowledged commit failed");
    } else if (exit != ReadOnly && exit != NotFired) {
      // The failure reached the reply of the commit, past the checkpoint (a JSON tree destroyed while unwinding
      // ends the process; docs/native.md §6.121 declares it).
      break;
    }
    for (const NamedPlan &p : {cut_plans()[0], cut_plans()[1]}) {
      test_support::TempDir after("editor-matrix-broken-oom-after");
      cut.ledger.materialise(after.path(), p.plan);
      check_commit_survivor(after.path(), ref, true, what + " (" + p.name + ")");
    }
    if (exit == NotFired) {
      break;
    }
    ++covered;
  }
  CHECK(covered >= 8);
}

// Gap: a recovery that attached to the document an earlier recovery made, under a new key, was known only to the
// running worker, so after a restart the key read unknown and could run again or be reused for something else.
TEST(matrix_an_attach_under_a_new_key_is_answered_after_restarts) {
  test_support::TempDir temp("editor-matrix-attach");
  std::string from;
  std::string to;
  {
    JournalStack s(temp.path());
    from = prepare(s, "attach").id;
  }
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", from}}, "g6-first");
    REQUIRE(rec.ok());
    to = rec.result()["document_id"];
  }
  {
    JournalStack s(temp.path());
    Call again = s.call("document.recover", {{"journal_id", from}}, "g6-second");
    REQUIRE(again.ok());
    CHECK(again.result()["recovery"].value("attached", false));
    CHECK_EQ(again.result()["document_id"].get<std::string>(), to);
  }
  const std::size_t records = test_support::journal_records(journal_dir(temp.path()), to).size();
  for (int round = 0; round < 2; ++round) {
    JournalStack s(temp.path());
    const std::string st = status(s, "g6-second");
    if (st != "committed") {
      testing::report(__FILE__, __LINE__, "round " + std::to_string(round) + ": the attach key reads " + st);
    }
    CHECK_EQ(journals(s)["journals"].size(), std::size_t{1});
    Call other = s.call("document.create", create_payload("other"), "g6-second");
    CHECK_EQ(other.code(), std::string("IDEMPOTENCY_CONFLICT"));
    CHECK_EQ(journals(s)["journals"].size(), std::size_t{1});
    // A committed recovery answers its retry by attaching again, which writes no record.
    Call retry = s.call("document.recover", {{"journal_id", from}}, "g6-second");
    if (!retry.ok() || retry.result().value("document_id", "") != to || !retry.result()["recovery"].value("attached", false)) {
      testing::report(__FILE__, __LINE__, "the attach retry answered " + retry.response.dump().substr(0, 300));
    }
  }
  CHECK_EQ(test_support::journal_records(journal_dir(temp.path()), to).size(), records);
}

TEST(matrix_an_attach_to_a_document_already_open_is_answered_after_restarts) {
  test_support::TempDir temp("editor-matrix-attach-open");
  std::string from;
  std::string to;
  {
    JournalStack s(temp.path());
    from = prepare(s, "attach-open").id;
  }
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", from}}, "g7-first");
    REQUIRE(rec.ok());
    to = rec.result()["document_id"];
    // The recovered document is open, so this answer comes from the open document and writes no journal record.
    Call open = s.call("document.recover", {{"journal_id", from}}, "g7-open");
    REQUIRE(open.ok());
    CHECK(open.result()["recovery"].value("already_open", false));
    CHECK_EQ(open.result()["document_id"].get<std::string>(), to);
  }
  for (int round = 0; round < 2; ++round) {
    JournalStack s(temp.path());
    const std::string st = status(s, "g7-open");
    if (st != "committed") {
      testing::report(__FILE__, __LINE__, "round " + std::to_string(round) + ": the key of the open attach reads " + st);
    }
    Call other = s.call("document.create", create_payload("other"), "g7-open");
    CHECK_EQ(other.code(), std::string("IDEMPOTENCY_CONFLICT"));
    CHECK_EQ(journals(s)["journals"].size(), std::size_t{1});
  }
}

// A truncated recovery opens the valid prefix of a layout that does not read whole. Until a layout reads whole,
// whatever an older layout of the same journal names may be the only copy of some edits, so it stays, byte for
// byte, through the recovery and the starts after it.
TEST(matrix_a_truncated_recovery_keeps_the_files_older_layouts_name) {
  test_support::TempDir temp("editor-matrix-older-kept");
  const std::string dir = temp.path();
  std::string first;
  {
    JournalStack s(dir);
    first = prepare(s, "older").id;
  }
  const std::string uuid = test_support::journal_for(journal_dir(dir), first).uuid;
  REQUIRE(!uuid.empty());
  const int exit = run_child([&] {
    JournalStack s(dir);
    Call rec = s.call("document.recover", {{"journal_id", first}}, "ok-recover-1");
    need(rec.ok(), "recover failed");
    const std::string id = rec.result()["document_id"];
    const std::string layer = rec.result()["nodes"][1]["id"];
    need(s.commit(id, 2, fill(layer, 80, 60), "ok-fill-1").ok(), "commit failed");
    test_support::arm_fault("checkpoint.installed", 1, FaultMode::Exit);
    s.kernel.persistence().checkpoint(s.kernel.documents().find(id));
  });
  REQUIRE(killed(exit, "the checkpoint", __FILE__, __LINE__));
  test_support::TempDir saved("editor-matrix-older-saved");
  copy_tree(journal_dir(dir), saved.path());
  std::string id;
  {
    JournalStack s(dir);
    const Json list = journals(s);
    REQUIRE(list["journals"].size() == 1);
    Call rec = s.call("document.recover", {{"journal_id", list["journals"][0]["journal_id"]}}, "ok-recover-2");
    REQUIRE(rec.ok());
    id = rec.result()["document_id"];
    const std::string layer = rec.result()["nodes"][1]["id"];
    const std::uint64_t rev = rec.result()["revision"];
    REQUIRE(s.commit(id, rev, fill(layer, 30, 90), "ok-fill-2").ok());
    REQUIRE(s.commit(id, rev + 1, fill(layer, 50, 120), "ok-fill-3").ok());
  }
  // The older layouts come back as a start that never collected them would have left them.
  restore_missing(saved.path(), dir, uuid);
  const std::string log = test_support::tail_log(journal_dir(dir), id);
  REQUIRE(!log.empty());
  {
    std::string text = test_support::file_text(log);
    const std::size_t last = text.rfind("\nR1 ");
    REQUIRE(last != std::string::npos);
    text[last + 40] = static_cast<char>(text[last + 40] ^ 0x01);
    std::ofstream(log, std::ios::binary | std::ios::trunc) << text;
  }
  std::map<std::string, std::string> before;
  std::error_code ec;
  std::size_t older = 0;
  for (const auto &e : std::filesystem::directory_iterator(journal_dir(dir), ec)) {
    const std::string name = e.path().filename().string();
    if (name.compare(0, uuid.size(), uuid) != 0) {
      continue;
    }
    if (name.size() > 5 && name.compare(name.size() - 5, 5, ".jman") == 0) {
      ++older;
      continue;
    }
    before[name] = test_support::file_text(e.path().string());
  }
  // Two older layouts (the one before the checkpoint and the checkpoint's) and the damaged current one.
  REQUIRE(older >= 3);
  auto check_kept = [&](const std::string &when) {
    for (const auto &kv : before) {
      const std::string path = journal_dir(dir) + "/" + kv.first;
      if (!exists(path)) {
        testing::report(__FILE__, __LINE__, when + ": " + kv.first + " was removed");
      } else if (test_support::file_text(path) != kv.second) {
        testing::report(__FILE__, __LINE__, when + ": " + kv.first + " changed");
      }
    }
  };
  {
    JournalStack s(dir);
    check_kept("after the start that found the damage");
    const Json list = journals(s);
    REQUIRE(list["journals"].size() == 1);
    CHECK(list["journals"][0].contains("damaged"));
    Call rec = s.call("document.recover", {{"journal_id", list["journals"][0]["journal_id"]}, {"truncate_corrupt", true}});
    REQUIRE(rec.ok());
    CHECK(rec.result()["recovery"].value("stopped_early", false));
    check_kept("after the truncated recovery");
  }
  for (int round = 0; round < 2; ++round) {
    JournalStack s(dir);
    check_kept("after start " + std::to_string(round + 1));
  }
}

// A recover killed after its record reached the log, whose new layout is then lost while the older layout of the
// same journal survives: the log the lost layout named is the only trace of the recovery, so the key is uncertain,
// and a retry under it does not recover the journal a second time.
TEST(matrix_a_recovery_log_without_its_layout_beside_an_older_layout_makes_the_key_uncertain) {
  test_support::TempDir temp("editor-matrix-orphan-older");
  const std::string dir = temp.path();
  std::string from;
  {
    JournalStack s(dir);
    from = prepare(s, "orphan-older").id;
  }
  const std::string uuid = test_support::journal_for(journal_dir(dir), from).uuid;
  REQUIRE(!uuid.empty());
  std::set<std::string> before;
  for (const auto &e : std::filesystem::directory_iterator(journal_dir(dir))) {
    before.insert(e.path().filename().string());
  }
  const int exit = run_child([&] {
    JournalStack s(dir);
    test_support::arm_fault("wal.synced", 1, FaultMode::Exit);
    (void)s.call("document.recover", {{"journal_id", from}}, "oo-recover");
  });
  REQUIRE(killed(exit, "the recover after its record", __FILE__, __LINE__));
  std::size_t lost = 0;
  for (const auto &e : std::filesystem::directory_iterator(journal_dir(dir))) {
    const std::string name = e.path().filename().string();
    if (before.count(name) == 0 && name.size() > 5 && name.compare(name.size() - 5, 5, ".jman") == 0) {
      std::filesystem::remove(e.path());
      ++lost;
    }
  }
  REQUIRE(lost == 1);
  for (int round = 0; round < 2; ++round) {
    JournalStack s(dir);
    const std::string st = status(s, "oo-recover");
    if (st != "uncertain") {
      testing::report(__FILE__, __LINE__, "round " + std::to_string(round) + ": the recover key reads " + st);
    }
    Call retry = s.call("document.recover", {{"journal_id", from}}, "oo-recover");
    if (retry.ok()) {
      testing::report(__FILE__, __LINE__, "the retry recovered the journal again: " + retry.response.dump().substr(0, 200));
    }
  }
}

// The last request-log line is whole but fails its checksum (a flipped digit, not a cut-short append): it is
// damage, so its key is uncertain and the line stays where it is, never cut off as an unfinished write.
TEST(matrix_a_whole_last_request_line_that_fails_its_checksum_is_damage_not_a_torn_write) {
  test_support::TempDir temp("editor-matrix-eof-crc");
  const std::string dir = temp.path();
  std::string from;
  {
    JournalStack s(dir);
    from = prepare(s, "eof").id;
  }
  {
    JournalStack s(dir);
    REQUIRE(s.call("document.recover", {{"journal_id", from}}, "eof-first").ok());
  }
  {
    JournalStack s(dir);
    Call attach = s.call("document.recover", {{"journal_id", from}}, "eof-attach");
    REQUIRE(attach.ok());
    REQUIRE(attach.result()["recovery"].value("attached", false));
  }
  const std::string log = journal_dir(dir) + "/requests.log";
  std::string text = test_support::file_text(log);
  REQUIRE(text.size() > 2 && text.back() == '\n');
  const std::size_t last = text.rfind("\nR1 ", text.size() - 2);
  REQUIRE(last != std::string::npos);
  REQUIRE(text.find("eof-attach", last) != std::string::npos);
  const std::size_t crc = text.find(' ', last + 4) + 1;
  text[crc] = text[crc] == '0' ? '1' : '0';
  std::ofstream(log, std::ios::binary | std::ios::trunc) << text;
  for (int round = 0; round < 2; ++round) {
    JournalStack s(dir);
    const std::string st = status(s, "eof-attach");
    if (st != "uncertain") {
      testing::report(__FILE__, __LINE__, "round " + std::to_string(round) + ": the key of the damaged last line reads " + st);
    }
    CHECK_EQ(journals(s)["health"].value("request_log", ""), std::string("damaged"));
    CHECK(test_support::file_text(log).compare(0, text.size(), text) == 0);
  }
}

// A start finds an unfinished last request-log record and cannot make its copy durable (the folder sync after the
// copy fails). The next record must not cut the unfinished bytes off before a copy of them is on disk: after a
// power cut they are still in a `.cut` file.
TEST(matrix_an_unfinished_request_record_whose_copy_was_not_synced_is_copied_again_before_it_is_cut) {
  test_support::TempDir temp("editor-matrix-cut-copy");
  const std::string dir = temp.path();
  {
    JournalStack s(dir);
    (void)prepare(s, "cut", "cc-create");
  }
  const std::string log = journal_dir(dir) + "/requests.log";
  const std::string torn = "R1 64 0badf00d {\"kind\":\"reserve\",\"key\":\"cc-";
  std::ofstream(log, std::ios::binary | std::ios::app) << torn;
  PowerCut cut(dir);
  // The first folder sync is the start's own; the second is the one after the copy of the unfinished bytes.
  test_support::arm_fault("dir.sync", 2, FaultMode::Fail);
  JournalStack s(dir);
  CHECK(test_support::fault_hits("dir.sync") >= 2);
  test_support::disarm_faults();
  REQUIRE(journals(s)["health"].value("request_log", "") == "unsealed");
  Call next = s.call("document.create", create_payload("after"), "cc-after");
  CHECK(next.ok());
  const std::string after = cut.survivor();
  bool copied = false;
  for (const auto &e : std::filesystem::directory_iterator(journal_dir(after))) {
    const std::string name = e.path().filename().string();
    copied = copied || (name.rfind("requests.log.cut-", 0) == 0 && test_support::file_text(e.path().string()) == torn);
  }
  if (!copied) {
    testing::report(__FILE__, __LINE__, "the unfinished request bytes were cut off with no durable copy");
  }
}

// A checkpoint is killed after its layout is linked but before the folder holding the new name is synced. The next
// start cannot sync the folder either, so the new layout may still vanish with a power cut: that start must remove
// nothing the older layout needs. The power goes right after each removal the start makes in turn (none, once
// fixed), and every cut then recovers the acknowledged state.
TEST(matrix_a_start_that_cannot_sync_the_folder_removes_nothing_a_lost_layout_would_need) {
  std::string reference;
  auto edit = [](JournalStack &s, const std::string &first) {
    Call rec = s.call("document.recover", {{"journal_id", first}});
    need(rec.ok(), "recover failed");
    const std::string id = rec.result()["document_id"];
    const std::string layer = rec.result()["nodes"][1]["id"];
    need(s.commit(id, 2, fill(layer, 80, 60), "su-fill").ok(), "commit failed");
    return id;
  };
  int removals = 0;
  for (int nth = 1; nth <= 16; ++nth) {
    test_support::TempDir temp("editor-matrix-start-unsynced");
    const std::string dir = temp.path();
    std::string first;
    {
      JournalStack s(dir);
      first = prepare(s, "unsynced").id;
    }
    if (reference.empty()) {
      test_support::TempDir ref("editor-matrix-start-unsynced-ref");
      copy_tree(dir, ref.path());
      {
        JournalStack s(ref.path());
        const std::string id = edit(s, first);
        s.kernel.persistence().checkpoint(s.kernel.documents().find(id));
      }
      JournalStack s(ref.path());
      reference = recovered_hash(s, journals(s)["journals"][0]["journal_id"]);
      REQUIRE(!reference.empty());
    }
    PowerCut cut(dir);
    const int exit = run_child([&] {
      JournalStack s(dir);
      const std::string id = edit(s, first);
      test_support::arm_fault("manifest.linked", 1, FaultMode::Exit);
      s.kernel.persistence().checkpoint(s.kernel.documents().find(id));
    });
    REQUIRE(killed(exit, "the checkpoint after its link", __FILE__, __LINE__));
    const int start = run_child([&] {
      test_support::arm_fault("dir.sync", 1, FaultMode::Fail);
      test_support::arm_fault("gc.unlinked", nth, FaultMode::Exit);
      JournalStack s(dir);
      need(test_support::fault_hits("dir.sync") >= 1, "the start's folder sync was not reached");
      need(journals(s)["health"].value("request_log", "") == "unsynced", "the start does not say the log waits for a sync");
    });
    if (start != 0 && start != test_support::kKilledExit) {
      testing::report(__FILE__, __LINE__, "the start that could not sync the folder failed (child exit " + std::to_string(start) + ")");
      break;
    }
    // Besides the usual plans, the worst one for this start: every removal reached the disk, no new name did.
    std::vector<NamedPlan> plans = cut_plans();
    plans.push_back({CutPlan::names_only([&](const std::string &rel) { return !exists(dir + "/" + rel); }), "removals only"});
    for (const NamedPlan &p : plans) {
      test_support::TempDir after("editor-matrix-start-unsynced-after");
      cut.ledger.materialise(after.path(), p.plan);
      JournalStack t(after.path());
      const Json list = journals(t)["journals"];
      const std::string what = "removal " + std::to_string(nth) + " (" + p.name + ")";
      if (list.size() != 1) {
        testing::report(__FILE__, __LINE__, what + ": " + std::to_string(list.size()) + " journals listed");
        continue;
      }
      const std::string got = recovered_hash(t, list[0]["journal_id"]);
      if (got != reference) {
        testing::report(__FILE__, __LINE__, what + ": recovered " + (got.empty() ? "nothing" : got.substr(0, 40)));
      }
    }
    if (start == 0) {
      break;
    }
    ++removals;
  }
  if (removals > 0) {
    testing::report(__FILE__, __LINE__, "the start that could not sync the folder removed " + std::to_string(removals) + " file(s)");
  }
}

// A close is killed after its retirement record is written. The next start cannot sync the request log, so the
// record may not be on disk: the start leaves the files and does not offer the document. A start that can sync the
// log finishes the removal.
TEST(matrix_a_start_that_cannot_sync_the_request_log_finishes_no_retirement) {
  test_support::TempDir temp("editor-matrix-start-log-sync");
  const std::string dir = temp.path();
  std::string first;
  {
    JournalStack s(dir);
    first = prepare(s, "retiring").id;
  }
  const std::string uuid = test_support::journal_for(journal_dir(dir), first).uuid;
  REQUIRE(!uuid.empty());
  const int exit = run_child([&] {
    JournalStack s(dir);
    Call rec = s.call("document.recover", {{"journal_id", first}});
    need(rec.ok(), "recover failed");
    test_support::arm_fault("retire.recorded", 1, FaultMode::Exit);
    (void)s.call("document.close", {{"document_id", rec.result()["document_id"]}});
  });
  REQUIRE(killed(exit, "the close after its retirement record", __FILE__, __LINE__));
  auto files = [&] {
    std::size_t n = 0;
    for (const auto &e : std::filesystem::directory_iterator(journal_dir(dir))) {
      n += e.path().filename().string().compare(0, uuid.size(), uuid) == 0 ? 1 : 0;
    }
    return n;
  };
  const std::size_t before = files();
  REQUIRE(before > 0);
  const int start = run_child([&] {
    test_support::arm_fault("requests.start_sync", 1, FaultMode::Fail);
    test_support::arm_fault("gc.unlinked", 1, FaultMode::Exit);
    JournalStack s(dir);
    need(test_support::fault_hits("requests.start_sync") == 1, "the start's request-log sync was not reached");
    const Json list = journals(s);
    need(list["journals"].empty(), "the retired document is offered");
    need(list["health"].value("request_log", "") == "unsynced", "the start does not say the log waits for a sync");
  });
  if (start != 0) {
    testing::report(__FILE__, __LINE__, std::string("the start that could not sync the log ") +
                                            (start == test_support::kKilledExit ? "removed a file" : "failed") +
                                            " (child exit " + std::to_string(start) + ")");
  }
  CHECK_EQ(files(), before);
  {
    JournalStack s(dir);
    CHECK(journals(s)["journals"].empty());
  }
  CHECK_EQ(files(), std::size_t{0});
}
