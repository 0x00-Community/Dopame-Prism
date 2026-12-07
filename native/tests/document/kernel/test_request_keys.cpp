// The request-key contract (M458, docs/native.md §6.120): reservations, uncertain outcomes, permanent stamps,
// receipts published without failing after the commit record, and conflicts that compare the target apart from
// the result.

#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

#include "editor/assets/codecs/png_codec.hpp"

#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using test_support::ArmedFault;
using test_support::FaultMode;

namespace {

using Stack = test_support::JournalStack;

Json create_payload() { return {{"name", "Keys"}, {"width", 32}, {"height", 24}, {"background", "white"}}; }

Json fill(const std::string &layer, std::uint8_t r) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {r, 90, 200, 255}}, {"rect", {{"x", 2}, {"y", 2}, {"w", 10}, {"h", 8}}}}}}});
}

std::string status(Stack &s, const std::string &key) {
  return s.call("request.status", {{"idempotency_key", key}}).result().value("status", "");
}

std::string outcome(const Call &c) {
  return c.response.contains("error") && c.response["error"].contains("details")
             ? c.response["error"]["details"].value("outcome", "")
             : "";
}

std::size_t journal_count(Stack &s) { return s.call("journal.list", Json::object()).result()["journals"].size(); }

std::size_t open_count(Stack &s) {
  std::size_t n = 0;
  s.kernel.documents().for_each([&](Document &) { ++n; });
  return n;
}

struct Png {
  std::string sha;
  std::uint64_t size = 0;
  std::vector<std::uint8_t> bytes;
};

Png png(std::uint8_t shade) {
  std::vector<std::uint8_t> rgba(16 * 12 * 4, shade);
  const ByteBuffer encoded = encode_png(rgba.data(), 16, 12, 16 * 4, nullptr);
  Png p;
  p.bytes.assign(encoded.begin(), encoded.end());
  p.sha = to_hex(sha256(p.bytes.data(), p.bytes.size()));
  p.size = p.bytes.size();
  return p;
}

std::string upload(Stack &s, const Png &p) { return s.assets.put("in.png", "image/png", p.bytes.data(), p.bytes.size()).id; }

std::string layer_of(Stack &s, const std::string &doc) {
  return s.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][0]["id"];
}

enum class Make { Create, Open, Duplicate };

const char *name_of(Make m) { return m == Make::Create ? "create" : m == Make::Open ? "open" : "duplicate"; }

Call make(Stack &s, Make m, const std::string &key, const std::string &source, const Png &image) {
  if (m == Make::Create) {
    return s.call("document.create", create_payload(), key);
  }
  if (m == Make::Open) {
    return s.call("document.open", {{"asset_sha256", image.sha}, {"asset_size", image.size}, {"name", "in.png"}}, key);
  }
  return s.call("document.duplicate", {{"document_id", source}}, key);
}

}

