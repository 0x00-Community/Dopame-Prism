#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

#include "editor/document/kernel/receipts.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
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

TEST(an_older_discard_is_never_carried_out_at_startup) {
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
  for (int restart = 0; restart < 2; ++restart) {
    JournalStack s(temp.path());
    CHECK(!test_support::journal_for(journal_dir(temp.path()), id).logs.empty());
    const Json list = journals(s);
    CHECK(listed(list, id) != nullptr);
    CHECK(list["health"]["undiscarded"].empty());
    CHECK_EQ(s.call("request.status", {{"idempotency_key", "old-discard"}}).result().value("status", ""),
             std::string("committed"));
    Call created = s.call("document.create", create_payload());
    CHECK(created.ok() && created.result()["document_id"] != id);
  }
}

TEST(an_older_discard_of_the_same_file_is_reported_but_not_carried_out) {
  test_support::TempDir temp("editor-discard-same");
  std::string id;
  {
    JournalStack s(temp.path());
    id = prepare(s).doc;
  }
  test_support::make_legacy(journal_dir(temp.path()), id);
  const std::string wal = journal_dir(temp.path()) + "/" + id + ".wal";
  const std::string text = test_support::file_text(wal);
  append_log_line(temp.path(), Json{{"idempotency_key", "old-discard"},
                                    {"method", "journal.discard"},
                                    {"payload_sha256", "00"},
                                    {"outcome", "discarded"},
                                    {"revision", 0},
                                    {"time_ms", 1},
                                    {"from", id},
                                    {"journal_sha256", to_hex(sha256(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()))}});
  JournalStack s(temp.path());
  CHECK(exists(wal));
  const Json list = journals(s);
  CHECK(listed(list, id) != nullptr);
  CHECK_EQ(list["health"]["status"].get<std::string>(), std::string("degraded"));
  CHECK(list["health"]["undiscarded"].size() == 1 && list["health"]["undiscarded"][0] == id);
  CHECK(s.call("journal.discard", {{"journal_id", id}}).ok());
  CHECK(!exists(wal));
}

TEST(a_legacy_discard_then_id_reuse_survives_two_restarts) {
  test_support::TempDir temp("editor-discard-reuse-legacy");
  std::string first;
  std::string painted;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    first = b.doc;
    painted = tiles(s, b.doc);
  }
  test_support::make_legacy(journal_dir(temp.path()), first);
  append_log_line(temp.path(), Json{{"idempotency_key", "old-discard"},
                                    {"method", "journal.discard"},
                                    {"payload_sha256", "00"},
                                    {"outcome", "discarded"},
                                    {"revision", 0},
                                    {"time_ms", 1},
                                    {"from", first},
                                    {"journal_sha256", std::string(64, 'a')}});
  for (int restart = 1; restart <= 2; ++restart) {
    JournalStack s(temp.path());
    const Json list = journals(s);
    const Json *entry = listed(list, first);
    if (!entry || (*entry)["revision"] != 2 || !entry->value("adopted", false)) {
      testing::report(__FILE__, __LINE__, "restart " + std::to_string(restart) + " lost document " + first + ": " + list.dump());
      return;
    }
    CHECK(list["health"]["undiscarded"].empty());
    CHECK_EQ(s.call("request.status", {{"idempotency_key", "old-discard"}}).result().value("status", ""),
             std::string("committed"));
    Call created = s.call("document.create", create_payload());
    CHECK(created.ok() && created.result()["document_id"] != first);
    CHECK(s.call("document.close", {{"document_id", created.result()["document_id"]}}).ok());
  }
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", first}});
  REQUIRE(rec.ok());
  CHECK(tiles(s, rec.result()["document_id"]) == painted);
}

