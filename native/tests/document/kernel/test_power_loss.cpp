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

Json create_payload() { return {{"name", "Cut"}, {"width", 300}, {"height", 200}, {"background", "white"}}; }

Json fill(const std::string &layer, int x, std::uint8_t r) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {r, 90, 200, 255}}, {"rect", {{"x", x}, {"y", 40}, {"w", 150}, {"h", 120}}}}}}});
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
  Call layer = s.commit(b.doc, 0, Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}), "tx-layer" + tag);
  b.layer = s.call("document.snapshot", {{"document_id", b.doc}}).result()["nodes"][1]["id"];
  Call painted = s.commit(b.doc, 1, fill(b.layer, 10, 200), "tx-base" + tag);
  need(layer.ok() && painted.ok(), "the base document could not be prepared");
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

std::string journal_dir(const std::string &dir) { return dir + "/journal"; }

bool exists(const std::string &path) { return std::filesystem::exists(path); }

std::vector<std::string> names_with(const std::string &dir, const std::string &suffix) {
  std::vector<std::string> out;
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(journal_dir(dir), ec)) {
    const std::string name = e.path().filename().string();
    if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
      out.push_back(name);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::vector<std::string> names_containing(const std::string &dir, const std::string &part) {
  std::vector<std::string> out;
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(journal_dir(dir), ec)) {
    const std::string name = e.path().filename().string();
    if (name.find(part) != std::string::npos) {
      out.push_back(name);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

void flip_byte(const std::string &path, std::size_t at) {
  std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
  f.seekg(static_cast<std::streamoff>(at));
  char c = 0;
  f.get(c);
  f.seekp(static_cast<std::streamoff>(at));
  f.put(static_cast<char>(c ^ 0x20));
}

std::size_t last_frame_start(const std::string &path) {
  const std::string text = test_support::file_text(path);
  std::size_t pos = 0;
  std::size_t last = 0;
  while (pos < text.size()) {
    const WalFrame f = read_wal_frame(text.data(), text.size(), pos);
    if (f.kind == WalFrameKind::Bad) {
      break;
    }
    last = pos;
    pos = f.next;
  }
  return last;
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

void append_log_line(const std::string &dir, const Json &line) {
  std::ofstream out(journal_dir(dir) + "/requests.log", std::ios::binary | std::ios::app);
  out << frame_wal_record(line.dump());
}

}

TEST(power_loss_keeps_a_document_created_in_a_fresh_data_directory) {
  test_support::TempDir temp("editor-cut-root");
  PowerCut cut(temp.path());
  JournalStack s(temp.path());
  {
    ArmedFault parent("dir.parent", 1, FaultMode::Fail);
    Call failed = s.call("document.create", create_payload(), "create-cut");
    CHECK(!failed.ok());
  }
  Call created = s.call("document.create", create_payload(), "create-cut");
  REQUIRE(created.ok());
  const std::string doc = created.result()["document_id"];
  const std::string after = cut.survivor();
  JournalStack t(after);
  const Json list = journals(t);
  if (!listed(list, doc)) {
    testing::report(__FILE__, __LINE__, "the journal directory of an acknowledged create did not survive the power cut: " + list.dump());
  }
  Call status = t.call("request.status", {{"idempotency_key", "create-cut"}});
  CHECK_EQ(status.result().value("status", ""), std::string("committed"));
}

TEST(power_loss_keeps_a_document_after_a_failed_first_create_in_nested_new_folders) {
  test_support::TempDir temp("editor-cut-nested");
  PowerCut cut(temp.path());
  const std::string data = temp.path() + "/app/data";
  {
    JournalStack s(data);
    {
      ArmedFault parent("dir.parent", 1, FaultMode::Fail);
      CHECK(!s.call("document.create", create_payload(), "create-nested").ok());
      CHECK_EQ(test_support::fault_hits("dir.parent"), 1);
    }
  }
  JournalStack s(data);
  Call created = s.call("document.create", create_payload(), "create-nested");
  REQUIRE(created.ok());
  const std::string doc = created.result()["document_id"];
  const std::string after = cut.survivor();
  JournalStack t(after + "/app/data");
  if (!listed(journals(t), doc)) {
    testing::report(__FILE__, __LINE__, "an acknowledged create in new nested folders did not survive the power cut");
  }
}

TEST(power_loss_after_each_commit_kill_point_applies_the_commit_once) {
  const char *const points[] = {"pack.synced", "wal.written", "wal.synced", "commit.published", "reply.before", "reply.after"};
  for (const char *point : points) {
    test_support::TempDir temp("editor-cut-root");
    PowerCut cut(temp.path());
    const int exit = run_child([&] {
      JournalStack s(temp.path());
      Base b = prepare(s);
      test_support::arm_fault(point, 1, FaultMode::Exit);
      (void)s.commit(b.doc, b.revision, fill(b.layer, 120, 30), "tx-cut");
      (void)EDITOR_FAULT("reply.after");
    });
    if (exit != test_support::kKilledExit) {
      testing::report(__FILE__, __LINE__, std::string(point) + ": the kill point was not reached (child exit " + std::to_string(exit) + ")");
      continue;
    }
    const std::string after = cut.survivor();
    JournalStack t(after);
    const Json list = journals(t);
    if (list["journals"].size() != 1) {
      testing::report(__FILE__, __LINE__, std::string(point) + ": the document did not survive the power cut: " + list.dump());
      continue;
    }
    const std::string id = list["journals"][0]["journal_id"];
    const std::uint64_t revision = list["journals"][0]["revision"];
    const bool synced = std::string(point) != "pack.synced" && std::string(point) != "wal.written";
    if (revision != (synced ? 3u : 2u)) {
      testing::report(__FILE__, __LINE__, std::string(point) + ": revision " + std::to_string(revision) + " after the power cut");
    }
    Call rec = t.call("document.recover", {{"journal_id", id}});
    REQUIRE(rec.ok());
    const std::string doc = rec.result()["document_id"];
    Base b;
    b.layer = t.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
    Call retry = t.commit(doc, 2, fill(b.layer, 120, 30), "tx-cut");
    const bool once = retry.ok() && retry.result().value("revision", std::uint64_t{0}) == 3 &&
                      retry.response.value("replayed", false) == (revision == 3);
    if (!once) {
      testing::report(__FILE__, __LINE__, std::string(point) + ": the retry answered " + retry.response.dump().substr(0, 300));
    }
    CHECK_EQ(t.call("document.snapshot", {{"document_id", doc}}).result()["revision"].get<std::uint64_t>(), std::uint64_t{3});
  }
}

TEST(a_discard_does_not_delete_a_later_document_after_two_restarts) {
  test_support::TempDir temp("editor-discard-reuse");
  std::string first;
  {
    JournalStack s(temp.path());
    first = s.call("document.create", create_payload()).result()["document_id"];
  }
  {
    JournalStack s(temp.path());
    Call discarded = s.call("journal.discard", {{"journal_id", first}}, "discard-reuse");
    REQUIRE(discarded.ok());
  }
  std::string reused;
  std::string painted;
  {
    JournalStack s(temp.path());
    Base b = prepare(s, "-second");
    reused = b.doc;
    painted = tiles(s, b.doc);
    CHECK(reused != first);
  }
  for (int restart = 1; restart <= 2; ++restart) {
    JournalStack s(temp.path());
    const Json list = journals(s);
    const Json *entry = listed(list, reused);
    if (!entry || (*entry)["revision"] != 2) {
      testing::report(__FILE__, __LINE__, "restart " + std::to_string(restart) + " lost document " + reused + ": " + list.dump());
      return;
    }
  }
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", reused}});
  REQUIRE(rec.ok());
  CHECK(tiles(s, rec.result()["document_id"]) == painted);
}

TEST(a_discard_record_that_cannot_name_its_file_keeps_the_journal) {
  test_support::TempDir temp("editor-discard-legacy");
  std::string id;
  {
    JournalStack s(temp.path());
    id = prepare(s).doc;
  }
  append_log_line(temp.path(), Json{{"idempotency_key", "old-discard"},
                                    {"method", "journal.discard"},
                                    {"payload_sha256", "00"},
                                    {"outcome", "discarded"},
                                    {"revision", 0},
                                    {"time_ms", 1},
                                    {"from", id}});
  JournalStack s(temp.path());
  CHECK(exists(journal_dir(temp.path()) + "/" + id + ".wal"));
  const Json list = journals(s);
  CHECK(listed(list, id) != nullptr);
  CHECK_EQ(list["health"]["status"].get<std::string>(), std::string("degraded"));
  CHECK(list["health"]["undiscarded"].size() == 1 && list["health"]["undiscarded"][0] == id);
  Call created = s.call("document.create", create_payload());
  CHECK(created.ok() && created.result()["document_id"] != id);
}

TEST(a_pack_without_a_log_reserves_its_document_id) {
  test_support::TempDir temp("editor-pack-only");
  {
    JournalStack s(temp.path());
    s.call("document.create", create_payload());
  }
  std::filesystem::remove(journal_dir(temp.path()) + "/D1.wal");
  {
    std::ofstream torn(journal_dir(temp.path()) + "/D1.pack", std::ios::binary | std::ios::app);
    torn << "DPK1 torn";
  }
  JournalStack s(temp.path());
  Call created = s.call("document.create", create_payload());
  REQUIRE(created.ok());
  CHECK(created.result()["document_id"] != "D1");
  CHECK(exists(journal_dir(temp.path()) + "/D1.pack"));
  bool reported = false;
  const Json list = journals(s);
  for (const Json &k : list["health"]["kept_files"]) {
    reported = reported || k["name"] == "D1.pack";
  }
  CHECK(reported);
}

TEST(startup_keeps_and_reports_temporaries_and_unreferenced_segments) {
  test_support::TempDir temp("editor-keep");
  {
    JournalStack s(temp.path());
    prepare(s);
  }
  const std::string dir = journal_dir(temp.path());
  for (const char *name : {"D1.wal.77-1-0.tmp", "D1.pack.tmp", "requests.log.tmp", "D9-4-1.seg", "D9-4-1.segpack"}) {
    std::ofstream(dir + "/" + name) << "kept";
  }
  JournalStack s(temp.path());
  std::set<std::string> reported;
  const Json list = journals(s);
  for (const Json &k : list["health"]["kept_files"]) {
    reported.insert(k["name"].get<std::string>());
  }
  for (const char *name : {"D1.wal.77-1-0.tmp", "D1.pack.tmp", "requests.log.tmp", "D9-4-1.seg", "D9-4-1.segpack"}) {
    CHECK(exists(dir + "/" + name));
    CHECK(reported.count(name) == 1);
  }
}

TEST(a_damaged_final_link_follows_the_segment_that_holds_later_commits) {
  test_support::TempDir temp("editor-link");
  std::string reference;
  {
    test_support::TempDir ref("editor-link-ref");
    JournalStack s(ref.path());
    Base b = prepare(s);
    CHECK(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok());
    CHECK(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").ok());
    reference = tiles(s, b.doc);
  }
  const int exit = run_child([&] {
    JournalStack s(temp.path());
    Base b = prepare(s);
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    test_support::arm_fault("checkpoint.temp", 1, FaultMode::Hold);
    need(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok(), "first commit");
    need(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").ok(), "later commit");
    test_support::release_held_faults();
    s.settle(b.doc);
  });
  REQUIRE(exit == test_support::kKilledExit);
  const std::vector<std::string> segments = names_with(temp.path(), ".seg");
  REQUIRE(segments.size() == 1);
  const std::string wal = journal_dir(temp.path()) + "/D1.wal";
  const std::size_t link = last_frame_start(wal);
  CHECK(test_support::file_text(wal).find("\"kind\":\"segment\"", link) != std::string::npos);
  flip_byte(wal, link + 40);
  JournalStack s(temp.path());
  CHECK(exists(journal_dir(temp.path()) + "/" + segments[0]));
  const Json list = journals(s);
  const Json *entry = listed(list, "D1");
  REQUIRE(entry != nullptr);
  CHECK_EQ((*entry)["revision"].get<std::uint64_t>(), std::uint64_t{4});
  Call rec = s.call("document.recover", {{"journal_id", "D1"}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["recovery"]["restored_revision"].get<std::uint64_t>(), std::uint64_t{4});
  CHECK(tiles(s, rec.result()["document_id"]) == reference);
}

TEST(a_damaged_final_link_is_followed_past_later_segments_but_not_deleted_on_discard) {
  test_support::TempDir temp("editor-link-later");
  const int exit = run_child([&] {
    JournalStack s(temp.path());
    Base b = prepare(s);
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    test_support::arm_fault("checkpoint.temp", 1, FaultMode::Hold);
    need(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok(), "first commit");
    need(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").ok(), "later commit");
    test_support::release_held_faults();
    s.settle(b.doc);
  });
  REQUIRE(exit == test_support::kKilledExit);
  const std::vector<std::string> segments = names_with(temp.path(), ".seg");
  REQUIRE(segments.size() == 1);
  const std::string dir = journal_dir(temp.path());
  std::filesystem::copy_file(dir + "/" + segments[0], dir + "/D1-9-1.seg");
  const std::string wal = dir + "/D1.wal";
  flip_byte(wal, last_frame_start(wal) + 40);
  {
    JournalStack s(temp.path());
    const Json list = journals(s);
    const Json *entry = listed(list, "D1");
    REQUIRE(entry != nullptr);
    CHECK(!entry->contains("damaged"));
    CHECK_EQ((*entry)["revision"].get<std::uint64_t>(), std::uint64_t{4});
    REQUIRE(s.call("journal.discard", {{"journal_id", "D1"}}).ok());
  }
  CHECK(!exists(wal));
  CHECK(exists(dir + "/" + segments[0]) && exists(dir + "/D1-9-1.seg"));
}

TEST(a_damaged_checkpoint_keeps_its_segments_and_says_so) {
  test_support::TempDir temp("editor-checkpoint-bad");
  std::string segment;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    REQUIRE(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok());
    s.settle(b.doc);
    s.kernel.persistence().set_compaction(UINT64_MAX, 0.0, 2.0);
    REQUIRE(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").ok());
  }
  const std::vector<std::string> segments = names_with(temp.path(), ".seg");
  REQUIRE(segments.size() == 1);
  const std::string wal = journal_dir(temp.path()) + "/D1.wal";
  REQUIRE(last_frame_start(wal) == 0);
  flip_byte(wal, 60);
  JournalStack s(temp.path());
  CHECK(exists(journal_dir(temp.path()) + "/" + segments[0]));
  const Json list = journals(s);
  const Json *entry = listed(list, "D1");
  if (!entry || !entry->contains("damaged")) {
    testing::report(__FILE__, __LINE__, "the damaged journal is not listed as damaged: " + list.dump());
    return;
  }
  CHECK_EQ((*entry)["damaged"]["last_good_revision"].get<std::uint64_t>(), std::uint64_t{0});
  CHECK((*entry)["damaged"]["later_segments"].size() == 1);
  Call rec = s.call("document.recover", {{"journal_id", "D1"}});
  CHECK_EQ(rec.code(), std::string("INTERRUPTED"));
  CHECK(exists(journal_dir(temp.path()) + "/" + segments[0]));
}

TEST(a_link_whose_rollback_fails_keeps_its_successor) {
  test_support::TempDir temp("editor-link-rollback");
  std::string doc;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    doc = b.doc;
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    test_support::arm_fault("wal.fsync", 2, FaultMode::Fail);
    test_support::arm_fault("wal.rollback", 1, FaultMode::Fail);
    (void)s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first");
    test_support::disarm_faults();
    s.settle(b.doc);
    CHECK(s.journal.broken(b.doc));
  }
  REQUIRE(names_with(temp.path(), ".seg").size() == 1);
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", doc}});
  if (!rec.ok()) {
    testing::report(__FILE__, __LINE__, "the journal cannot be recovered: " + rec.response.dump().substr(0, 300));
    return;
  }
  CHECK_EQ(rec.result()["recovery"]["restored_revision"].get<std::uint64_t>(), std::uint64_t{3});
}

TEST(a_torn_rejection_does_not_hide_a_later_discard) {
  test_support::TempDir temp("editor-torn-reject");
  std::string victim;
  {
    JournalStack s(temp.path());
    victim = prepare(s).doc;
  }
  const int exit = run_child([&] {
    JournalStack s(temp.path());
    Base b = prepare(s, "-child");
    test_support::arm_fault("requests.mid_write", 1, FaultMode::Exit);
    (void)s.commit(b.doc, b.revision, Json::array({Json{{"op", "no.such.op"}, {"target_id", b.layer}, {"args", Json::object()}}}), "tx-bad");
  });
  REQUIRE(exit == test_support::kKilledExit);
  const std::string log = journal_dir(temp.path()) + "/requests.log";
  const std::size_t torn = test_support::file_text(log).size();
  {
    JournalStack s(temp.path());
    const std::string sealed = test_support::file_text(log);
    CHECK(sealed.size() < torn && (sealed.empty() || sealed.back() == '\n'));
    CHECK(names_containing(temp.path(), "requests.log.cut-").size() == 1);
    REQUIRE(s.call("journal.discard", {{"journal_id", victim}}, "discard-after-torn").ok());
  }
  JournalStack s(temp.path());
  Call status = s.call("request.status", {{"idempotency_key", "discard-after-torn"}});
  if (status.result().value("status", "") != "committed" || status.result().value("discarded", "") != victim) {
    testing::report(__FILE__, __LINE__, "the durable discard is unreadable after a torn rejection: " + status.response.dump());
  }
}

TEST(opaque_comp_numbers_do_not_drop_the_record) {
  test_support::TempDir temp("editor-comp");
  {
    JournalStack s(temp.path());
    const std::string doc = s.call("document.create", create_payload()).result()["document_id"];
    Json comps = Json::array({Json{{"name", "Wide"}, {"layers", Json::object()}, {"zoom", 2147483648.5}, {"note", -1e300}}});
    Call set = s.commit(doc, 0, Json::array({Json{{"op", "document.comps.set"}, {"target_id", ""}, {"args", {{"comps", comps}}}}}), "tx-comps");
    REQUIRE(set.ok());
  }
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", "D1"}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["recovery"]["restored_revision"].get<std::uint64_t>(), std::uint64_t{1});
  const Json snap = s.call("document.snapshot", {{"document_id", rec.result()["document_id"]}}).result();
  CHECK(snap.contains("comps") && snap["comps"].size() == 1 && snap["comps"][0]["zoom"].get<double>() == 2147483648.5);
}

TEST(a_negative_record_revision_or_unknown_outcome_is_not_a_receipt) {
  ReceiptRecord r;
  CHECK(!receipt_from_json(Json{{"idempotency_key", "k"}, {"method", "edit.commit"}, {"payload_sha256", "x"}, {"outcome", "maybe"}}, r));
  CHECK(!receipt_from_json(Json{{"idempotency_key", "k"}, {"method", "edit.commit"}, {"payload_sha256", "x"}, {"revision", -1}}, r));
  CHECK(receipt_from_json(Json{{"idempotency_key", "k"}, {"method", "edit.commit"}, {"payload_sha256", "x"}, {"revision", 3}}, r));
  CHECK(r.outcome == ReceiptOutcome::Committed && r.revision == 3);
}

TEST(a_negative_revision_in_a_record_stops_replay_before_it) {
  test_support::TempDir temp("editor-negative");
  {
    JournalStack s(temp.path());
    prepare(s);
  }
  {
    std::ofstream wal(journal_dir(temp.path()) + "/D1.wal", std::ios::binary | std::ios::app);
    wal << frame_wal_record(Json{{"kind", "commit"}, {"document_id", "D1"}, {"revision", -5}, {"time_ms", 1}}.dump());
  }
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", "D1"}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["recovery"]["restored_revision"].get<std::uint64_t>(), std::uint64_t{2});
}

TEST(a_discard_whose_files_cannot_be_removed_is_not_reported_as_done) {
  test_support::TempDir temp("editor-discard-fail");
  std::string id;
  {
    JournalStack s(temp.path());
    id = prepare(s).doc;
  }
  JournalStack s(temp.path());
  {
    ArmedFault unlink("journal.unlink", 1, FaultMode::Fail);
    Call discarded = s.call("journal.discard", {{"journal_id", id}}, "discard-fail");
    CHECK(!discarded.ok());
    CHECK_EQ(discarded.response["error"]["details"].value("outcome", ""), std::string("unknown"));
  }
  CHECK(exists(journal_dir(temp.path()) + "/" + id + ".wal"));
  Call status = s.call("request.status", {{"idempotency_key", "discard-fail"}});
  CHECK_EQ(status.result().value("status", ""), std::string("unknown"));
  {
    test_support::arm_fault("requests.fsync", 1, FaultMode::Fail);
    test_support::arm_fault("requests.rollback", 1, FaultMode::Fail);
    Call again = s.call("journal.discard", {{"journal_id", id}}, "discard-fail-2");
    test_support::disarm_faults();
    CHECK(!again.ok());
    CHECK_EQ(again.response["error"]["details"].value("outcome", ""), std::string("unknown"));
  }
  Call retried = s.call("journal.discard", {{"journal_id", id}}, "discard-fail");
  CHECK(retried.ok());
  CHECK(!exists(journal_dir(temp.path()) + "/" + id + ".wal"));
  CHECK_EQ(s.call("request.status", {{"idempotency_key", "discard-fail"}}).result().value("status", ""), std::string("committed"));
}

TEST(finishing_a_recovery_at_startup_does_not_replace_a_pack_already_there) {
  test_support::TempDir temp("editor-roll-clash");
  {
    JournalStack s(temp.path());
    prepare(s);
  }
  {
    std::ofstream wal(journal_dir(temp.path()) + "/D1.wal", std::ios::binary | std::ios::app);
    wal << frame_wal_record(Json{{"kind", "recover"}, {"document_id", "D1"}, {"from", "D1"}, {"to", "D7"}, {"revision", 2},
                                 {"journal_id", "D1@2"}, {"time_ms", 1}}
                                .dump());
    std::ofstream pack(journal_dir(temp.path()) + "/D7.pack", std::ios::binary);
    pack << "an older pack";
  }
  JournalStack s(temp.path());
  CHECK_EQ(test_support::file_text(journal_dir(temp.path()) + "/D7.pack"), std::string("an older pack"));
  CHECK(exists(journal_dir(temp.path()) + "/D1.wal") && exists(journal_dir(temp.path()) + "/D1.pack"));
  const Json list = journals(s);
  bool reported = false;
  for (const Json &f : list["health"]["kept_files"]) {
    reported = reported || f["name"] == "D7.pack";
  }
  CHECK(reported);
}

TEST(refusing_a_waiting_request_reads_only_its_envelope) {
  test_support::TempDir temp("editor-refuse");
  JournalStack s(temp.path());
  InFrame in;
  in.json = Json{{"protocol_version", "1.0"},
                 {"request_id", "r-cancel"},
                 {"method", "document.open"},
                 {"idempotency_key", "open-cancel"},
                 {"payload", {{"asset_id", "A1"}, {"name", "cat.png"}}}}
                .dump();
  in.binary.assign(3u << 20, 7);
  test_support::arm_fault("never.reached", 1, FaultMode::Fail);
  const OutFrame out = s.service.refuse(in, StatusCode::Cancelled, "cancelled before it started");
  CHECK_EQ(test_support::fault_hits("digest.asset"), 0);
  test_support::disarm_faults();
  const Json reply = Json::parse(out.json);
  CHECK(reply["request_id"] == "r-cancel" && reply["error"]["code"] == "CANCELLED");
}
