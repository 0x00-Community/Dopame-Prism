#include "harness.hpp"
#include "journal_stack.hpp"
#include "wal_lines.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using test_support::JournalStack;

namespace {

struct Made {
  std::string doc;
  std::string wal;
  std::vector<std::uint64_t> ends;
  std::vector<std::uint64_t> revisions;
};

Json fill(const std::string &layer, int x, std::uint8_t r) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {r, 90, 200, 255}}, {"rect", {{"x", x}, {"y", 4}, {"w", 20}, {"h", 20}}}}}}});
}

std::uint64_t size_of(const std::string &path) { return static_cast<std::uint64_t>(std::filesystem::file_size(path)); }

Made make(JournalStack &s, int commits) {
  Made m;
  m.doc = s.call("document.create", {{"name", "Frames"}, {"width", 96}, {"height", 64}, {"background", "white"}}).result()["document_id"];
  m.wal = s.journal.path_for(m.doc);
  m.ends.push_back(size_of(m.wal));
  m.revisions.push_back(0);
  Call layer = s.commit(m.doc, 0, Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}), "frames-layer");
  CHECK(layer.ok());
  m.ends.push_back(size_of(m.wal));
  m.revisions.push_back(1);
  const std::string id = s.call("document.snapshot", {{"document_id", m.doc}}).result()["nodes"][1]["id"];
  for (int i = 0; i < commits; ++i) {
    const std::uint64_t rev = m.revisions.back();
    CHECK(s.commit(m.doc, rev, fill(id, 4 + 10 * i, static_cast<std::uint8_t>(40 * i)), "frames-" + std::to_string(i)).ok());
    m.ends.push_back(size_of(m.wal));
    m.revisions.push_back(rev + 1);
  }
  s.journal.close(m.doc);
  return m;
}

void write_text(const std::string &path, const std::string &text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
}

Call recover(const std::string &dir, const std::string &id, bool truncate = false) {
  JournalStack s(dir);
  Json payload{{"journal_id", id}};
  if (truncate) {
    payload["truncate_corrupt"] = true;
  }
  return s.call("document.recover", payload);
}

bool cut_then_recover_record(const std::string &path, const std::string &whole, std::uint64_t start) {
  const std::string now = test_support::file_text(path);
  if (now.size() <= start || now.compare(0, start, whole, 0, start) != 0) {
    return false;
  }
  const WalFrame tail = read_wal_frame(now.data(), now.size(), start);
  if (tail.kind != WalFrameKind::Framed || tail.next != now.size()) {
    return false;
  }
  return Json::parse(now.substr(tail.json, tail.size), nullptr, false).value("kind", "") == "recover";
}

std::string strip_frames(const std::string &path) {
  std::string out;
  for (const std::string &line : test_support::wal_lines(path)) {
    out += line + "\n";
  }
  return out;
}

}

TEST(wal_cut_anywhere_in_the_last_record_recovers_the_one_before) {
  test_support::TempDir temp("editor-frames");
  Made m;
  {
    JournalStack s(temp.path());
    m = make(s, 3);
  }
  const std::string whole = test_support::file_text(m.wal);
  const std::string pack_path = JournalStack(temp.path()).journal.pack_path(m.doc);
  const std::string pack = test_support::file_text(pack_path);
  const std::uint64_t start = m.ends[m.ends.size() - 2];
  int checked = 0;
  for (std::uint64_t cut = start; cut < whole.size(); ++cut) {
    write_text(m.wal, whole.substr(0, cut));
    write_text(pack_path, pack);
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", m.doc}});
    const bool good = rec.ok() && rec.result()["revision"] == m.revisions[m.revisions.size() - 2] &&
                      cut_then_recover_record(s.journal.path_for(rec.result()["document_id"]), whole, start);
    if (!good) {
      testing::report(__FILE__, __LINE__, "cut at " + std::to_string(cut) + " answered " + rec.response.dump().substr(0, 300));
      return;
    }
    s.call("document.close", {{"document_id", rec.result()["document_id"]}});
    ++checked;
  }
  CHECK_EQ(checked, static_cast<int>(whole.size() - start));
}

