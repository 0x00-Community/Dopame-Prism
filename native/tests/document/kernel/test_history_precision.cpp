#include "harness.hpp"
#include "journal_stack.hpp"
#include "wal_lines.hpp"

#include <string>

using namespace editor;
using service_env::Call;
using test_support::JournalStack;

namespace {

Json op(const char *name, const std::string &target, Json args) {
  return Json{{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

struct Deep {
  std::string doc;
  std::string layer;
  std::uint64_t rev = 0;
};

Deep make_deep(JournalStack &s, const std::string &tag) {
  Deep d;
  d.doc = s.call("document.create", {{"name", "Deep"}, {"width", 96}, {"height", 64}, {"background", "white"}}).result()["document_id"];
  d.layer = s.call("document.snapshot", {{"document_id", d.doc}}).result()["nodes"][0]["id"];
  const Json gradient{{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", 96}, {"y1", 0}, {"from", {0, 0, 0, 255}},
                      {"to", {9, 9, 9, 255}}, {"opacity", 1}};
  CHECK(s.commit(d.doc, d.rev++, Json::array({op("image.mode", "", {{"depth", 16}})}), "deep-mode" + tag).ok());
  CHECK(s.commit(d.doc, d.rev++, Json::array({op("gradient.apply", d.layer, gradient)}), "deep-ramp" + tag).ok());
  return d;
}

Json noise(const std::string &layer) {
  return Json::array({op("filter.apply", layer,
                         {{"kind", "add_noise"}, {"amount", 0.2}, {"distribution", "uniform"}, {"monochromatic", false}, {"seed", 3}})});
}

Json invert(const std::string &layer) { return Json::array({op("adjust.apply", layer, {{"kind", "invert"}})}); }

Json history(JournalStack &s, const std::string &doc) {
  Call h = s.call("history.list", {{"document_id", doc}});
  CHECK(h.ok());
  return h.ok() ? h.result() : Json{{"entries", Json::array()}, {"base_precision", Json::array()}};
}

bool has_loss(const Json &notes, const char *op) {
  for (const Json &n : notes) {
    if (n.value("op", "") == op) {
      return true;
    }
  }
  return false;
}

Json recovered(const std::string &dir, const std::string &doc, std::string &new_id) {
  JournalStack s(dir);
  Call rec = s.call("document.recover", {{"journal_id", doc}});
  CHECK(rec.ok());
  if (!rec.ok()) {
    return Json{{"entries", Json::array()}, {"base_precision", Json::array()}};
  }
  new_id = rec.result()["document_id"];
  const Json h = history(s, new_id);
  s.journal.close(new_id);
  return h;
}

}

TEST(history_precision_survives_a_worker_restart_as_base_precision) {
  test_support::TempDir temp("editor-precision");
  Deep d;
  {
    JournalStack s(temp.path());
    d = make_deep(s, "-1");
    REQUIRE(s.commit(d.doc, d.rev++, noise(d.layer), "deep-noise-" + d.doc).ok());
    REQUIRE(s.commit(d.doc, d.rev++, invert(d.layer), "deep-invert-" + d.doc).ok());
    const Json h = history(s, d.doc);
    CHECK(has_loss(h["entries"][2]["precision"], "filter.apply"));
    CHECK(h["entries"][3]["precision"].empty());
    CHECK(h["base_precision"].empty());
    s.journal.close(d.doc);
  }
  std::string id;
  const Json h = recovered(temp.path(), d.doc, id);
  CHECK(h["entries"].empty());
  CHECK_EQ(h["base_precision"].size(), std::size_t{1});
  CHECK(has_loss(h["base_precision"], "filter.apply"));
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", id}});
    REQUIRE(rec.ok());
    const std::string again = rec.result()["document_id"];
    const std::uint64_t rev = rec.result()["revision"];
    const std::string layer = rec.result()["nodes"][0]["id"];
    REQUIRE(s.commit(again, rev, invert(layer), "deep-after").ok());
    CHECK(has_loss(history(s, again)["base_precision"], "filter.apply"));
    s.journal.close(again);
    id = again;
  }
  std::string last;
  CHECK(has_loss(recovered(temp.path(), id, last)["base_precision"], "filter.apply"));
}

TEST(history_precision_follows_undo_and_redo_into_the_journal) {
  test_support::TempDir temp("editor-precision");
  Deep d;
  {
    JournalStack s(temp.path());
    d = make_deep(s, "-2");
    REQUIRE(s.commit(d.doc, d.rev++, noise(d.layer), "deep-noise-" + d.doc).ok());
    REQUIRE(s.call("edit.undo", {{"document_id", d.doc}, {"expected_revision", d.rev++}}).ok());
    s.journal.close(d.doc);
  }
  std::string id;
  CHECK(recovered(temp.path(), d.doc, id)["base_precision"].empty());
  {
    JournalStack s(temp.path());
    d = make_deep(s, "-3");
    REQUIRE(s.commit(d.doc, d.rev++, noise(d.layer), "deep-noise-" + d.doc).ok());
    REQUIRE(s.call("edit.undo", {{"document_id", d.doc}, {"expected_revision", d.rev++}}).ok());
    REQUIRE(s.call("edit.redo", {{"document_id", d.doc}, {"expected_revision", d.rev++}}).ok());
    s.journal.close(d.doc);
  }
  CHECK(has_loss(recovered(temp.path(), d.doc, id)["base_precision"], "filter.apply"));
}

TEST(history_precision_is_kept_by_checkpoints_and_purges) {
  test_support::TempDir temp("editor-precision");
  Deep d;
  {
    JournalStack s(temp.path());
    s.kernel.persistence().set_compaction(1, 0.0);
    d = make_deep(s, "-4");
    REQUIRE(s.commit(d.doc, d.rev++, noise(d.layer), "deep-noise-" + d.doc).ok());
    s.settle(d.doc);
    REQUIRE(s.commit(d.doc, d.rev++, invert(d.layer), "deep-invert-" + d.doc).ok());
    s.settle(d.doc);
    std::string text;
    for (const std::string &log : test_support::wal_chain(s.journal, d.doc)) {
      text += test_support::file_text(log);
    }
    CHECK(text.find("\"kind\":\"checkpoint\"") != std::string::npos);
    CHECK(text.find("precision_state") != std::string::npos);
    s.journal.close(d.doc);
  }
  std::string id;
  CHECK(has_loss(recovered(temp.path(), d.doc, id)["base_precision"], "filter.apply"));
  {
    JournalStack s(temp.path());
    d = make_deep(s, "-5");
    REQUIRE(s.commit(d.doc, d.rev++, noise(d.layer), "deep-noise-" + d.doc).ok());
    REQUIRE(s.call("history.purge", {{"document_id", d.doc}}).ok());
    const Json h = history(s, d.doc);
    CHECK(h["entries"].empty());
    CHECK(has_loss(h["base_precision"], "filter.apply"));
    s.journal.close(d.doc);
  }
}
