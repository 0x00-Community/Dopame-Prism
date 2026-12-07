#include "durable_ledger.hpp"
#include "harness.hpp"
#include "worker_process.hpp"

#include "editor/base/durable.hpp"
#include "editor/base/unique_fd.hpp"

#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <sys/stat.h>
#include <unistd.h>

namespace {

std::string read_text(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_synced(const std::string &path, const std::string &text, bool sync) {
  editor::UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600));
  CHECK(::write(fd.get(), text.data(), text.size()) == static_cast<ssize_t>(text.size()));
  if (sync) {
    CHECK(editor::sync_file(fd.get()));
  }
}

}

TEST(durable_ledger_keeps_only_synced_bytes_and_synced_names) {
  test_support::TempDir root("editor-ledger-root");
  test_support::TempDir store("editor-ledger-store");
  test_support::DurableLedger ledger(root.path(), store.path());
  test_support::install_ledger(&ledger);
  const std::string r = root.path();
  write_synced(r + "/a", "one", true);
  CHECK(editor::sync_directory(r));
  write_synced(r + "/a", "two", false);
  write_synced(r + "/b", "named later", true);
  ::mkdir((r + "/sub").c_str(), 0700);
  write_synced(r + "/sub/c", "deep", true);
  CHECK(editor::sync_directory(r + "/sub"));
  write_synced(r + "/d", "renamed", true);
  CHECK(editor::sync_directory(r));
  CHECK(std::rename((r + "/d").c_str(), (r + "/e").c_str()) == 0);
  test_support::install_ledger(nullptr);
  test_support::TempDir cut("editor-ledger-cut");
  ledger.materialise(cut.path());
  const std::string c = cut.path();
  CHECK(read_text(c + "/a") == "one");
  CHECK(std::filesystem::exists(c + "/b"));
  CHECK(read_text(c + "/b") == "named later");
  CHECK(std::filesystem::exists(c + "/sub"));
  CHECK(read_text(c + "/sub/c") == "deep");
  CHECK(read_text(c + "/d") == "renamed");
  CHECK(!std::filesystem::exists(c + "/e"));
  CHECK(ledger.barriers().size() == 7);
}

TEST(durable_ledger_drops_a_name_whose_directory_was_never_synced) {
  test_support::TempDir root("editor-ledger-root");
  test_support::TempDir store("editor-ledger-store");
  test_support::DurableLedger ledger(root.path(), store.path());
  test_support::install_ledger(&ledger);
  const std::string r = root.path();
  ::mkdir((r + "/journal").c_str(), 0700);
  write_synced(r + "/journal/x", "synced bytes", true);
  CHECK(editor::sync_directory(r + "/journal"));
  write_synced(r + "/y", "never named", true);
  test_support::install_ledger(nullptr);
  test_support::TempDir cut("editor-ledger-cut");
  ledger.materialise(cut.path());
  CHECK(!std::filesystem::exists(cut.path() + "/journal"));
  CHECK(!std::filesystem::exists(cut.path() + "/y"));
}

TEST(durable_ledger_keeps_an_allowed_prefix_of_unsynced_appends) {
  test_support::TempDir root("editor-ledger-root");
  test_support::TempDir store("editor-ledger-store");
  test_support::DurableLedger ledger(root.path(), store.path());
  test_support::install_ledger(&ledger);
  const std::string r = root.path();
  write_synced(r + "/log", "one", true);
  write_synced(r + "/cut", "abcdef", true);
  CHECK(editor::sync_directory(r));
  write_synced(r + "/log", "two", false);
  CHECK(::truncate((r + "/cut").c_str(), 3) == 0);
  test_support::install_ledger(nullptr);
  const std::pair<test_support::CutPlan, const char *> plans[] = {
      {test_support::CutPlan::drop_all(), "one"},
      {test_support::CutPlan::prefix([](const std::string &, std::size_t) { return std::size_t{2}; }), "onetw"},
      {test_support::CutPlan::prefix([](const std::string &, std::size_t n) { return n + 9; }), "onetwo"},
      {test_support::CutPlan::keep_all(), "onetwo"},
  };
  for (const auto &p : plans) {
    test_support::TempDir cut("editor-ledger-cut");
    ledger.materialise(cut.path(), p.first);
    CHECK_EQ(read_text(cut.path() + "/log"), std::string(p.second));
    // A file cut short since its barrier is never "grown": it keeps its synced bytes.
    CHECK_EQ(read_text(cut.path() + "/cut"), std::string("abcdef"));
  }
}

