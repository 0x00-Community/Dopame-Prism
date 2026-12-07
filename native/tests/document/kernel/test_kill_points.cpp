#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

#include "editor/assets/codecs/png_codec.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace editor;
using service_env::Call;
using test_support::ArmedFault;
using test_support::FaultMode;

namespace {

using Stack = test_support::JournalStack;

enum class Op { Commit, Checkpoint, Recheckpoint, Repartial, During, Undo, Create, Duplicate, Open };

struct Row {
  const char *point;
  Op op;
  int delta;
  int nth = 1;
};

constexpr const char *kTarget = "tx-kill";
constexpr const char *kUndoKey = "undo-kill";
constexpr const char *kCreateKey = "create-kill";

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

Json fill(const std::string &layer, int x, std::uint8_t r) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {r, 90, 200, 255}}, {"rect", {{"x", x}, {"y", 40}, {"w", 150}, {"h", 120}}}}}}});
}

Json flood(const std::string &layer, std::uint8_t r) {
  return Json::array({Json{{"op", "fill.apply"},
                           {"target_id", layer},
                           {"args", {{"color", {r, 40, 90, 255}}, {"rect", {{"x", 0}, {"y", 0}, {"w", 300}, {"h", 200}}}}}}});
}

Json create_payload() { return {{"name", "Kill"}, {"width", 300}, {"height", 200}, {"background", "white"}}; }

// The image a kill row opens: a gradient, so a lost or doubled tile shows in the pixel hash.
struct Image {
  std::vector<std::uint8_t> bytes;
  std::string sha;
};

const Image &image() {
  static const Image made = [] {
    constexpr int w = 300;
    constexpr int h = 200;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        std::uint8_t *p = &rgba[(static_cast<std::size_t>(y) * w + x) * 4];
        p[0] = static_cast<std::uint8_t>(x);
        p[1] = static_cast<std::uint8_t>(y);
        p[2] = static_cast<std::uint8_t>(x ^ y);
        p[3] = 255;
      }
    }
    const ByteBuffer encoded = encode_png(rgba.data(), w, h, w * 4, nullptr);
    Image i;
    i.bytes.assign(encoded.begin(), encoded.end());
    i.sha = to_hex(sha256(i.bytes.data(), i.bytes.size()));
    return i;
  }();
  return made;
}

void upload(Stack &s) { (void)s.assets.put("in.png", "image/png", image().bytes.data(), image().bytes.size()); }

Call open_image(Stack &s) {
  return s.call("document.open", {{"asset_sha256", image().sha}, {"asset_size", image().bytes.size()}, {"name", "in.png"}},
                kCreateKey);
}

Base prepare(Stack &s) {
  Base b;
  b.doc = s.call("document.create", create_payload()).result()["document_id"];
  Call layer = s.commit(b.doc, 0, Json::array({Json{{"op", "layer.create"}, {"target_id", ""}, {"args", {{"name", "Paint"}}}}}), "tx-layer");
  b.layer = s.call("document.snapshot", {{"document_id", b.doc}}).result()["nodes"][1]["id"];
  Call painted = s.commit(b.doc, 1, fill(b.layer, 10, 200), "tx-base");
  b.revision = painted.ok() ? painted.result()["revision"].get<std::uint64_t>() : 0;
  need(layer.ok() && painted.ok() && b.revision == 2, "the base document could not be prepared");
  return b;
}

bool twice(Op op) { return op == Op::Recheckpoint || op == Op::Repartial; }

constexpr int kJunk = 3;

std::uint64_t base_revision(Op op) {
  if (op == Op::Repartial) {
    return 3 + kJunk;
  }
  return twice(op) || op == Op::During ? 3 : 2;
}

bool compacts(Op op) { return twice(op) || op == Op::Checkpoint || op == Op::During; }

void advance(Stack &s, Base &b) {
  Call first = s.commit(b.doc, b.revision, fill(b.layer, 60, 140), "tx-first");
  need(first.ok() && first.result()["revision"] == b.revision + 1, "the first commit could not be made");
  b.revision += 1;
}

void bury(Stack &s, Base &b) {
  for (int i = 0; i < kJunk; ++i) {
    Call junk = s.commit(b.doc, b.revision, flood(b.layer, static_cast<std::uint8_t>(20 + 30 * i)), "tx-junk-" + std::to_string(i));
    need(junk.ok(), "a junk commit could not be made");
    b.revision += 1;
  }
}