TEST(a_pack_without_a_log_reserves_its_document_id) {
  test_support::TempDir temp("editor-pack-only");
  std::filesystem::create_directories(journal_dir(temp.path()));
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
    reported = reported || (k["name"] == "D1.pack" && k["reason"] == "older format");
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

namespace {

std::string four_commits(const std::string &dir, std::string *reference = nullptr) {
  JournalStack s(dir);
  Base b = prepare(s);
  need(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok(), "first commit");
  need(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").ok(), "later commit");
  if (reference) {
    *reference = tiles(s, b.doc);
  }
  return b.doc;
}

}

TEST(a_damaged_final_legacy_link_stops_there_and_keeps_the_later_segment) {
  test_support::TempDir temp("editor-link");
  const std::string doc = four_commits(temp.path());
  const std::string dir = journal_dir(temp.path());
  const std::vector<std::string> files = test_support::make_legacy(dir, doc, {3});
  REQUIRE(files.size() == 2);
  const std::string wal = dir + "/" + files[0];
  const std::size_t link = last_frame_start(wal);
  CHECK(test_support::file_text(wal).find("\"kind\":\"segment\"", link) != std::string::npos);
  flip_byte(wal, link + 40);
  std::filesystem::copy_file(dir + "/" + files[1], dir + "/" + doc + "-9-1.seg");
  {
    JournalStack s(temp.path());
    CHECK(exists(dir + "/" + files[1]));
    const Json list = journals(s);
    const Json *entry = listed(list, doc);
    REQUIRE(entry != nullptr);
    REQUIRE(entry->contains("damaged"));
    CHECK_EQ((*entry)["damaged"]["last_good_revision"].get<std::uint64_t>(), std::uint64_t{3});
    CHECK_EQ((*entry)["damaged"]["offset"].get<std::uint64_t>(), static_cast<std::uint64_t>(link));
    CHECK_EQ((*entry)["damaged"]["later_segments"].size(), std::size_t{2});
    CHECK_EQ(s.call("document.recover", {{"journal_id", doc}}).code(), std::string("INTERRUPTED"));
    REQUIRE(s.call("journal.discard", {{"journal_id", doc}}).ok());
  }
  CHECK(!exists(wal));
  CHECK(exists(dir + "/" + files[1]) && exists(dir + "/" + doc + "-9-1.seg"));
  JournalStack s(temp.path());
  std::set<std::string> kept;
  const Json after = journals(s);
  for (const Json &k : after["health"]["kept_files"]) {
    kept.insert(k["name"].get<std::string>());
  }
  CHECK(kept.count(files[1]) == 1);
}

TEST(an_intact_legacy_chain_is_adopted_and_recovers_every_segment) {
  test_support::TempDir temp("editor-link-intact");
  std::string reference;
  const std::string doc = four_commits(temp.path(), &reference);
  const std::string dir = journal_dir(temp.path());
  const std::vector<std::string> files = test_support::make_legacy(dir, doc, {2, 3});
  REQUIRE(files.size() == 3);
  JournalStack s(temp.path());
  const Json list = journals(s);
  const Json *entry = listed(list, doc);
  REQUIRE(entry != nullptr);
  CHECK(!entry->contains("damaged"));
  CHECK_EQ((*entry)["revision"].get<std::uint64_t>(), std::uint64_t{4});
  Call rec = s.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK(tiles(s, rec.result()["document_id"]) == reference);
  for (const std::string &f : files) {
    CHECK(exists(dir + "/" + f));
  }
}

TEST(a_damaged_legacy_checkpoint_keeps_its_segments_and_says_so) {
  test_support::TempDir temp("editor-checkpoint-bad");
  std::string doc;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    doc = b.doc;
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    REQUIRE(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok());
    s.settle(b.doc);
    s.kernel.persistence().set_compaction(UINT64_MAX, 0.0, 2.0);
    REQUIRE(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").ok());
  }
  const std::string dir = journal_dir(temp.path());
  const std::vector<std::string> files = test_support::make_legacy(dir, doc, {0}, true);
  REQUIRE(files.size() == 2);
  const std::string wal = dir + "/" + files[0];
  REQUIRE(last_frame_start(wal) == 0);
  flip_byte(wal, 60);
  JournalStack s(temp.path());
  CHECK(exists(dir + "/" + files[1]));
  const Json list = journals(s);
  const Json *entry = listed(list, doc);
  if (!entry || !entry->contains("damaged")) {
    testing::report(__FILE__, __LINE__, "the damaged journal is not listed as damaged: " + list.dump());
    return;
  }
  CHECK_EQ((*entry)["damaged"]["last_good_revision"].get<std::uint64_t>(), std::uint64_t{0});
  CHECK((*entry)["damaged"]["later_segments"].size() == 1);
  CHECK_EQ(s.call("document.recover", {{"journal_id", doc}}).code(), std::string("INTERRUPTED"));
  CHECK_EQ(s.call("document.recover", {{"journal_id", doc}, {"truncate_corrupt", true}}).code(), std::string("INTERRUPTED"));
  CHECK(exists(dir + "/" + files[1]));
}

namespace {

struct Chained {
  std::string doc;
  std::vector<std::string> logs;
  std::vector<std::uint64_t> revisions;
};

Chained three_logs(const std::string &dir) {
  Chained c;
  {
    JournalStack s(dir);
    Base b = prepare(s);
    c.doc = b.doc;
  }
  for (int round = 0; round < 2; ++round) {
    JournalStack s(dir);
    Call rec = s.call("document.recover", {{"journal_id", c.doc}});
    need(rec.ok(), "recover failed: " + rec.response.dump());
    c.doc = rec.result()["document_id"];
    const std::uint64_t rev = rec.result()["revision"];
    const std::string layer = rec.result()["nodes"][1]["id"];
    need(s.commit(c.doc, rev, fill(layer, 30 + 50 * round, static_cast<std::uint8_t>(70 + round)), "tx-round-" + std::to_string(round)).ok(), "commit");
  }
  c.logs = test_support::journal_for(journal_dir(dir), c.doc).logs;
  return c;
}

void check_stops_in(const std::string &dir, const std::string &doc, const std::string &log, std::uint64_t good,
                    const std::vector<std::string> &all) {
  const std::size_t at = last_frame_start(log);
  flip_byte(log, at + 30);
  std::map<std::string, std::string> before;
  for (const std::string &f : all) {
    before[f] = test_support::file_text(f);
  }
  {
    JournalStack s(dir);
    const Json list = journals(s);
    const Json *entry = listed(list, doc);
    REQUIRE(entry != nullptr && entry->contains("damaged"));
    CHECK_EQ((*entry)["damaged"]["last_good_revision"].get<std::uint64_t>(), good);
    CHECK_EQ((*entry)["damaged"]["offset"].get<std::uint64_t>(), static_cast<std::uint64_t>(at));
    Call refused = s.call("document.recover", {{"journal_id", doc}});
    CHECK_EQ(refused.code(), std::string("INTERRUPTED"));
    Call kept = s.call("document.recover", {{"journal_id", doc}, {"truncate_corrupt", true}});
    REQUIRE(kept.ok());
    CHECK_EQ(kept.result()["revision"].get<std::uint64_t>(), good);
    CHECK(kept.result()["recovery"].value("stopped_early", false));
  }
  for (const auto &kv : before) {
    CHECK(exists(kv.first) && test_support::file_text(kv.first) == kv.second);
  }
  JournalStack s(dir);
  std::set<std::string> quarantined;
  const Json after = journals(s);
  for (const Json &k : after["health"]["kept_files"]) {
    if (k["reason"] == "quarantined") {
      quarantined.insert(journal_dir(dir) + "/" + k["name"].get<std::string>());
    }
  }
  // The damaged log stays in the chain up to its last good record; only the logs after it are set aside.
  CHECK(quarantined.count(log) == 0);
  bool later = false;
  for (const std::string &f : all) {
    if (later) {
      CHECK(quarantined.count(f) == 1);
    }
    later = later || f == log;
  }
  CHECK(later);
}

}

TEST(a_damaged_record_at_the_end_of_the_base_log_stops_there_and_keeps_later_logs) {
  test_support::TempDir temp("editor-base-bad");
  const Chained c = three_logs(temp.path());
  REQUIRE(c.logs.size() == 3);
  check_stops_in(temp.path(), c.doc, c.logs[0], 1, c.logs);
}

TEST(a_damaged_record_at_the_end_of_an_intermediate_log_stops_there_and_keeps_later_logs) {
  test_support::TempDir temp("editor-middle-bad");
  const Chained c = three_logs(temp.path());
  REQUIRE(c.logs.size() == 3);
  check_stops_in(temp.path(), c.doc, c.logs[1], 2, c.logs);
}

TEST(a_damaged_checkpoint_stops_at_revision_zero_and_keeps_the_live_log) {
  test_support::TempDir temp("editor-checkpoint-v2");
  std::string doc;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    doc = b.doc;
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    REQUIRE(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok());
    s.settle(b.doc);
    s.kernel.persistence().set_compaction(UINT64_MAX, 0.0, 2.0);
    REQUIRE(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").ok());
  }
  const std::vector<std::string> logs = test_support::journal_for(journal_dir(temp.path()), doc).logs;
  REQUIRE(logs.size() == 2);
  const std::string live = test_support::file_text(logs[1]);
  flip_byte(logs[0], last_frame_start(logs[0]) + 50);
  JournalStack s(temp.path());
  const Json list = journals(s);
  const Json *entry = listed(list, doc);
  REQUIRE(entry != nullptr && entry->contains("damaged"));
  CHECK_EQ((*entry)["damaged"]["last_good_revision"].get<std::uint64_t>(), std::uint64_t{0});
  CHECK_EQ(s.call("document.recover", {{"journal_id", doc}, {"truncate_corrupt", true}}).code(), std::string("INTERRUPTED"));
  CHECK(test_support::file_text(logs[1]) == live);
}

TEST(a_checkpoint_whose_log_cannot_be_flushed_leaves_the_journal_as_it_was) {
  test_support::TempDir temp("editor-seal-fail");
  std::string doc;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    doc = b.doc;
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    {
      ArmedFault seal("log.seal", 1, FaultMode::Fail);
      CHECK(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok());
      CHECK_EQ(test_support::fault_hits("log.seal"), 1);
    }
    s.settle(b.doc);
    CHECK(!s.journal.broken(b.doc));
    CHECK_EQ(test_support::journal_for(journal_dir(temp.path()), doc).logs.size(), std::size_t{1});
    s.kernel.persistence().set_compaction(UINT64_MAX, 0.0, 2.0);
    CHECK(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").ok());
  }
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["recovery"]["restored_revision"].get<std::uint64_t>(), std::uint64_t{4});
  CHECK(journals(s)["health"]["kept_files"].empty());
}

TEST(a_checkpoint_layout_that_cannot_be_synced_makes_the_document_read_only) {
  test_support::TempDir temp("editor-layout-sync");
  std::string doc;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    doc = b.doc;
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    {
      ArmedFault sync("manifest.dir_sync", 1, FaultMode::Fail);
      CHECK(s.commit(b.doc, 2, fill(b.layer, 60, 140), "tx-first").ok());
    }
    s.settle(b.doc);
    CHECK(s.journal.broken(b.doc));
    CHECK_EQ(s.commit(b.doc, 3, fill(b.layer, 120, 30), "tx-later").code(), std::string("PERMISSION_DENIED"));
  }
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", doc}});
  REQUIRE(rec.ok());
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

TEST(a_negative_revision_in_a_record_is_damage_not_a_torn_tail) {
  test_support::TempDir temp("editor-negative");
  std::string doc;
  {
    JournalStack s(temp.path());
    doc = prepare(s).doc;
  }
  const std::string log = test_support::tail_log(journal_dir(temp.path()), doc);
  const std::size_t end = test_support::file_text(log).size();
  {
    std::ofstream wal(log, std::ios::binary | std::ios::app);
    wal << frame_wal_record(Json{{"kind", "commit"}, {"document_id", doc}, {"revision", -5}, {"time_ms", 1}}.dump());
  }
  JournalStack s(temp.path());
  Call refused = s.call("document.recover", {{"journal_id", doc}});
  CHECK_EQ(refused.code(), std::string("INTERRUPTED"));
  CHECK_EQ(refused.response["error"]["details"].value("offset", std::uint64_t{0}), static_cast<std::uint64_t>(end));
  Call rec = s.call("document.recover", {{"journal_id", doc}, {"truncate_corrupt", true}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["recovery"]["restored_revision"].get<std::uint64_t>(), std::uint64_t{2});
}

TEST(a_checksummed_but_malformed_record_after_the_first_tile_update_stops_there) {
  test_support::TempDir temp("editor-malformed");
  std::string doc;
  std::string layer;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    doc = b.doc;
    layer = b.layer;
  }
  const std::string log = test_support::tail_log(journal_dir(temp.path()), doc);
  const std::string text = test_support::file_text(log);
  const std::size_t end = text.size();
  {
    std::ofstream wal(log, std::ios::binary | std::ios::app);
    wal << frame_wal_record(Json{{"kind", "commit"},
                                 {"document_id", doc},
                                 {"revision", 3},
                                 {"time_ms", 1},
                                 {"transaction_id", "tx-bad"},
                                 {"tiles", Json::array({Json{{"layer_id", layer}, {"tx", 0}, {"ty", 0}, {"sha256", "not-a-digest"}}})},
                                 {"nodes", Json::array()}}
                                .dump());
  }
  {
    JournalStack s(temp.path());
    const Json *entry = nullptr;
    const Json list = journals(s);
    entry = listed(list, doc);
    REQUIRE(entry != nullptr && entry->contains("damaged"));
    CHECK_EQ((*entry)["damaged"]["offset"].get<std::uint64_t>(), static_cast<std::uint64_t>(end));
    CHECK_EQ((*entry)["damaged"]["last_good_revision"].get<std::uint64_t>(), std::uint64_t{2});
    CHECK_EQ(s.call("document.recover", {{"journal_id", doc}}).code(), std::string("INTERRUPTED"));
  }
  CHECK(test_support::file_text(log).size() > end);
}

TEST(a_discard_whose_files_cannot_be_removed_is_committed_and_removes_them_on_retry) {
  // The retire record is the discard's commit (M458): once it is on disk the journal can no longer be recovered,
  // whether or not its files went. The reply says what was removed, and the same key removes the rest.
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
    REQUIRE(discarded.ok());
    CHECK_EQ(test_support::fault_hits("journal.unlink"), 1);
    CHECK(!discarded.result().value("removed", true));
  }
  CHECK(!test_support::journal_layouts(journal_dir(temp.path())).empty());
  CHECK(listed(journals(s), id) == nullptr);
  CHECK_EQ(s.call("request.status", {{"idempotency_key", "discard-fail"}}).result().value("status", ""),
           std::string("committed"));
  CHECK_EQ(s.call("document.recover", {{"journal_id", id}}).code(), std::string("NOT_FOUND"));
  Call retried = s.call("journal.discard", {{"journal_id", id}}, "discard-fail");
  REQUIRE(retried.ok());
  CHECK(retried.result().value("removed", false));
  CHECK(test_support::journal_layouts(journal_dir(temp.path())).empty());
  CHECK_EQ(s.call("request.status", {{"idempotency_key", "discard-fail"}}).result().value("status", ""),
           std::string("committed"));
}

