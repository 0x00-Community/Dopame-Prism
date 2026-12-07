#include "harness.hpp"
#include "journal_stack.hpp"

#include "editor/document/kernel/receipts.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>

using namespace editor;
using service_env::Call;
using test_support::JournalStack;

namespace {

Json fill(const std::string &layer, int x, std::uint8_t r) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {r, 90, 200, 255}}, {"rect", {{"x", x}, {"y", 4}, {"w", 20}, {"h", 20}}}}}}});
}

struct Doc {
  std::string id;
  std::string layer;
  std::uint64_t revision = 0;
};

Doc prepare(JournalStack &s) {
  Doc d;
  d.id = s.call("document.create", {{"name", "Receipts"}, {"width", 96}, {"height", 64}, {"background", "white"}}, "rc-create")
             .result()["document_id"];
  Call layer = s.commit(d.id, 0, Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}), "rc-layer");
  d.layer = layer.result()["snapshot"]["nodes"][1]["id"];
  d.revision = 1;
  return d;
}

bool restored(const Call &c, std::uint64_t revision) {
  return c.ok() && c.response.value("replayed", false) && c.result().value("restored", false) &&
         c.result().value("revision", std::uint64_t{0}) == revision;
}

}

TEST(receipt_a_commit_retried_after_a_restart_replays_its_receipt) {
  test_support::TempDir temp("editor-receipts");
  Doc d;
  {
    JournalStack s(temp.path());
    d = prepare(s);
    REQUIRE(s.commit(d.id, d.revision, fill(d.layer, 10, 200), "rc-paint").ok());
  }
  JournalStack s(temp.path());
  Call before = s.commit(d.id, d.revision, fill(d.layer, 10, 200), "rc-paint");
  CHECK(restored(before, d.revision + 1));
  CHECK_EQ(before.result().value("document_id", ""), d.id);
  CHECK_EQ(before.result().value("transaction_id", ""), std::string("rc-paint"));
  Call rec = s.call("document.recover", {{"journal_id", d.id}});
  REQUIRE(rec.ok());
  const std::string now = rec.result()["document_id"];
  CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), d.revision + 1);
  Call after = s.commit(now, d.revision, fill(d.layer, 10, 200), "rc-paint");
  CHECK(restored(after, d.revision + 1));
  CHECK_EQ(after.result().value("document_id", ""), now);
  CHECK_EQ(s.call("document.snapshot", {{"document_id", now}}).result()["revision"].get<std::uint64_t>(), d.revision + 1);
  CHECK(restored(s.call("document.create", {{"name", "Receipts"}, {"width", 96}, {"height", 64}, {"background", "white"}}, "rc-create"), 0));
  int open = 0;
  s.kernel.documents().for_each([&](Document &) { ++open; });
  CHECK_EQ(open, 1);
}

TEST(receipt_an_undo_retried_after_a_restart_is_not_applied_twice) {
  test_support::TempDir temp("editor-receipts");
  Doc d;
  {
    JournalStack s(temp.path());
    d = prepare(s);
    REQUIRE(s.commit(d.id, d.revision, fill(d.layer, 10, 200), "rc-paint").ok());
    REQUIRE(s.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.revision + 1}}, "rc-undo").ok());
  }
  JournalStack s(temp.path());
  Call rec = s.call("document.recover", {{"journal_id", d.id}});
  REQUIRE(rec.ok());
  const std::string now = rec.result()["document_id"];
  Call again = s.call("edit.undo", {{"document_id", now}, {"expected_revision", d.revision + 1}}, "rc-undo");
  CHECK(restored(again, d.revision + 2));
  CHECK_EQ(s.call("document.snapshot", {{"document_id", now}}).result()["revision"].get<std::uint64_t>(), d.revision + 2);
}

TEST(receipt_the_first_of_300_commits_survives_the_cache_and_a_compaction) {
  test_support::TempDir temp("editor-receipts");
  Doc d;
  std::string doc;
  {
    JournalStack s(temp.path());
    d = prepare(s);
    for (int i = 0; i < 300; ++i) {
      if (i == 200) {
        s.kernel.persistence().set_compaction(1, 0.0);
      }
      REQUIRE(s.commit(d.id, d.revision, fill(d.layer, (i * 7) % 70, static_cast<std::uint8_t>(i)), "rc-many-" + std::to_string(i)).ok());
      ++d.revision;
      if (i == 200) {
        s.settle(d.id);
        s.kernel.persistence().set_compaction(UINT64_MAX, 1e9);
      }
    }
    CHECK(s.service.cached_keys() <= kIdempotencyCapacity);
    Call first = s.commit(d.id, 1, fill(d.layer, 0, 0), "rc-many-0");
    CHECK(restored(first, 2));
    const std::vector<Json> base = test_support::journal_records(s.journal.directory(), d.id);
    REQUIRE(!base.empty());
    CHECK_EQ(base.front().value("kind", ""), std::string("checkpoint"));
    CHECK(base.front()["receipts"].size() >= 200u);
  }
  JournalStack s(temp.path());
  Call first = s.commit(d.id, 1, fill(d.layer, 0, 0), "rc-many-0");
  CHECK(restored(first, 2));
  Call last = s.commit(d.id, d.revision - 1, fill(d.layer, (299 * 7) % 70, static_cast<std::uint8_t>(299)), "rc-many-299");
  CHECK(restored(last, d.revision));
}