Call target(Stack &s, const Base &b, Op op, const std::string &doc) {
  if (op == Op::Undo) {
    return s.call("edit.undo", {{"document_id", doc}, {"expected_revision", b.revision}}, kUndoKey);
  }
  return s.commit(doc, b.revision, fill(b.layer, 120, 30), kTarget);
}

std::string state_hash(Stack &s, const std::string &doc) {
  Json snap = s.call("document.snapshot", {{"document_id", doc}}).result();
  std::string all = std::to_string(snap["revision"].get<std::uint64_t>());
  for (const Json &n : snap["nodes"]) {
    Call l = s.call("layer.read", {{"document_id", doc}, {"layer_id", n["id"]}});
    all += "|" + n["id"].get<std::string>() + ":" + to_hex(sha256(l.binary.bytes(), l.binary.size));
  }
  Call c = s.call("composite.read", {{"document_id", doc}});
  return all + "|" + to_hex(sha256(c.binary.bytes(), c.binary.size));
}

std::string tile_hash(Stack &s, const std::string &doc) {
  std::string all = state_hash(s, doc);
  return all.substr(all.find('|'));
}

int records_with(const std::vector<std::string> &chain, const std::string &key) {
  int n = 0;
  for (const std::string &wal : chain) {
    for (const Json &r : test_support::wal_json(wal)) {
      if (!r.is_object()) {
        continue;
      }
      if (r.contains("request") && r["request"].value("idempotency_key", "") == key) {
        ++n;
      }
      if (r.contains("receipts")) {
        for (const Json &w : r["receipts"]) {
          n += w.value("idempotency_key", "") == key ? 1 : 0;
        }
      }
    }
  }
  return n;
}

bool restored(const Call &c, std::uint64_t revision) {
  return c.ok() && c.response.value("replayed", false) && c.result().value("restored", false) &&
         c.result().value("revision", std::uint64_t{0}) == revision;
}

std::vector<std::string> temporaries(const std::string &dir) {
  std::vector<std::string> out;
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(dir + "/journal", ec)) {
    const std::string name = e.path().filename().string();
    if (name.find(".tmp") != std::string::npos) {
      out.push_back(name);
    }
  }
  return out;
}

bool temporaries_kept_and_reported(Stack &s, const std::string &dir) {
  std::vector<std::string> reported;
  const Json list = s.call("journal.list", Json::object()).result();
  for (const Json &k : list["health"]["kept_files"]) {
    const std::string name = k["name"];
    if (name.find(".tmp") != std::string::npos) {
      reported.push_back(name);
    }
  }
  std::vector<std::string> present = temporaries(dir);
  std::sort(reported.begin(), reported.end());
  std::sort(present.begin(), present.end());
  return reported == present;
}

struct Reference {
  std::string before;
  std::string after;
};

Reference reference(Op op) {
  test_support::TempDir temp("editor-kill-ref");
  Stack s(temp.path());
  Base b = prepare(s);
  if (twice(op) || op == Op::During) {
    advance(s, b);
  }
  if (op == Op::Repartial) {
    bury(s, b);
  }
  Reference r;
  r.before = tile_hash(s, b.doc);
  need(target(s, b, op, b.doc).ok(), "the un-killed reference run failed");
  r.after = tile_hash(s, b.doc);
  return r;
}

const std::string &opened_reference() {
  static const std::string hash = [] {
    test_support::TempDir temp("editor-kill-open-ref");
    Stack s(temp.path());
    upload(s);
    Call opened = open_image(s);
    need(opened.ok(), "the un-killed reference open failed");
    return tile_hash(s, opened.result()["document_id"]);
  }();
  return hash;
}