TEST(a_discard_whose_retire_record_is_not_settled_stays_uncertain_until_a_restart) {
  test_support::TempDir temp("editor-discard-unknown");
  std::string id;
  {
    JournalStack s(temp.path());
    id = prepare(s).doc;
    // A keyed create first, so that the request log already has its epoch line and the fault hits the retire.
    REQUIRE(s.call("document.create", {{"width", 8}, {"height", 8}}, "create-first").ok());
  }
  {
    JournalStack s(temp.path());
    test_support::arm_fault("requests.fsync", 1, FaultMode::Fail);
    test_support::arm_fault("requests.rollback", 1, FaultMode::Fail);
    Call first = s.call("journal.discard", {{"journal_id", id}}, "discard-unknown");
    CHECK_EQ(test_support::fault_hits("requests.fsync"), 1);
    test_support::disarm_faults();
    CHECK(!first.ok());
    CHECK_EQ(first.response["error"]["details"].value("outcome", ""), std::string("unknown"));
    CHECK_EQ(s.call("request.status", {{"idempotency_key", "discard-unknown"}}).result().value("status", ""),
             std::string("uncertain"));
    Call again = s.call("journal.discard", {{"journal_id", id}}, "discard-unknown");
    CHECK_EQ(again.response["error"]["details"].value("outcome", ""), std::string("unknown"));
    // Neither another key nor no key removes the files while the retirement may not be on disk.
    CHECK(!s.call("journal.discard", {{"journal_id", id}}, "discard-other").ok());
    CHECK(!s.call("journal.discard", {{"journal_id", id}}).ok());
    CHECK(!test_support::journal_layouts(journal_dir(temp.path())).empty());
  }
  // The retire record was written whole, so the restart reads the discard as committed.
  JournalStack s(temp.path());
  CHECK_EQ(s.call("request.status", {{"idempotency_key", "discard-unknown"}}).result().value("status", ""),
           std::string("committed"));
  CHECK(listed(journals(s), id) == nullptr);
  CHECK(s.call("journal.discard", {{"journal_id", id}}, "discard-unknown").ok());
}

