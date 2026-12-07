#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

using namespace editor;
using service_env::Call;
using test_support::ArmedFault;
using test_support::FaultMode;
using Stack = test_support::JournalStack;

namespace {

struct Doc {
  std::string id;
  std::string layer;
};

Json fill(const std::string &layer, int x) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {40, 90, 200, 255}}, {"rect", {{"x", x}, {"y", 10}, {"w", 40}, {"h", 30}}}}}}});
}

Doc open_doc(Stack &s) {
  Doc d;
  d.id = s.call("document.create", {{"name", "Durable"}, {"width", 120}, {"height", 80}, {"background", "white"}}).result()["document_id"];
  Call layer = s.commit(d.id, 0, Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}), "tx-layer");
  d.layer = s.call("document.snapshot", {{"document_id", d.id}}).result()["nodes"][1]["id"];
  if (!layer.ok()) {
    throw std::runtime_error("layer.create failed: " + layer.response.dump());
  }
  return d;
}

std::uint64_t revision(Stack &s, const std::string &doc) { return s.call("document.snapshot", {{"document_id", doc}}).result()["revision"]; }

std::uintmax_t size_of(const std::string &path) {
  std::error_code ec;
  const std::uintmax_t n = std::filesystem::file_size(path, ec);
  return ec ? 0 : n;
}

std::string detail(const Call &c, const char *field) {
  const Json &e = c.response["error"];
  return e.contains("details") ? e["details"].value(field, "") : "";
}

std::uint64_t recovered_revision(const std::string &dir) {
  Stack s(dir);
  Json journals = s.call("journal.list", Json::object()).result()["journals"];
  if (journals.size() != 1) {
    return 0;
  }
  Call rec = s.call("document.recover", {{"journal_id", journals[0]["journal_id"]}});
  return rec.ok() ? rec.result()["revision"].get<std::uint64_t>() : 0;
}

}

TEST(journal_fsync_failure_rolls_the_record_back_and_is_not_cached) {
  test_support::TempDir temp("editor-durable");
  std::uintmax_t before = 0;
  {
    Stack s(temp.path());
    const Doc d = open_doc(s);
    before = size_of(test_support::tail_log(s.journal.directory(), d.id));
    Call failed;
    {
      ArmedFault fsync("wal.fsync", 1, FaultMode::Fail);
      failed = s.commit(d.id, 1, fill(d.layer, 10), "tx-fsync");
    }
    CHECK(!failed.ok());
    CHECK_EQ(detail(failed, "reason"), std::string("journal"));
    CHECK_EQ(detail(failed, "outcome"), std::string("not_committed"));
    CHECK_EQ(size_of(test_support::tail_log(s.journal.directory(), d.id)), before);
    CHECK_EQ(revision(s, d.id), static_cast<std::uint64_t>(1));
  }
  CHECK_EQ(recovered_revision(temp.path()), static_cast<std::uint64_t>(1));

  test_support::TempDir again("editor-durable");
  Stack s(again.path());
  const Doc d = open_doc(s);
  {
    ArmedFault fsync("wal.fsync", 1, FaultMode::Fail);
    CHECK(!s.commit(d.id, 1, fill(d.layer, 10), "tx-fsync").ok());
  }
  Call retry = s.commit(d.id, 1, fill(d.layer, 10), "tx-fsync");
  CHECK(retry.ok());
  CHECK_EQ(revision(s, d.id), static_cast<std::uint64_t>(2));
  CHECK(s.call("edit.undo", {{"document_id", d.id}, {"expected_revision", 2}}).ok());
}