int run_child(const std::string &dir, const Row &row) {
  std::fflush(nullptr);
  const pid_t pid = ::fork();
  if (pid == 0) {
    int code = 3;
    try {
      Stack s(dir);
      if (row.op == Op::Create) {
        arm_fault(row.point, row.nth, FaultMode::Exit);
        (void)s.call("document.create", create_payload(), kCreateKey);
      } else if (row.op == Op::Open) {
        upload(s);
        arm_fault(row.point, row.nth, FaultMode::Exit);
        (void)open_image(s);
      } else if (row.op == Op::Duplicate) {
        Base b = prepare(s);
        arm_fault(row.point, row.nth, FaultMode::Exit);
        (void)s.call("document.duplicate", {{"document_id", b.doc}}, kCreateKey);
      } else {
        Base b = prepare(s);
        if (compacts(row.op)) {
          s.kernel.persistence().set_compaction(1, 0.0, 2.0);
        }
        if (twice(row.op)) {
          advance(s, b);
          s.settle(b.doc);
        }
        if (row.op == Op::Repartial) {
          s.kernel.persistence().set_compaction(UINT64_MAX, 0.0, 0.5);
          bury(s, b);
          s.kernel.persistence().set_compaction(1, 0.0, 0.5);
        }
        arm_fault(row.point, row.nth, row.op == Op::During ? FaultMode::Hold : FaultMode::Exit);
        if (row.op == Op::During) {
          advance(s, b);
        }
        (void)target(s, b, row.op, b.doc);
        test_support::release_held_faults();
        s.settle(b.doc);
      }
      (void)EDITOR_FAULT("reply.after");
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

void check_row(const Row &row) {
  const char *const kinds[] = {" (commit)", " (compaction)", " (second full compaction)", " (second partial compaction)", " (commit during compaction)", " (undo)", " (create)", " (duplicate)", " (open)"};
  const std::string what = std::string(row.point) + "#" + std::to_string(row.nth) + kinds[static_cast<int>(row.op)];
  const std::uint64_t base = base_revision(row.op);
  test_support::TempDir temp("editor-kill");
  const std::string dir = temp.path();
  const int exit = run_child(dir, row);
  if (exit != test_support::kKilledExit) {
    testing::report(__FILE__, __LINE__, what + ": the kill point was not reached (child exit " + std::to_string(exit) + ")");
    return;
  }
  Stack s(dir);
  CHECK(temporaries_kept_and_reported(s, dir));
  const std::string point = row.point;
  if (twice(row.op) && (point == "checkpoint.installed" || point == "checkpoint.retiring" || point == "checkpoint.retired")) {
    bool kept_pack = false;
    for (const test_support::JournalFiles &f : test_support::journal_layouts(dir + "/journal")) {
      kept_pack = kept_pack || !f.layout["packs"].empty();
    }
    if (kept_pack != (row.op == Op::Repartial)) {
      testing::report(__FILE__, __LINE__, what + (kept_pack ? ": a full compaction kept an old pack" : ": the partial compaction kept no old pack"));
    }
  }
  Json journals = s.call("journal.list", Json::object()).result()["journals"];
  if (row.op == Op::Create || row.op == Op::Duplicate || row.op == Op::Open) {
    const std::size_t extra = row.op == Op::Duplicate ? 1 : 0;
    CHECK_EQ(journals.size(), static_cast<std::size_t>(row.delta) + extra);
    std::string made;
    std::uint64_t made_revision = 0;
    for (const Json &j : journals) {
      if (extra == 0 || j["records"].get<std::size_t>() == 1) {
        made = j["journal_id"];
        made_revision = j["revision"];
      }
    }
    std::string source;
    if (extra == 1) {
      for (const Json &j : journals) {
        source = j["journal_id"] != made ? j["journal_id"].get<std::string>() : source;
      }
      if (source.empty()) {
        source = journals[0]["journal_id"];
      }
      Call opened = s.call("document.recover", {{"journal_id", source}});
      REQUIRE(opened.ok());
      source = opened.result()["document_id"];
    }
    if (row.delta == 1 && extra == 1) {
      CHECK_EQ(records_with(test_support::wal_chain(s.journal, made), kCreateKey), 1);
      Call rec = s.call("document.recover", {{"journal_id", made}});
      CHECK(rec.ok() && rec.result()["revision"] == made_revision);
      return;
    }
    if (row.op == Op::Open) {
      // Uploads live only as long as the worker; the page sends the file again with the retry.
      upload(s);
    }
    Call retry = row.op == Op::Open ? open_image(s)
                 : extra == 0       ? s.call("document.create", create_payload(), kCreateKey)
                                    : s.call("document.duplicate", {{"document_id", source}}, kCreateKey);
    if (row.delta == 1) {
      CHECK_EQ(records_with(test_support::wal_chain(s.journal, made), kCreateKey), 1);
      if (!restored(retry, made_revision) || retry.result()["document_id"] != made) {
        testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump());
      }
      CHECK(s.kernel.documents().get(made) == nullptr);
      Call rec = s.call("document.recover", {{"journal_id", made}});
      CHECK(rec.ok() && rec.result()["revision"] == made_revision);
      if (row.op == Op::Open && rec.ok() && tile_hash(s, rec.result()["document_id"]) != opened_reference()) {
        testing::report(__FILE__, __LINE__, what + ": the recovered image differs from an un-killed open");
      }
    } else if (!retry.ok() || retry.response.value("replayed", false)) {
      testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump());
    } else if (row.op == Op::Open && tile_hash(s, retry.result()["document_id"]) != opened_reference()) {
      testing::report(__FILE__, __LINE__, what + ": the re-run open differs from an un-killed open");
    }
    return;
  }
  REQUIRE(journals.size() == 1);
  const Reference ref = reference(row.op);
  const std::string old_id = journals[0]["journal_id"];
  const std::string key = row.op == Op::Undo ? kUndoKey : kTarget;
  const int records = records_with(test_support::wal_chain(s.journal, old_id), key);
  if (records != row.delta) {
    testing::report(__FILE__, __LINE__, what + ": " + std::to_string(records) + " records carry the request, expected " + std::to_string(row.delta));
  }
  Call rec = s.call("document.recover", {{"journal_id", old_id}});
  REQUIRE(rec.ok());
  const std::string doc = rec.result()["document_id"];
  const std::uint64_t revision = rec.result()["revision"];
  if (revision != base + static_cast<std::uint64_t>(row.delta)) {
    testing::report(__FILE__, __LINE__, what + ": recovered revision " + std::to_string(revision) + ", expected " + std::to_string(base + static_cast<std::uint64_t>(row.delta)));
  }
  if (tile_hash(s, doc) != (row.delta == 1 ? ref.after : ref.before)) {
    testing::report(__FILE__, __LINE__, what + ": recovered tiles differ from the un-killed run");
  }
  Base b;
  b.revision = base;
  b.layer = s.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
  Call retry = target(s, b, row.op, doc);
  if (row.op == Op::Undo && row.delta == 0) {
    if (retry.code() != "INVALID_ARGUMENT") {
      testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump());
    }
    CHECK_EQ(s.call("document.snapshot", {{"document_id", doc}}).result()["revision"].get<std::uint64_t>(), base);
    return;
  }
  const bool answered = row.delta == 1 ? restored(retry, base + 1)
                                       : retry.ok() && !retry.response.value("replayed", false) &&
                                             retry.result().value("revision", std::uint64_t{0}) == base + 1;
  if (!answered) {
    testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump());
  }
  Call again = target(s, b, row.op, doc);
  if (!again.ok() || !again.response.value("replayed", false) || again.result().value("revision", std::uint64_t{0}) != base + 1) {
    testing::report(__FILE__, __LINE__, what + ": the second retry answered " + again.response.dump());
  }
  CHECK_EQ(s.call("document.snapshot", {{"document_id", doc}}).result()["revision"].get<std::uint64_t>(), base + 1);
  if (tile_hash(s, doc) != ref.after) {
    testing::report(__FILE__, __LINE__, what + ": tiles after the retry differ from the un-killed run");
  }
}