TEST(a_close_whose_retire_record_is_not_settled_keeps_the_files_until_a_restart) {
  test_support::TempDir temp("editor-close-unknown");
  std::string id;
  {
    JournalStack s(temp.path());
    id = s.call("document.create", {{"width", 8}, {"height", 8}}, "create-first").result()["document_id"];
    test_support::arm_fault("requests.fsync", 1, FaultMode::Fail);
    test_support::arm_fault("requests.rollback", 1, FaultMode::Fail);
    (void)s.call("document.close", {{"document_id", id}});
    CHECK_EQ(test_support::fault_hits("requests.fsync"), 1);
    test_support::disarm_faults();
    CHECK(!test_support::journal_layouts(journal_dir(temp.path())).empty());
  }
  // The retire record was written whole, so the restart reads the close and the journal is not offered.
  JournalStack s(temp.path());
  CHECK(listed(journals(s), id) == nullptr);
}

TEST(adopting_an_older_recovery_does_not_take_a_pack_that_is_not_its_own) {
  test_support::TempDir temp("editor-roll-clash");
  std::string doc;
  {
    JournalStack s(temp.path());
    doc = prepare(s).doc;
  }
  const std::string dir = journal_dir(temp.path());
  test_support::make_legacy(dir, doc);
  {
    std::ofstream wal(dir + "/" + doc + ".wal", std::ios::binary | std::ios::app);
    wal << frame_wal_record(Json{{"kind", "recover"}, {"document_id", doc}, {"from", doc}, {"to", "D7"}, {"revision", 2},
                                 {"journal_id", "D1@2"}, {"time_ms", 1}}
                                .dump());
    std::ofstream pack(dir + "/D7.pack", std::ios::binary);
    pack << "an older pack";
  }
  {
    JournalStack s(temp.path());
    CHECK_EQ(test_support::file_text(dir + "/D7.pack"), std::string("an older pack"));
    CHECK(exists(dir + "/" + doc + ".wal") && exists(dir + "/" + doc + ".pack"));
    const Json list = journals(s);
    bool reported = false;
    for (const Json &f : list["health"]["kept_files"]) {
      reported = reported || f["name"] == "D7.pack";
    }
    CHECK(reported);
    Call rec = s.call("document.recover", {{"journal_id", doc}});
    REQUIRE(rec.ok());
    CHECK(s.call("document.close", {{"document_id", rec.result()["document_id"]}}).ok());
  }
  CHECK(!exists(dir + "/" + doc + ".wal"));
  CHECK_EQ(test_support::file_text(dir + "/D7.pack"), std::string("an older pack"));
}