TEST(journal_rollback_failure_leaves_the_document_read_only_with_an_unknown_outcome) {
  test_support::TempDir temp("editor-durable");
  Stack s(temp.path());
  const Doc d = open_doc(s);
  Call failed;
  {
    ArmedFault fsync("wal.fsync", 1, FaultMode::Fail);
    ArmedFault rollback("wal.rollback", 1, FaultMode::Fail);
    failed = s.commit(d.id, 1, fill(d.layer, 10), "tx-unknown");
  }
  CHECK(!failed.ok());
  CHECK_EQ(detail(failed, "reason"), std::string("journal"));
  CHECK_EQ(detail(failed, "outcome"), std::string("unknown"));
  CHECK(failed.code() != "REVISION_CONFLICT" && failed.code() != "INVALID_ARGUMENT");
  CHECK(s.journal.broken(d.id));

  // The same key stays pending: its first attempt may be on disk, so it is neither run again nor refused.
  Call retry = s.commit(d.id, 1, fill(d.layer, 10), "tx-unknown");
  CHECK_EQ(detail(retry, "outcome"), std::string("unknown"));
  CHECK(retry.response.value("replayed", false));
  CHECK_EQ(s.call("request.status", {{"idempotency_key", "tx-unknown"}}).result().value("status", ""),
           std::string("uncertain"));
  // A new request is refused because the document is read-only, which is not a final answer for its key.
  Call other = s.commit(d.id, 1, fill(d.layer, 60), "tx-other");
  CHECK(other.code() == "PERMISSION_DENIED");
  CHECK(other.response["error"]["details"].value("read_only", false));
  CHECK_EQ(s.call("request.status", {{"idempotency_key", "tx-other"}}).result().value("status", ""),
           std::string("unknown"));
  CHECK(s.call("edit.undo", {{"document_id", d.id}, {"expected_revision", 1}}).code() == "PERMISSION_DENIED");
  CHECK(s.call("document.snapshot", {{"document_id", d.id}}).ok());
  CHECK(s.call("composite.read", {{"document_id", d.id}}).ok());
}

TEST(a_committed_change_never_answers_with_an_error) {
  test_support::TempDir temp("editor-durable");
  Stack s(temp.path());
  const Doc d = open_doc(s);
  Call built;
  {
    ArmedFault reply("reply.build", 1, FaultMode::Throw);
    built = s.commit(d.id, 1, fill(d.layer, 10), "tx-build");
    CHECK_EQ(test_support::fault_hits("reply.build"), 1);
  }
  CHECK(built.ok());
  CHECK(built.ok() && built.result().value("partial", false) && built.result().value("committed", false));
  CHECK(built.ok() && built.result()["revision"] == 2 && built.result()["transaction_id"] == "tx-build");
  Call replayed = s.commit(d.id, 1, fill(d.layer, 10), "tx-build");
  CHECK(replayed.ok() && replayed.result() == built.result());
  CHECK_EQ(revision(s, d.id), static_cast<std::uint64_t>(2));

  Call sealed;
  {
    ArmedFault seal("reply.before", 1, FaultMode::Throw);
    sealed = s.commit(d.id, 2, fill(d.layer, 50), "tx-seal");
  }
  CHECK(sealed.ok() && sealed.result().value("partial", false) && sealed.result()["revision"] == 3);

  Call kept;
  {
    ArmedFault keep("reply.keep", 1, FaultMode::Throw);
    kept = s.commit(d.id, 3, fill(d.layer, 70), "tx-keep");
    CHECK_EQ(test_support::fault_hits("reply.keep"), 1);
  }
  CHECK(kept.ok() && kept.result()["revision"] == 4);

  Call undone;
  {
    ArmedFault reply("reply.build", 1, FaultMode::Throw);
    undone = s.call("edit.undo", {{"document_id", d.id}, {"expected_revision", 4}}, "undo-build");
  }
  CHECK(undone.ok() && undone.result().value("partial", false) && undone.result()["revision"] == 5);
  CHECK_EQ(revision(s, d.id), static_cast<std::uint64_t>(5));
}

TEST(journal_syncs_the_directory_after_create_publish_and_unlink) {
  test_support::TempDir temp("editor-durable");
  {
    Stack s(temp.path());
    test_support::disarm_faults();
    const Doc d = open_doc(s);
    CHECK(test_support::fault_hits("dir.synced") >= 1);
    CHECK(test_support::fault_hits("manifest.published") >= 1);
    s.kernel.persistence().set_compaction(1, 0.0);
    test_support::disarm_faults();
    CHECK(s.commit(d.id, 1, fill(d.layer, 10), "tx-compact").ok());
    s.settle(d.id);
    CHECK(test_support::fault_hits("checkpoint.installed") >= 1);
    CHECK(test_support::fault_hits("checkpoint.retired") >= 1);
  }
  Stack s(temp.path());
  Json journals = s.call("journal.list", Json::object()).result()["journals"];
  REQUIRE(journals.size() == 1);
  const std::string old_id = journals[0]["journal_id"];
  const std::string tail = test_support::wal_chain(s.journal, old_id).back();
  std::ofstream(tail, std::ios::app) << "R1 99 0000";
  const std::uintmax_t torn = size_of(tail);
  test_support::disarm_faults();
  Call rec = s.call("document.recover", {{"journal_id", old_id}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), static_cast<std::uint64_t>(2));
  CHECK_EQ(size_of(tail), torn);
  CHECK(test_support::fault_hits("manifest.published") >= 1);
  CHECK(test_support::fault_hits("dir.synced") >= 1);
  test_support::disarm_faults();
  CHECK(s.call("document.close", {{"document_id", rec.result()["document_id"]}}).ok());
  CHECK(test_support::fault_hits("dir.synced") >= 1);
  CHECK(s.call("journal.list", Json::object()).result()["journals"].empty());
  for (const auto &e : std::filesystem::directory_iterator(temp.path() + "/journal")) {
    const std::string name = e.path().filename().string();
    if (name != "requests.log") {
      testing::report(__FILE__, __LINE__, "closing the document left the journal file " + name);
    }
  }
}