TEST(a_keyed_create_open_or_duplicate_whose_first_record_is_not_settled_makes_one_document) {
  for (Make m : {Make::Create, Make::Open, Make::Duplicate}) {
    const std::string what = name_of(m);
    test_support::TempDir temp("editor-keys-unsettled");
    const Png image = png(90);
    std::string source;
    std::size_t before = 0;
    {
      Stack s(temp.path());
      (void)upload(s, image);
      if (m == Make::Duplicate) {
        source = s.call("document.create", create_payload()).result()["document_id"];
      }
      before = journal_count(s);
      const std::size_t opened = open_count(s);
      Call first;
      {
        ArmedFault fsync("wal.fsync", 1, FaultMode::Fail);
        ArmedFault rollback("wal.rollback", 1, FaultMode::Fail);
        first = make(s, m, "make-k", source, image);
        CHECK_EQ(test_support::fault_hits("wal.rollback"), 1);
      }
      CHECK(!first.ok());
      if (outcome(first) != "unknown") {
        testing::report(__FILE__, __LINE__, what + ": the first attempt answered " + first.response.dump());
      }
      CHECK_EQ(status(s, "make-k"), std::string("uncertain"));
      // The same key neither runs again nor is refused for good: it waits for a restart to read the journal.
      Call retry = make(s, m, "make-k", source, image);
      CHECK(!retry.ok() && retry.response.value("replayed", false) && outcome(retry) == "unknown");
      CHECK_EQ(open_count(s), opened);
    }
    Stack s(temp.path());
    (void)upload(s, image);
    if (journal_count(s) != before + (m == Make::Duplicate ? 2 : 1)) {
      testing::report(__FILE__, __LINE__, what + ": journals after the restart " +
                                             s.call("journal.list", Json::object()).result()["journals"].dump());
    }
    CHECK_EQ(status(s, "make-k"), std::string("committed"));
    if (m == Make::Duplicate) {
      Call reopened = s.call("document.recover", {{"journal_id", source}});
      REQUIRE(reopened.ok());
      source = reopened.result()["document_id"];
    }
    Call again = make(s, m, "make-k", source, image);
    if (!again.ok() || !again.response.value("replayed", false)) {
      testing::report(__FILE__, __LINE__, what + ": the retry after the restart answered " + again.response.dump());
    }
    CHECK_EQ(journal_count(s), before + (m == Make::Duplicate ? 2 : 1) - (m == Make::Duplicate ? 1 : 0));
  }
}

TEST(a_keyed_create_open_or_duplicate_that_fails_after_its_record_answers_committed) {
  // A failure once the first record is on disk (here an allocation failure right after the install) does not
  // undo the commit: the answer is the receipt, marked degraded, and the same key replays it.
  for (Make m : {Make::Create, Make::Open, Make::Duplicate}) {
    const std::string what = name_of(m);
    test_support::TempDir temp("editor-keys-install");
    const Png image = png(120);
    Stack s(temp.path());
    (void)upload(s, image);
    std::string source;
    if (m == Make::Duplicate) {
      source = s.call("document.create", create_payload()).result()["document_id"];
    }
    Call first;
    {
      ArmedFault late(m == Make::Open ? "reply.before" : "install.published", 1, FaultMode::Throw);
      first = make(s, m, "late-k", source, image);
    }
    if (!first.ok() || !first.result().contains("document_id")) {
      testing::report(__FILE__, __LINE__, what + ": the first attempt answered " + first.response.dump());
      continue;
    }
    const std::string made = first.result()["document_id"];
    CHECK(s.kernel.documents().get(made) != nullptr);
    Call retry = make(s, m, "late-k", source, image);
    CHECK(retry.ok() && retry.response.value("replayed", false) && retry.result()["document_id"] == made);
    CHECK_EQ(status(s, "late-k"), std::string("committed"));
  }
}

TEST(a_receipt_published_before_a_failure_survives_a_checkpoint_and_a_restart) {
  test_support::TempDir temp("editor-keys-checkpoint");
  std::string doc;
  {
    Stack s(temp.path());
    s.kernel.persistence().set_compaction(1, 0.0, 2.0);
    doc = s.call("document.create", create_payload(), "make-c").result()["document_id"];
    const std::string layer = layer_of(s, doc);
    Call painted;
    {
      ArmedFault late("commit.published", 1, FaultMode::Throw);
      painted = s.commit(doc, 0, fill(layer, 200), "tx-late");
    }
    CHECK(painted.ok() && painted.result()["revision"] == 1);
    REQUIRE(s.commit(doc, 1, fill(layer, 60), "tx-next").ok());
    s.settle(doc);
  }
  Stack s(temp.path());
  CHECK_EQ(status(s, "tx-late"), std::string("committed"));
  CHECK_EQ(status(s, "make-c"), std::string("committed"));
  CHECK(s.call("document.create", create_payload(), "make-c").response.value("replayed", false));
}