TEST(receipt_the_same_key_with_another_payload_is_a_conflict) {
  test_support::TempDir temp("editor-receipts");
  Doc d;
  {
    JournalStack s(temp.path());
    d = prepare(s);
    REQUIRE(s.commit(d.id, d.revision, fill(d.layer, 10, 200), "rc-paint").ok());
    Call changed = s.commit(d.id, d.revision, fill(d.layer, 10, 201), "rc-paint");
    CHECK_EQ(changed.code(), std::string("IDEMPOTENCY_CONFLICT"));
    CHECK_EQ(s.call("document.snapshot", {{"document_id", d.id}}).result()["revision"].get<std::uint64_t>(), d.revision + 1);
    Call same = s.commit(d.id, d.revision, fill(d.layer, 10, 200), "rc-paint");
    CHECK(same.ok() && same.response.value("replayed", false));
  }
  std::string other_doc;
  {
    JournalStack s(temp.path());
    other_doc = s.call("document.create", {{"name", "Other"}, {"width", 96}, {"height", 64}, {"background", "white"}}).result()["document_id"];
    Call moved = s.commit(other_doc, d.revision, fill(d.layer, 10, 200), "rc-paint");
    CHECK_EQ(moved.code(), std::string("IDEMPOTENCY_CONFLICT"));
  }
  JournalStack s(temp.path());
  Call moved = s.commit(other_doc, d.revision, fill(d.layer, 10, 200), "rc-paint");
  CHECK_EQ(moved.code(), std::string("IDEMPOTENCY_CONFLICT"));
  Call changed = s.commit(d.id, d.revision, fill(d.layer, 10, 201), "rc-paint");
  CHECK_EQ(changed.code(), std::string("IDEMPOTENCY_CONFLICT"));
  Call other = s.call("edit.undo", {{"document_id", d.id}, {"expected_revision", d.revision + 1}}, "rc-paint");
  CHECK_EQ(other.code(), std::string("IDEMPOTENCY_CONFLICT"));
}

TEST(receipt_a_rejected_request_stays_rejected_after_a_restart) {
  test_support::TempDir temp("editor-receipts");
  Doc d;
  {
    JournalStack s(temp.path());
    d = prepare(s);
    REQUIRE(s.commit(d.id, d.revision, fill(d.layer, 10, 200), "rc-paint").ok());
    Call stale = s.commit(d.id, d.revision, fill(d.layer, 30, 9), "rc-stale");
    CHECK_EQ(stale.code(), std::string("REVISION_CONFLICT"));
    const Json now = s.call("request.status", {{"idempotency_key", "rc-stale"}}).result();
    CHECK_EQ(now.value("status", ""), std::string("rejected"));
  }
  JournalStack s(temp.path());
  const Json status = s.call("request.status", {{"idempotency_key", "rc-stale"}}).result();
  CHECK_EQ(status.value("status", ""), std::string("rejected"));
  CHECK_EQ(status["error"].value("code", ""), std::string("REVISION_CONFLICT"));
  const Json committed = s.call("request.status", {{"idempotency_key", "rc-paint"}}).result();
  CHECK_EQ(committed.value("status", ""), std::string("committed"));
  CHECK_EQ(committed.value("revision", std::uint64_t{0}), d.revision + 1);
  CHECK_EQ(committed.value("document_id", ""), d.id);
  CHECK_EQ(s.call("request.status", {{"idempotency_key", "rc-never"}}).result().value("status", ""), std::string("unknown"));
  CHECK_EQ(s.call("request.status", {{"idempotency_key", ""}}).code(), std::string("INVALID_ARGUMENT"));
  Call rec = s.call("document.recover", {{"journal_id", d.id}});
  REQUIRE(rec.ok());
  const std::string now = rec.result()["document_id"];
  Call again = s.commit(now, d.revision, fill(d.layer, 30, 9), "rc-stale");
  CHECK_EQ(again.code(), std::string("REVISION_CONFLICT"));
  CHECK(again.response.value("replayed", false));
  CHECK_EQ(s.call("document.snapshot", {{"document_id", now}}).result()["revision"].get<std::uint64_t>(), d.revision + 1);
  Call changed = s.commit(now, d.revision, fill(d.layer, 31, 9), "rc-stale");
  CHECK_EQ(changed.code(), std::string("IDEMPOTENCY_CONFLICT"));
}

