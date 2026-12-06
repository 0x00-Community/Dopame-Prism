#include "fault_points.hpp"
#include "harness.hpp"
#include "journal_stack.hpp"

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

enum class Op { Commit, Checkpoint, Recheckpoint, Repartial, During, Undo, Create };

struct Row {
  const char *point;
  Op op;
  int delta;
  int records;
};

constexpr const char *kTarget = "tx-kill";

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
    return s.call("edit.undo", {{"document_id", doc}, {"expected_revision", b.revision}}, "undo-kill");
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

int records_with(const std::vector<std::string> &chain, Op op) {
  int n = 0;
  for (const std::string &wal : chain) {
    std::ifstream in(wal, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
      if (in.eof()) {
        break;
      }
      try {
        const Json r = Json::parse(line);
        const bool undo = op == Op::Undo && r.value("kind", "") == "undo";
        const bool commit =
            op != Op::Undo && r.value("kind", "") == "commit" && r.value("transaction_id", "") == kTarget;
        n += undo || commit ? 1 : 0;
      } catch (const Json::exception &) {
      }
    }
  }
  return n;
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

int run_child(const std::string &dir, const Row &row) {
  std::fflush(nullptr);
  const pid_t pid = ::fork();
  if (pid == 0) {
    int code = 3;
    try {
      Stack s(dir);
      if (row.op == Op::Create) {
        arm_fault(row.point, 1, FaultMode::Exit);
        (void)s.call("document.create", create_payload(), "create-kill");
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
        arm_fault(row.point, 1, row.op == Op::During ? FaultMode::Hold : FaultMode::Exit);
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
  const char *const kinds[] = {" (commit)", " (compaction)", " (second full compaction)", " (second partial compaction)", " (commit during compaction)", " (undo)", " (create)"};
  const std::string what = std::string(row.point) + kinds[static_cast<int>(row.op)];
  const std::uint64_t base = base_revision(row.op);
  test_support::TempDir temp("editor-kill");
  const std::string dir = temp.path();
  const int exit = run_child(dir, row);
  if (exit != test_support::kKilledExit) {
    testing::report(__FILE__, __LINE__, what + ": the kill point was not reached (child exit " + std::to_string(exit) + ")");
    return;
  }
  Stack s(dir);
  CHECK(temporaries(dir).empty());
  const std::string point = row.point;
  if (twice(row.op) && (point == "checkpoint.installed" || point == "checkpoint.retiring" || point == "checkpoint.retired")) {
    bool live_pack = false;
    for (const auto &e : std::filesystem::directory_iterator(dir + "/journal")) {
      const std::string name = e.path().filename().string();
      live_pack = live_pack || name.find("-live.segpack") != std::string::npos;
    }
    if (live_pack != (row.op == Op::Repartial)) {
      testing::report(__FILE__, __LINE__, what + (live_pack ? ": a full compaction wrote a partial pack" : ": the partial compaction wrote no pack of its own"));
    }
  }
  Json journals = s.call("journal.list", Json::object()).result()["journals"];
  if (row.op == Op::Create) {
    CHECK_EQ(journals.size(), static_cast<std::size_t>(row.delta));
    if (row.delta == 1) {
      Call rec = s.call("document.recover", {{"journal_id", journals[0]["journal_id"]}});
      CHECK(rec.ok() && rec.result()["revision"] == 0);
    }
    return;
  }
  REQUIRE(journals.size() == 1);
  const Reference ref = reference(row.op);
  const std::string old_id = journals[0]["journal_id"];
  const int records = records_with(test_support::wal_chain(s.journal, old_id), row.op);
  if (records != row.records) {
    testing::report(__FILE__, __LINE__, what + ": " + std::to_string(records) + " records carry the request, expected " + std::to_string(row.records));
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
  if (row.op == Op::Undo) {
    return;
  }
  Base b;
  b.revision = base;
  b.layer = s.call("document.snapshot", {{"document_id", doc}}).result()["nodes"][1]["id"];
  Call retry = target(s, b, row.op, doc);
  if (row.delta == 1 ? retry.code() != "REVISION_CONFLICT" : !retry.ok()) {
    testing::report(__FILE__, __LINE__, what + ": the retry answered " + retry.response.dump());
  }
  CHECK_EQ(s.call("document.snapshot", {{"document_id", doc}}).result()["revision"].get<std::uint64_t>(), base + 1);
  if (tile_hash(s, doc) != ref.after) {
    testing::report(__FILE__, __LINE__, what + ": tiles after the retry differ from the un-killed run");
  }
}

constexpr Row kRows[] = {
    {"commit.applied", Op::Commit, 0, 0},     {"pack.mid_write", Op::Commit, 0, 0},
    {"pack.synced", Op::Commit, 0, 0},        {"wal.mid_write", Op::Commit, 0, 0},
    {"wal.written", Op::Commit, 1, 1},        {"wal.synced", Op::Commit, 1, 1},
    {"commit.published", Op::Commit, 1, 1},   {"reply.before", Op::Commit, 1, 1},
    {"reply.after", Op::Commit, 1, 1},        {"checkpoint.temp", Op::Checkpoint, 1, 1},
    {"checkpoint.renamed", Op::Checkpoint, 1, 0}, {"checkpoint.rotated", Op::Checkpoint, 1, 1},
    {"checkpoint.installed", Op::Checkpoint, 1, 0}, {"checkpoint.retired", Op::Checkpoint, 1, 0},
    {"checkpoint.rotated", Op::Recheckpoint, 1, 1}, {"checkpoint.temp", Op::Recheckpoint, 1, 1},
    {"checkpoint.renamed", Op::Recheckpoint, 1, 0}, {"checkpoint.installed", Op::Recheckpoint, 1, 0},
    {"checkpoint.retiring", Op::Recheckpoint, 1, 0}, {"checkpoint.retired", Op::Recheckpoint, 1, 0},
    {"checkpoint.rotated", Op::Repartial, 1, 1},  {"checkpoint.temp", Op::Repartial, 1, 1},
    {"checkpoint.renamed", Op::Repartial, 1, 0},  {"checkpoint.installed", Op::Repartial, 1, 0},
    {"checkpoint.retiring", Op::Repartial, 1, 0}, {"checkpoint.retired", Op::Repartial, 1, 0},
    {"checkpoint.temp", Op::During, 1, 1},     {"checkpoint.renamed", Op::During, 1, 1},
    {"checkpoint.installed", Op::During, 1, 1}, {"checkpoint.retired", Op::During, 1, 1},
    {"wal.mid_write", Op::Undo, 0, 0},
    {"wal.written", Op::Undo, 1, 1},          {"wal.synced", Op::Undo, 1, 1},
    {"commit.published", Op::Undo, 1, 1},     {"reply.before", Op::Undo, 1, 1},
    {"pack.mid_write", Op::Create, 0, 0},     {"pack.synced", Op::Create, 0, 0},
    {"wal.mid_write", Op::Create, 0, 0},      {"wal.written", Op::Create, 1, 0},
    {"wal.synced", Op::Create, 1, 0},
};

}

TEST(kill_points_leave_each_commit_applied_exactly_once_or_not_at_all) {
  for (const Row &row : kRows) {
    check_row(row);
  }
}