constexpr Row kRows[] = {
    {"commit.applied", Op::Commit, 0},          {"pack.mid_write", Op::Commit, 0},
    {"pack.synced", Op::Commit, 0},             {"wal.mid_write", Op::Commit, 0},
    {"wal.written", Op::Commit, 1},             {"wal.synced", Op::Commit, 1},
    {"commit.published", Op::Commit, 1},        {"reply.before", Op::Commit, 1},
    {"reply.after", Op::Commit, 1},             {"log.created", Op::Checkpoint, 1},
    {"manifest.temp", Op::Checkpoint, 1},       {"manifest.linked", Op::Checkpoint, 1},
    {"manifest.published", Op::Checkpoint, 1},  {"gc.unlinked", Op::Checkpoint, 1},
    {"checkpoint.temp", Op::Checkpoint, 1},     {"manifest.linked", Op::Checkpoint, 1, 2},
    {"checkpoint.installed", Op::Checkpoint, 1}, {"gc.unlinked", Op::Checkpoint, 1, 2},
    {"checkpoint.retiring", Op::Checkpoint, 1}, {"checkpoint.retired", Op::Checkpoint, 1},
    {"manifest.published", Op::Recheckpoint, 1}, {"checkpoint.temp", Op::Recheckpoint, 1},
    {"manifest.linked", Op::Recheckpoint, 1, 2}, {"checkpoint.installed", Op::Recheckpoint, 1},
    {"checkpoint.retiring", Op::Recheckpoint, 1}, {"checkpoint.retired", Op::Recheckpoint, 1},
    {"manifest.published", Op::Repartial, 1},   {"checkpoint.temp", Op::Repartial, 1},
    {"manifest.linked", Op::Repartial, 1, 2},   {"checkpoint.installed", Op::Repartial, 1},
    {"checkpoint.retiring", Op::Repartial, 1},  {"checkpoint.retired", Op::Repartial, 1},
    {"checkpoint.temp", Op::During, 1},         {"manifest.published", Op::During, 1, 2},
    {"checkpoint.installed", Op::During, 1},    {"checkpoint.retired", Op::During, 1},
    {"wal.mid_write", Op::Undo, 0},             {"wal.written", Op::Undo, 1},
    {"wal.synced", Op::Undo, 1},                {"commit.published", Op::Undo, 1},
    {"reply.before", Op::Undo, 1},              {"log.created", Op::Create, 0},
    {"manifest.temp", Op::Create, 0},           {"manifest.linked", Op::Create, 0},
    {"manifest.published", Op::Create, 0},      {"pack.mid_write", Op::Create, 0},
    {"pack.synced", Op::Create, 0},             {"wal.mid_write", Op::Create, 0},
    {"wal.written", Op::Create, 1},             {"wal.synced", Op::Create, 1},
    {"log.created", Op::Duplicate, 0},          {"manifest.published", Op::Duplicate, 0},
    {"pack.mid_write", Op::Duplicate, 0},       {"pack.synced", Op::Duplicate, 0},
    {"wal.mid_write", Op::Duplicate, 0},        {"wal.written", Op::Duplicate, 1},
    {"reserve.synced", Op::Create, 0},          {"install.published", Op::Create, 1},
    {"reserve.synced", Op::Duplicate, 0},       {"install.published", Op::Duplicate, 1},
};

}