TEST(a_create_key_outlives_the_receipt_window_close_and_discard) {
  test_support::TempDir temp("editor-keys-window");
  std::string doc;
  {
    Stack s(temp.path());
    s.kernel.persistence().set_compaction(512, 0.0, 2.0);
    Call made = s.call("document.create", create_payload(), "make-w");
    REQUIRE(made.ok());
    doc = made.result()["document_id"];
    const std::string layer = layer_of(s, doc);
    // One more keyed commit on the same document than the receipt window holds, through the real RPCs.
    for (std::uint64_t i = 0; i <= kReceiptWindow; ++i) {
      Call c = s.commit(doc, i, fill(layer, static_cast<std::uint8_t>(i)), "w-" + std::to_string(i));
      if (!c.ok()) {
        testing::report(__FILE__, __LINE__, "commit " + std::to_string(i) + " answered " + c.response.dump());
        return;
      }
    }
    CHECK(s.kernel.persistence().receipts().find("make-w") == nullptr);
    Call retry = s.call("document.create", create_payload(), "make-w");
    CHECK(retry.ok() && retry.response.value("replayed", false) && retry.result()["document_id"] == doc);
    s.settle(doc);
  }
  {
    Stack s(temp.path());
    CHECK(s.kernel.persistence().receipts().find("make-w") == nullptr);
    CHECK_EQ(status(s, "make-w"), std::string("committed"));
    Call retry = s.call("document.create", create_payload(), "make-w");
    CHECK(retry.ok() && retry.response.value("replayed", false) && retry.result()["document_id"] == doc);
    CHECK_EQ(journal_count(s), static_cast<std::size_t>(1));
    CHECK(s.call("journal.discard", {{"journal_id", doc}}, "discard-w").ok());
  }
  Stack s(temp.path());
  CHECK_EQ(journal_count(s), static_cast<std::size_t>(0));
  CHECK_EQ(status(s, "make-w"), std::string("committed"));
  Call retry = s.call("document.create", create_payload(), "make-w");
  CHECK(retry.ok() && retry.response.value("replayed", false));
  CHECK_EQ(open_count(s), static_cast<std::size_t>(0));
  CHECK(s.call("document.create", create_payload(), "make-w-2").ok());
}