TEST(durable_ledger_takes_each_unsynced_name_old_or_new_and_a_rename_as_a_whole) {
  test_support::TempDir root("editor-ledger-root");
  test_support::TempDir store("editor-ledger-store");
  test_support::DurableLedger ledger(root.path(), store.path());
  test_support::install_ledger(&ledger);
  const std::string r = root.path();
  write_synced(r + "/moved", "moved bytes", true);
  write_synced(r + "/log", "old log", true);
  write_synced(r + "/log.tmp", "new log", true);
  write_synced(r + "/gone", "unlinked", true);
  CHECK(editor::sync_directory(r));
  CHECK(std::rename((r + "/moved").c_str(), (r + "/target").c_str()) == 0);
  CHECK(std::rename((r + "/log.tmp").c_str(), (r + "/log").c_str()) == 0);
  CHECK(::unlink((r + "/gone").c_str()) == 0);
  write_synced(r + "/fresh", "fresh", true);
  test_support::install_ledger(nullptr);
  {
    test_support::TempDir cut("editor-ledger-cut");
    ledger.materialise(cut.path(), test_support::CutPlan::names_only([](const std::string &) { return true; }));
    const std::string c = cut.path();
    CHECK(!std::filesystem::exists(c + "/moved"));
    CHECK_EQ(read_text(c + "/target"), std::string("moved bytes"));
    CHECK_EQ(read_text(c + "/log"), std::string("new log"));
    CHECK(!std::filesystem::exists(c + "/log.tmp"));
    CHECK(!std::filesystem::exists(c + "/gone"));
    CHECK_EQ(read_text(c + "/fresh"), std::string("fresh"));
  }
  {
    test_support::TempDir cut("editor-ledger-cut");
    ledger.materialise(cut.path(), test_support::CutPlan::drop_all());
    const std::string c = cut.path();
    CHECK_EQ(read_text(c + "/moved"), std::string("moved bytes"));
    CHECK(!std::filesystem::exists(c + "/target"));
    CHECK_EQ(read_text(c + "/log"), std::string("old log"));
    CHECK_EQ(read_text(c + "/log.tmp"), std::string("new log"));
    CHECK_EQ(read_text(c + "/gone"), std::string("unlinked"));
    CHECK(!std::filesystem::exists(c + "/fresh"));
  }
  {
    // Chosen per name: the replaced log comes out new while the moved file stays where it was.
    test_support::TempDir cut("editor-ledger-cut");
    ledger.materialise(cut.path(), test_support::CutPlan::names_only([](const std::string &n) { return n == "/log"; }));
    const std::string c = cut.path();
    CHECK_EQ(read_text(c + "/log"), std::string("new log"));
    CHECK(!std::filesystem::exists(c + "/log.tmp"));
    CHECK_EQ(read_text(c + "/moved"), std::string("moved bytes"));
    CHECK(!std::filesystem::exists(c + "/target"));
  }
}

TEST(durable_ledger_counts_a_failed_sync_as_written_only_when_asked) {
  for (const test_support::FailedSync mode : {test_support::FailedSync::Lost, test_support::FailedSync::Persisted}) {
    test_support::TempDir root("editor-ledger-root");
    test_support::TempDir store("editor-ledger-store");
    test_support::DurableLedger ledger(root.path(), store.path());
    ledger.set_failed_syncs(mode);
    const std::string r = root.path();
    test_support::install_ledger(&ledger);
    write_synced(r + "/log", "kept", true);
    CHECK(editor::sync_directory(r));
    test_support::install_ledger(nullptr);
    editor::UniqueFd fd(::open((r + "/log").c_str(), O_WRONLY | O_APPEND | O_CLOEXEC));
    CHECK(::write(fd.get(), "+maybe", 6) == 6);
    ledger.failed_sync(fd.get());
    test_support::TempDir cut("editor-ledger-cut");
    ledger.materialise(cut.path());
    CHECK_EQ(read_text(cut.path() + "/log"), std::string(mode == test_support::FailedSync::Persisted ? "kept+maybe" : "kept"));
  }
}