TEST(kill_points_leave_each_commit_applied_exactly_once_or_not_at_all) {
  for (const Row &row : kRows) {
    check_row(row);
  }
}

// Opening an image writes its first pack and record like a create, but from an uploaded file named by content, so
// a retry after the kill has to find the same image and either attach the document the kill left or open it anew.
const Row kOpenRows[] = {
    {"reserve.synced", Op::Open, 0},   {"log.created", Op::Open, 0},        {"manifest.temp", Op::Open, 0},
    {"manifest.linked", Op::Open, 0},  {"manifest.published", Op::Open, 0}, {"pack.mid_write", Op::Open, 0},
    {"pack.synced", Op::Open, 0},      {"wal.mid_write", Op::Open, 0},      {"wal.written", Op::Open, 1},
    {"wal.synced", Op::Open, 1},       {"reply.before", Op::Open, 1},
};

TEST(kill_points_leave_each_document_open_done_exactly_once_or_not_at_all) {
  for (const Row &row : kOpenRows) {
    check_row(row);
  }
}

namespace {

enum class JournalOp { Recover, Discard };

struct JournalRow {
  const char *point;
  JournalOp op;
  int delta;
};

constexpr const char *kRecoverKey = "recover-kill";
constexpr const char *kDiscardKey = "discard-kill";

std::size_t wal_files(const std::string &dir) { return test_support::journal_layouts(dir + "/journal").size(); }

Call journal_target(Stack &s, JournalOp op, const std::string &id) {
  if (op == JournalOp::Recover) {
    return s.call("document.recover", {{"journal_id", id}}, kRecoverKey);
  }
  return s.call("journal.discard", {{"journal_id", id}}, kDiscardKey);
}

void check_journal_row(const JournalRow &row) {
  const std::string what = std::string(row.point) + (row.op == JournalOp::Recover ? " (recover)" : " (discard)");
  test_support::TempDir temp("editor-kill");
  const std::string dir = temp.path();
  Base b;
  std::string reference;
  {
    Stack s(dir);
    b = prepare(s);
    reference = tile_hash(s, b.doc);
  }
  std::fflush(nullptr);
  const pid_t pid = ::fork();
  if (pid == 0) {
    int code = 3;
    try {
      Stack s(dir);
      arm_fault(row.point, 1, FaultMode::Exit);
      (void)journal_target(s, row.op, b.doc);
      (void)EDITOR_FAULT("reply.after");
      code = 0;
    } catch (...) {
      code = 4;
    }
    _exit(code);
  }
  int status = 0;
  if (pid < 0 || ::waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) != test_support::kKilledExit) {
    testing::report(__FILE__, __LINE__, what + ": the kill point was not reached");
    return;
  }
  Stack s(dir);
  CHECK(temporaries_kept_and_reported(s, dir));
  Json journals = s.call("journal.list", Json::object()).result()["journals"];
  if (row.op == JournalOp::Discard) {
    CHECK_EQ(journals.size(), static_cast<std::size_t>(1 - row.delta));
    Call retry = journal_target(s, row.op, b.doc);
    const bool answered = retry.ok() && retry.response.value("replayed", false) == (row.delta == 1);
    if (!answered) {
      testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump());
    }
    CHECK_EQ(wal_files(dir), static_cast<std::size_t>(0));
    Call again = journal_target(s, row.op, b.doc);
    CHECK(again.ok() && again.response.value("replayed", false));
    return;
  }
  REQUIRE(journals.size() == 1);
  const std::string id = journals[0]["journal_id"];
  CHECK_EQ(id != b.doc, row.delta == 1);
  CHECK_EQ(records_with(test_support::wal_chain(s.journal, id), kRecoverKey), row.delta);
  Call retry = journal_target(s, row.op, b.doc);
  if (!retry.ok() || retry.result()["revision"] != b.revision) {
    testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump().substr(0, 400));
    return;
  }
  const std::string doc = retry.result()["document_id"];
  CHECK_EQ(retry.result()["recovery"].contains("renamed_to"), row.delta == 1);
  CHECK_EQ(retry.result()["recovery"].value("attached", false), row.delta == 1);
  CHECK_EQ(records_with(test_support::wal_chain(s.journal, doc), kRecoverKey), 1);
  CHECK(tile_hash(s, doc) == reference);
  CHECK_EQ(wal_files(dir), static_cast<std::size_t>(1));
  int open = 0;
  s.kernel.documents().for_each([&](Document &) { ++open; });
  CHECK_EQ(open, 1);
  Call again = journal_target(s, row.op, b.doc);
  CHECK(again.ok() && again.response.value("replayed", false) && again.result()["document_id"] == doc);
}

