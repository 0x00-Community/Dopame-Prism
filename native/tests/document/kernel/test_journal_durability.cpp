#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

#include <filesystem>
#include <fstream>
#include <string>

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
    before = size_of(s.journal.path_for(d.id));
    Call failed;
    {
      ArmedFault fsync("wal.fsync", 1, FaultMode::Fail);
      failed = s.commit(d.id, 1, fill(d.layer, 10), "tx-fsync");
    }
    CHECK(!failed.ok());
    CHECK_EQ(detail(failed, "reason"), std::string("journal"));
    CHECK_EQ(detail(failed, "outcome"), std::string("not_committed"));
    CHECK_EQ(size_of(s.journal.path_for(d.id)), before);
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

  Call retry = s.commit(d.id, 1, fill(d.layer, 10), "tx-unknown");
  CHECK_EQ(retry.code(), std::string("PERMISSION_DENIED"));
  CHECK(s.commit(d.id, 1, fill(d.layer, 60), "tx-other").code() == "PERMISSION_DENIED");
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

TEST(journal_syncs_the_directory_after_create_unlink_and_rename) {
  test_support::TempDir temp("editor-durable");
  {
    Stack s(temp.path());
    test_support::disarm_faults();
    const Doc d = open_doc(s);
    CHECK(test_support::fault_hits("dir.synced") >= 1);
    s.kernel.persistence().set_compaction(1, 0.0);
    test_support::disarm_faults();
    CHECK(s.commit(d.id, 1, fill(d.layer, 10), "tx-compact").ok());
    CHECK(test_support::fault_hits("checkpoint.renamed") >= 1);
  }
  Stack s(temp.path());
  Json journals = s.call("journal.list", Json::object()).result()["journals"];
  REQUIRE(journals.size() == 1);
  const std::string old_id = journals[0]["journal_id"];
  std::ofstream(s.journal.path_for(old_id), std::ios::app) << "{\"kind\":\"commit\",\"tor";
  test_support::disarm_faults();
  Call rec = s.call("document.recover", {{"journal_id", old_id}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), static_cast<std::uint64_t>(2));
  CHECK(test_support::fault_hits("truncate.synced") >= 1);
  CHECK_EQ(test_support::fault_hits("recover.renamed"), 1);
  CHECK(test_support::fault_hits("dir.synced") >= 1);
  test_support::disarm_faults();
  CHECK(s.call("document.close", {{"document_id", rec.result()["document_id"]}}).ok());
  CHECK(test_support::fault_hits("dir.synced") >= 1);
  CHECK(s.call("journal.list", Json::object()).result()["journals"].empty());
}

TEST(journal_removes_checkpoint_temporaries_left_by_a_crash) {
  test_support::TempDir temp("editor-durable");
  const std::string dir = temp.path() + "/journal";
  std::filesystem::create_directories(dir);
  for (const char *name : {"D7.wal.tmp", "D7.pack.tmp", "D8.wal", "notes.tmp.txt"}) {
    std::ofstream(dir + "/" + name) << "x";
  }
  Stack s(temp.path());
  CHECK(!std::filesystem::exists(dir + "/D7.wal.tmp"));
  CHECK(!std::filesystem::exists(dir + "/D7.pack.tmp"));
  CHECK(std::filesystem::exists(dir + "/D8.wal"));
  CHECK(std::filesystem::exists(dir + "/notes.tmp.txt"));
}
