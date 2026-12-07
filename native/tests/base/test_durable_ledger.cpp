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