TEST(receipt_a_cold_recover_retry_attaches_without_another_record) {
  test_support::TempDir temp("editor-receipts");
  Doc d;
  {
    JournalStack s(temp.path());
    d = prepare(s);
    REQUIRE(s.commit(d.id, d.revision, fill(d.layer, 10, 200), "rc-paint").ok());
  }
  std::string to;
  std::uint64_t revision = 0;
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", d.id}}, "rc-recover");
    REQUIRE(rec.ok());
    to = rec.result()["document_id"];
    revision = rec.result()["revision"];
  }
  const std::string dir = temp.path() + "/journal";
  const std::size_t records = test_support::journal_records(dir, to).size();
  REQUIRE(records > 0);
  for (int round = 0; round < 2; ++round) {
    JournalStack s(temp.path());
    Json journals = s.call("journal.list", Json::object()).result()["journals"];
    REQUIRE(journals.size() == 1);
    CHECK_EQ(journals[0].value("journal_id", ""), to);
    const std::string fresh =
        s.call("document.create", {{"name", "Fresh"}, {"width", 8}, {"height", 8}}).result().value("document_id", "");
    CHECK(!fresh.empty() && fresh != to && fresh != d.id);
    Call retry = s.call("document.recover", {{"journal_id", d.id}}, "rc-recover");
    REQUIRE(retry.ok());
    CHECK_EQ(retry.result()["revision"].get<std::uint64_t>(), revision);
    CHECK_EQ(retry.result()["document_id"].get<std::string>(), to);
    CHECK_EQ(retry.result()["recovery"].value("renamed_to", ""), to);
    CHECK(retry.result()["recovery"].value("attached", false));
    CHECK_EQ(s.call("document.close", {{"document_id", fresh}}).ok(), true);
  }
  CHECK_EQ(test_support::journal_records(dir, to).size(), records);
}

TEST(receipt_index_build_at_startup_reads_a_1000_record_journal) {
  test_support::TempDir temp("editor-receipts");
  Doc d;
  {
    JournalStack s(temp.path());
    s.kernel.persistence().set_compaction(UINT64_MAX, 1e9);
    d = prepare(s);
    for (int i = 0; i < 1000; ++i) {
      REQUIRE(s.commit(d.id, d.revision, fill(d.layer, (i * 7) % 70, static_cast<std::uint8_t>(i)),
                       "tx-1765000000000-" + std::to_string(100000 + i))
                  .ok());
      ++d.revision;
    }
  }
  const auto start = std::chrono::steady_clock::now();
  JournalStack s(temp.path());
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  CHECK_EQ(s.kernel.persistence().receipts().size(), std::size_t{1002});
  RECORD("startup with one 1002-record journal: kernel ready in " + std::to_string(static_cast<int>(ms + 0.5)) + " ms, " +
         std::to_string(s.kernel.persistence().receipts().bytes() / 1024) + " KiB of receipts");
}

TEST(receipt_index_keeps_a_bounded_window_per_journal) {
  ReceiptIndex index;
  for (std::size_t i = 0; i < kReceiptWindow + 904; ++i) {
    ReceiptRecord r;
    r.key = "tx-" + std::to_string(1700000000000 + i) + "-0123456789abcdef";
    r.method = "edit.commit";
    r.digest = std::string(64, 'a');
    r.revision = i + 1;
    r.transaction_id = r.key;
    index.add("D1", std::move(r));
  }
  CHECK_EQ(index.size(), kReceiptWindow);
  CHECK(index.find("tx-1700000000000-0123456789abcdef") == nullptr);
  CHECK(index.find("tx-" + std::to_string(1700000000000 + kReceiptWindow + 903) + "-0123456789abcdef") != nullptr);
  CHECK_EQ(index.window_json("D1").size(), kReceiptWindow);
  index.rename("D1", "D7");
  CHECK_EQ(index.alias("D1"), std::string("D7"));
  CHECK_EQ(index.window_json("D7").size(), kReceiptWindow);
  const std::size_t bytes = index.bytes();
  RECORD("receipt index: " + std::to_string(index.size()) + " records in one full window, about " +
         std::to_string(bytes / 1024) + " KiB (" + std::to_string(bytes / index.size()) + " bytes per record)");
  CHECK(bytes < std::size_t{4} << 20);
  index.drop("D7");
  CHECK_EQ(index.size(), 0u);
}