TEST(a_pack_left_by_an_unfinished_older_rename_is_adopted_with_its_log) {
  test_support::TempDir temp("editor-roll-half");
  std::string doc;
  std::string painted;
  {
    JournalStack s(temp.path());
    Base b = prepare(s);
    doc = b.doc;
    painted = tiles(s, b.doc);
  }
  const std::string dir = journal_dir(temp.path());
  test_support::make_legacy(dir, doc);
  {
    std::ofstream wal(dir + "/" + doc + ".wal", std::ios::binary | std::ios::app);
    wal << frame_wal_record(Json{{"kind", "recover"}, {"document_id", doc}, {"from", doc}, {"to", "D7"}, {"revision", 2},
                                 {"journal_id", "j-2"}, {"time_ms", 1}}
                                .dump());
  }
  std::filesystem::rename(dir + "/" + doc + ".wal", dir + "/D7.wal");
  std::ofstream(dir + "/D7.pack", std::ios::binary) << "";
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", "D7"}});
  REQUIRE(rec.ok());
  CHECK(tiles(s, rec.result()["document_id"]) == painted);
  CHECK(s.call("document.recover", {{"journal_id", doc}}).code() == "INVALID_ARGUMENT" ||
        s.call("document.recover", {{"journal_id", doc}}).result()["recovery"].value("already_open", false));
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

TEST(a_layer_record_with_an_unknown_knockout_is_damage) {
  // The typed check of a record's layer nodes covers knockout and background (M459): a known value replays, a
  // value of the wrong type or an unknown name is damage at that record.
  const Json cases[] = {Json("deep"), Json("sideways"), Json(7)};
  for (const Json &value : cases) {
    test_support::TempDir temp("editor-knockout-field");
    std::string doc;
    std::string layer;
    {
      JournalStack s(temp.path());
      Base b = prepare(s);
      doc = b.doc;
      layer = b.layer;
    }
    const std::string log = test_support::tail_log(journal_dir(temp.path()), doc);
    Json nodes;
    for (const Json &record : test_support::wal_json(log)) {
      if (record.contains("nodes") && record["nodes"].is_array() && !record["nodes"].empty()) {
        nodes = record["nodes"];
      }
    }
    REQUIRE(nodes.is_array() && nodes.size() == 2);
    nodes[1]["knockout"] = value;
    nodes[0]["background"] = true;
    {
      std::ofstream wal(log, std::ios::binary | std::ios::app);
      wal << frame_wal_record(Json{{"kind", "commit"},
                                   {"document_id", doc},
                                   {"revision", 3},
                                   {"time_ms", 1},
                                   {"transaction_id", "tx-knockout"},
                                   {"nodes", nodes}}
                                  .dump());
    }
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", doc}});
    if (value == Json("deep")) {
      REQUIRE(rec.ok());
      CHECK_EQ(rec.result()["recovery"]["restored_revision"].get<std::uint64_t>(), std::uint64_t{3});
      CHECK_EQ(rec.result()["nodes"][1]["knockout"].get<std::string>(), std::string("deep"));
      CHECK(rec.result()["nodes"][0].value("background", false));
    } else {
      CHECK_EQ(rec.code(), std::string("INTERRUPTED"));
    }
  }
}