namespace {

std::vector<std::string> kept_names(Stack &s) {
  std::vector<std::string> out;
  const Json list = s.call("journal.list", Json::object()).result();
  for (const Json &k : list["health"]["kept_files"]) {
    out.push_back(k["name"]);
  }
  std::sort(out.begin(), out.end());
  return out;
}

}

TEST(journal_keeps_and_reports_checkpoint_temporaries_left_by_a_crash) {
  test_support::TempDir temp("editor-durable");
  const std::string dir = temp.path() + "/journal";
  std::filesystem::create_directories(dir);
  for (const char *name : {"D7.wal.tmp", "D7.pack.tmp", "D8.wal", "notes.tmp.txt"}) {
    std::ofstream(dir + "/" + name) << "x";
  }
  Stack s(temp.path());
  for (const char *name : {"D7.wal.tmp", "D7.pack.tmp", "D8.wal", "notes.tmp.txt"}) {
    CHECK(std::filesystem::exists(dir + "/" + name));
  }
  CHECK(kept_names(s) == std::vector<std::string>({"D7.pack.tmp", "D7.wal.tmp", "D8.wal"}));
  Call created = s.call("document.create", {{"name", "After"}, {"width", 64}, {"height", 64}, {"background", "white"}});
  CHECK(created.ok() && created.result()["document_id"] == "D9");
}

TEST(journal_keeps_and_reports_segments_that_no_journal_refers_to) {
  test_support::TempDir temp("editor-durable");
  const std::string dir = temp.path() + "/journal";
  std::string chained;
  {
    Stack s(temp.path());
    const Doc d = open_doc(s);
    s.kernel.persistence().set_compaction(1, 0.0);
    CHECK(s.commit(d.id, 1, fill(d.layer, 10), "tx-compact").ok());
    s.settle(d.id);
    const std::vector<std::string> chain = test_support::wal_chain(s.journal, d.id);
    REQUIRE(chain.size() == 2);
    chained = chain.back();
  }
  for (const char *name : {"D99-3-1.seg", "D99-3-1.segpack"}) {
    std::ofstream(dir + "/" + name) << "x";
  }
  Stack s(temp.path());
  CHECK(std::filesystem::exists(dir + "/D99-3-1.seg"));
  CHECK(std::filesystem::exists(dir + "/D99-3-1.segpack"));
  CHECK(std::filesystem::exists(chained));
  CHECK(kept_names(s) == std::vector<std::string>({"D99-3-1.seg", "D99-3-1.segpack"}));
  Json journals = s.call("journal.list", Json::object()).result()["journals"];
  REQUIRE(journals.size() == 1);
  Call rec = s.call("document.recover", {{"journal_id", journals[0]["journal_id"]}});
  CHECK(rec.ok() && rec.result()["revision"] == 2);
}

TEST(journal_flushes_the_device_once_the_document_is_idle) {
  test_support::TempDir temp("editor-durable");
  Stack s(temp.path());
  s.kernel.persistence().set_device_flush(true, std::chrono::milliseconds(300));
  const Doc d = open_doc(s);
  for (int i = 0; i < 4; ++i) {
    REQUIRE(s.commit(d.id, 1 + static_cast<std::uint64_t>(i), fill(d.layer, 10 + 10 * i), "tx-idle-" + std::to_string(i)).ok());
  }
  const Document &doc = s.kernel.documents().find(d.id);
  DeviceFlushStats stats = s.kernel.persistence().device_flushes(doc);
  CHECK_EQ(stats.requested, static_cast<std::uint64_t>(5));
  const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (stats.flushed != stats.requested && std::chrono::steady_clock::now() < give_up) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    stats = s.kernel.persistence().device_flushes(doc);
  }
  CHECK_EQ(stats.flushed, stats.requested);
  CHECK(stats.calls >= 1 && stats.calls < stats.requested);
}