constexpr JournalRow kJournalRows[] = {
    {"reserve.synced", JournalOp::Recover, 0},  {"log.created", JournalOp::Recover, 0},
    {"manifest.linked", JournalOp::Recover, 0},
    {"manifest.published", JournalOp::Recover, 0}, {"wal.mid_write", JournalOp::Recover, 0},
    {"wal.written", JournalOp::Recover, 1},     {"wal.synced", JournalOp::Recover, 1},
    {"reply.before", JournalOp::Recover, 1},    {"discard.recorded", JournalOp::Discard, 1},
    {"gc.unlinked", JournalOp::Discard, 1},     {"reply.before", JournalOp::Discard, 1},
};

}

TEST(kill_points_leave_each_recovery_and_discard_done_exactly_once_or_not_at_all) {
  for (const JournalRow &row : kJournalRows) {
    check_journal_row(row);
  }
}

TEST(a_kill_right_after_a_knockout_change_keeps_the_knockout_at_restart) {
  test_support::TempDir temp("editor-kill-knockout");
  const std::string dir = temp.path();
  std::fflush(nullptr);
  const pid_t pid = ::fork();
  if (pid == 0) {
    int code = 3;
    try {
      Stack s(dir);
      const Base b = prepare(s);
      Call set = s.commit(b.doc, 2,
                          Json::array({Json{{"op", "layer.knockout.set"}, {"target_id", b.layer}, {"args", {{"knockout", "deep"}}}}}),
                          "tx-knockout");
      if (set.ok()) {
        _exit(test_support::kKilledExit);
      }
      code = 5;
    } catch (...) {
      code = 4;
    }
    _exit(code);
  }
  int status = 0;
  REQUIRE(pid > 0 && ::waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
          WEXITSTATUS(status) == test_support::kKilledExit);
  Stack s(dir);
  const Json journals = s.call("journal.list", Json::object()).result()["journals"];
  REQUIRE(journals.size() == 1);
  Call rec = s.call("document.recover", {{"journal_id", journals[0]["journal_id"]}});
  REQUIRE(rec.ok());
  CHECK_EQ(rec.result()["recovery"]["restored_revision"].get<std::uint64_t>(), std::uint64_t{3});
  CHECK_EQ(rec.result()["nodes"][1]["knockout"].get<std::string>(), std::string("deep"));
}