TEST(redo_and_preview_drop_answer_committed_when_they_fail_after_the_sync) {
  test_support::TempDir temp("editor-keys-steps");
  std::string doc;
  {
    Stack s(temp.path());
    doc = s.call("document.create", create_payload()).result()["document_id"];
    const std::string layer = layer_of(s, doc);
    REQUIRE(s.commit(doc, 0, fill(layer, 10), "tx-a").ok());
    REQUIRE(s.call("edit.undo", {{"document_id", doc}, {"expected_revision", 1}}, "undo-a").ok());
    Call redo;
    {
      ArmedFault late("commit.published", 1, FaultMode::Throw);
      redo = s.call("edit.redo", {{"document_id", doc}, {"expected_revision", 2}}, "redo-a");
    }
    CHECK(redo.ok() && redo.result()["revision"] == 3);
    Call again = s.call("edit.redo", {{"document_id", doc}, {"expected_revision", 2}}, "redo-a");
    CHECK(again.ok() && again.response.value("replayed", false) && again.result()["revision"] == 3);
    // A preview, then its drop failing after the sync.
    Json tx{{"schema_version", "1.0"},
            {"transaction_id", "tx-p"},
            {"document_id", doc},
            {"expected_revision", 3},
            {"origin", "human"},
            {"label", "preview"},
            {"preview", true},
            {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
            {"operations", fill(layer, 99)}};
    REQUIRE(s.call("edit.commit", {{"document_id", doc}, {"transaction", tx}}, "tx-p").ok());
    Call drop;
    {
      ArmedFault late("commit.published", 1, FaultMode::Throw);
      drop = s.call("edit.preview.drop", {{"document_id", doc}, {"transaction_id", "tx-p"}, {"expected_revision", 4}},
                    "drop-p");
    }
    CHECK(drop.ok() && drop.result()["revision"] == 5);
    Call dropped = s.call("edit.preview.drop", {{"document_id", doc}, {"transaction_id", "tx-p"}, {"expected_revision", 4}},
                          "drop-p");
    CHECK(dropped.ok() && dropped.response.value("replayed", false));
  }
  Stack s(temp.path());
  CHECK_EQ(status(s, "redo-a"), std::string("committed"));
  CHECK_EQ(status(s, "drop-p"), std::string("committed"));
}

TEST(a_key_conflicts_on_another_target_method_or_payload_but_not_on_the_result) {
  test_support::TempDir temp("editor-keys-conflicts");
  Stack s(temp.path());
  const std::string d1 = s.call("document.create", create_payload()).result()["document_id"];
  // The duplicate's source is its target; the copy it made is its result and never matches a retry.
  Call dup = s.call("document.duplicate", {{"document_id", d1}}, "dup-k");
  REQUIRE(dup.ok());
  const std::string d2 = dup.result()["document_id"];
  CHECK(s.call("document.duplicate", {{"document_id", d1}}, "dup-k").response.value("replayed", false));
  CHECK_EQ(s.call("document.duplicate", {{"document_id", d2}}, "dup-k").code(), std::string("IDEMPOTENCY_CONFLICT"));
  // The same key on another method, durable or not.
  CHECK_EQ(s.commit(d2, 0, fill(layer_of(s, d2), 5), "dup-k").code(), std::string("IDEMPOTENCY_CONFLICT"));
  CHECK_EQ(s.call("asset.begin", {{"size", 16}, {"name", "x.png"}, {"mime", "image/png"}}, "dup-k").code(),
           std::string("IDEMPOTENCY_CONFLICT"));
  CHECK_EQ(s.call("document.create", create_payload(), "dup-k").code(), std::string("IDEMPOTENCY_CONFLICT"));
  // A rejection keeps its target: the same key on another document conflicts, the same request replays.
  Json bad = fill(layer_of(s, d1), 7);
  bad[0]["args"]["color"] = "not a colour";
  const Call rejected = s.commit(d1, 0, bad, "rej-k");
  if (rejected.code() != "INVALID_ARGUMENT") {
    testing::report(__FILE__, __LINE__, "the bad commit answered " + rejected.response.dump());
  }
  CHECK(s.commit(d1, 0, bad, "rej-k").response.value("replayed", false));
  CHECK_EQ(s.commit(d2, 0, bad, "rej-k").code(), std::string("IDEMPOTENCY_CONFLICT"));
  // A request without the target the key was used with conflicts too.
  CHECK_EQ(s.call("edit.undo", {{"expected_revision", 0}}, "rej-k").code(), std::string("IDEMPOTENCY_CONFLICT"));
  // A non-durable key reused by a durable request.
  REQUIRE(s.call("asset.begin", {{"size", 16}, {"name", "y.png"}, {"mime", "image/png"}}, "asset-k").ok());
  CHECK_EQ(s.call("document.create", create_payload(), "asset-k").code(), std::string("IDEMPOTENCY_CONFLICT"));
}

TEST(durable_conflicts_survive_a_restart_through_the_stamps) {
  test_support::TempDir temp("editor-keys-restart-conflicts");
  std::string d1;
  {
    Stack s(temp.path());
    d1 = s.call("document.create", create_payload(), "make-r").result()["document_id"];
    REQUIRE(s.call("document.duplicate", {{"document_id", d1}}, "dup-r").ok());
  }
  Stack s(temp.path());
  CHECK_EQ(s.call("asset.begin", {{"size", 16}, {"name", "x.png"}, {"mime", "image/png"}}, "make-r").code(),
           std::string("IDEMPOTENCY_CONFLICT"));
  Json other = create_payload();
  other["width"] = 33;
  CHECK_EQ(s.call("document.create", other, "make-r").code(), std::string("IDEMPOTENCY_CONFLICT"));
  CHECK(s.call("document.create", create_payload(), "make-r").response.value("replayed", false));
  CHECK_EQ(s.call("document.duplicate", {{"document_id", "D9"}}, "dup-r").code(), std::string("IDEMPOTENCY_CONFLICT"));
}

TEST(a_place_named_by_content_is_the_same_request_under_a_new_lease) {
  test_support::TempDir temp("editor-keys-place");
  const Png image = png(200);
  std::string doc;
  std::string layer;
  Json place;
  {
    Stack s(temp.path());
    doc = s.call("document.create", create_payload()).result()["document_id"];
    layer = layer_of(s, doc);
    (void)upload(s, image);
    place = Json::array({Json{{"op", "image.place"},
                              {"target_id", ""},
                              {"args", {{"asset_sha256", image.sha}, {"asset_size", image.size}, {"name", "Placed"}}}}});
    Call first = s.commit(doc, 0, place, "tx-place");
    if (!first.ok()) {
      testing::report(__FILE__, __LINE__, "the place answered " + first.response.dump());
      return;
    }
    s.settle(doc);
  }
  Stack s(temp.path());
  // A new process has no lease for the image. The request names it by content, so the resend is byte-identical
  // and is answered from its receipt without the image or the document.
  Call again = s.commit(doc, 0, place, "tx-place");
  CHECK(again.ok() && again.response.value("replayed", false) && again.result()["revision"] == 1);
  Json changed = place;
  changed[0]["args"]["asset_size"] = image.size + 1;
  CHECK_EQ(s.commit(doc, 0, changed, "tx-place").code(), std::string("IDEMPOTENCY_CONFLICT"));
  // Named by a lease, a request cannot even be compared once the lease is gone.
  Json by_lease = place;
  by_lease[0]["args"] = {{"asset_id", "A1"}, {"name", "Placed"}};
  CHECK_EQ(s.commit(doc, 0, by_lease, "tx-lease").code(), std::string("NOT_FOUND"));
  CHECK_EQ(status(s, "tx-lease"), std::string("unknown"));
  // A new place by content runs once the image is uploaded again.
  const std::string reopened = s.call("document.recover", {{"journal_id", doc}}).result()["document_id"];
  CHECK_EQ(s.commit(reopened, 1, place, "tx-place-2").code(), std::string("NOT_FOUND"));
  (void)upload(s, image);
  Call fresh = s.commit(reopened, 1, place, "tx-place-2");
  if (!fresh.ok() || fresh.response.value("replayed", false) || fresh.result()["revision"] != 2) {
    testing::report(__FILE__, __LINE__, "the new place answered " + fresh.response.dump());
  }
}

TEST(an_unsettled_create_stays_taken_when_its_answer_cannot_be_built) {
  // The first record is neither on disk for certain nor rolled back, and building the answer fails too: the
  // reservation is still open, so the key must not be freed for a second run.
  test_support::TempDir temp("editor-keys-unsettled-reply");
  Stack s(temp.path());
  const std::size_t before = journal_count(s);
  {
    ArmedFault fsync("wal.fsync", 1, FaultMode::Fail);
    ArmedFault rollback("wal.rollback", 1, FaultMode::Fail);
    ArmedFault keep("reply.keep", 1, FaultMode::Throw);
    (void)s.call("document.create", create_payload(), "unsettled-k");
    CHECK_EQ(test_support::fault_hits("reply.keep"), 1);
  }
  CHECK_EQ(status(s, "unsettled-k"), std::string("uncertain"));
  Call retry = s.call("document.create", create_payload(), "unsettled-k");
  CHECK(!retry.ok() && outcome(retry) == "unknown");
  CHECK_EQ(open_count(s), std::size_t{0});
  CHECK(journal_count(s) <= before + 1);
}

TEST(a_rejected_recover_stays_rejected_after_a_restart) {
  test_support::TempDir temp("editor-keys-recover-rejected");
  std::string id;
  {
    Stack s(temp.path());
    id = s.call("document.create", create_payload(), "recover-src").result()["document_id"];
    Call refused = s.call("document.recover", {{"journal_id", id}}, "recover-k");
    CHECK_EQ(refused.code(), std::string("INVALID_ARGUMENT"));
    // A synced write after it, so the best-effort rejection is on disk.
    REQUIRE(s.call("document.create", create_payload(), "recover-sync").ok());
  }
  Stack s(temp.path());
  Call again = s.call("document.recover", {{"journal_id", id}}, "recover-k");
  CHECK_EQ(again.code(), std::string("INVALID_ARGUMENT"));
  CHECK_EQ(open_count(s), std::size_t{0});
}