TEST(wal_damage_in_the_middle_keeps_the_file_and_reports_where) {
  test_support::TempDir temp("editor-frames");
  Made m;
  {
    JournalStack s(temp.path());
    m = make(s, 4);
  }
  const std::string whole = test_support::file_text(m.wal);
  const std::string pack = test_support::file_text(JournalStack(temp.path()).journal.pack_path(m.doc));
  const std::uint64_t start = m.ends[2];
  const std::uint64_t end = m.ends[3];
  const std::size_t revision_digit = whole.find("\"revision\":", start) + 11;
  REQUIRE(revision_digit < end);
  const std::vector<std::uint64_t> spots{start, start + 3, start + 9, start + 20, revision_digit, (start + end) / 2, end - 2, end - 1};
  for (std::uint64_t at : spots) {
    std::string bad = whole;
    if (at == revision_digit) {
      bad[at] = bad[at] == '9' ? '1' : static_cast<char>(bad[at] + 1);
      CHECK(read_wal_frame(bad.data(), bad.size(), start).kind == WalFrameKind::Bad);
      const std::size_t open = bad.find('{', start);
      CHECK(Json::parse(bad.substr(open, end - 1 - open), nullptr, false).is_object());
    } else {
      bad[at] = bad[at] == '\n' ? ' ' : static_cast<char>(bad[at] ^ 0x01);
    }
    write_text(m.wal, bad);
    Call rec = recover(temp.path(), m.doc);
    CHECK_EQ(rec.code(), std::string("INTERRUPTED"));
    const Json details = rec.response["error"].value("details", Json::object());
    CHECK_EQ(details.value("reason", ""), std::string("corrupt"));
    CHECK_EQ(details.value("offset", std::uint64_t{0}), start);
    CHECK_EQ(details.value("last_good_revision", std::uint64_t{99}), m.revisions[2]);
    CHECK(test_support::file_text(m.wal) == bad);
    {
      JournalStack s(temp.path());
      CHECK(test_support::file_text(s.journal.pack_path(m.doc)) == pack);
      const Json listed = s.call("journal.list", Json::object()).result()["journals"];
      REQUIRE(listed.size() == 1);
      CHECK_EQ(listed[0]["damaged"]["offset"].get<std::uint64_t>(), start);
    }
  }
  std::string bad = whole;
  bad[(start + end) / 2] ^= 0x04;
  write_text(m.wal, bad);
  Call kept = recover(temp.path(), m.doc, true);
  REQUIRE(kept.ok());
  CHECK_EQ(kept.result()["revision"].get<std::uint64_t>(), m.revisions[2]);
  JournalStack s(temp.path());
  CHECK(cut_then_recover_record(s.journal.path_for(kept.result()["document_id"]), bad, start));
}

TEST(wal_simulated_power_loss_torn_sector_and_tail) {
  test_support::TempDir temp("editor-frames");
  Made m;
  {
    JournalStack s(temp.path());
    m = make(s, 3);
  }
  const std::string whole = test_support::file_text(m.wal);
  const std::uint64_t last = m.ends[m.ends.size() - 2];
  std::string torn = whole;
  const std::uint64_t sector = (whole.size() - 1) / 512 * 512;
  for (std::uint64_t i = std::max<std::uint64_t>(sector, last); i < whole.size(); ++i) {
    torn[i] = '\0';
  }
  write_text(m.wal, torn);
  Call tail = recover(temp.path(), m.doc);
  REQUIRE(tail.ok());
  CHECK_EQ(tail.result()["revision"].get<std::uint64_t>(), m.revisions[m.revisions.size() - 2]);

  test_support::TempDir temp2("editor-frames");
  {
    JournalStack s(temp2.path());
    m = make(s, 3);
  }
  const std::string again = test_support::file_text(m.wal);
  std::string middle = again;
  const std::uint64_t from = m.ends[2];
  for (std::uint64_t i = from + 5; i < std::min<std::uint64_t>(from + 517, m.ends[3] - 1); ++i) {
    middle[i] = '\0';
  }
  write_text(m.wal, middle);
  Call damaged = recover(temp2.path(), m.doc);
  CHECK_EQ(damaged.code(), std::string("INTERRUPTED"));
  CHECK_EQ(damaged.response["error"]["details"].value("offset", std::uint64_t{0}), from);
  CHECK(test_support::file_text(m.wal) == middle);
}

TEST(wal_newline_framed_journals_still_open_and_upgrade_at_the_next_checkpoint) {
  test_support::TempDir temp("editor-frames");
  Made m;
  {
    JournalStack s(temp.path());
    m = make(s, 2);
  }
  const std::string legacy = strip_frames(m.wal);
  REQUIRE(legacy.front() == '{');
  write_text(m.wal, legacy);
  std::string doc;
  std::uint64_t rev = 0;
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", m.doc}});
    REQUIRE(rec.ok());
    CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), m.revisions.back());
    doc = rec.result()["document_id"];
    rev = rec.result()["revision"];
    const std::string layer = rec.result()["nodes"][1]["id"];
    REQUIRE(s.commit(doc, rev, fill(layer, 60, 9), "frames-after").ok());
    ++rev;
    const std::string text = test_support::file_text(s.journal.path_for(doc));
    CHECK(text.compare(0, legacy.size(), legacy) == 0);
    CHECK(text.compare(legacy.size(), 3, "R1 ") == 0);
    s.journal.close(doc);
  }
  {
    JournalStack s(temp.path());
    Call rec = s.call("document.recover", {{"journal_id", doc}});
    REQUIRE(rec.ok());
    CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), rev);
    doc = rec.result()["document_id"];
    s.kernel.persistence().set_compaction(1, 0.0);
    const std::string layer = rec.result()["nodes"][1]["id"];
    REQUIRE(s.commit(doc, rev, fill(layer, 70, 19), "frames-upgrade").ok());
    ++rev;
    s.settle(doc);
    const std::string text = test_support::file_text(s.journal.path_for(doc));
    CHECK(text.compare(0, 3, "R1 ") == 0);
    CHECK(text.find("\n{") == std::string::npos);
    s.journal.close(doc);
  }
  Call rec = recover(temp.path(), doc);
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), rev);
}

TEST(wal_a_newline_framed_record_after_a_framed_one_ends_the_log) {
  test_support::TempDir temp("editor-frames");
  Made m;
  {
    JournalStack s(temp.path());
    m = make(s, 2);
  }
  const std::string whole = test_support::file_text(m.wal);
  const std::vector<std::string> lines = test_support::wal_lines(m.wal);
  write_text(m.wal, whole.substr(0, m.ends[m.ends.size() - 2]) + lines.back() + "\n");
  Call rec = recover(temp.path(), m.doc);
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["revision"].get<std::uint64_t>(), m.revisions[m.revisions.size() - 2]);
}
