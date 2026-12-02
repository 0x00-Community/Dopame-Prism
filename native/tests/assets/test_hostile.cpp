#include "harness.hpp"

#include "../fuzz/fuzz_targets.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;
namespace fs = std::filesystem;

fs::path hostile_dir() {
  const std::string here = __FILE__;
  return fs::path(here.substr(0, here.rfind("/assets/"))) / "fixtures" / "hostile";
}

Bytes file_bytes(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}

TEST(hostile_inputs_from_fuzzing_are_rejected_cleanly) {
  std::size_t files = 0;
  for (const auto &dir : fs::directory_iterator(hostile_dir())) {
    if (!dir.is_directory()) {
      continue;
    }
    const fuzz::Target *t = fuzz::find_target(dir.path().filename().string());
    REQUIRE(t != nullptr);
    std::vector<fs::path> inputs;
    for (const auto &f : fs::directory_iterator(dir.path())) {
      if (f.is_regular_file() && f.path().filename().string()[0] != '.') {
        inputs.push_back(f.path());
      }
    }
    std::sort(inputs.begin(), inputs.end());
    for (const fs::path &p : inputs) {
      const Bytes b = file_bytes(p);
      t->run(b.data(), b.size());
      ++files;
    }
  }
  CHECK(files > 0);
}

TEST(journal_replay_of_random_sessions_matches_the_live_composite) {
  int ops = 0;
  for (unsigned seed = 1; seed <= 8; ++seed) {
    const fuzz::RecordedSession r = fuzz::record_session(seed, 24);
    REQUIRE(!r.digest.empty());
    CHECK(r.revision > 0);
    ops += r.ops;
    CHECK_EQ(fuzz::replay_digest(r.input), r.digest);
  }
  CHECK(ops > 8 * 12);
}

namespace {

Bytes edit_wal(const Bytes &input, const std::string &key, const std::string &value, bool last) {
  const std::size_t wal = static_cast<std::size_t>(input[0]) | static_cast<std::size_t>(input[1]) << 8 |
                          static_cast<std::size_t>(input[2]) << 16 | static_cast<std::size_t>(input[3]) << 24;
  std::string text(input.begin() + 4, input.begin() + 4 + static_cast<std::ptrdiff_t>(wal));
  const std::string needle = "\"" + key + "\":";
  const std::size_t at = last ? text.rfind(needle) : text.find(needle);
  if (at == std::string::npos) {
    return {};
  }
  const std::size_t from = at + needle.size();
  const std::size_t to = text.find_first_of(",}", from);
  text.replace(from, to - from, value);
  return fuzz::journal_input(Bytes(text.begin(), text.end()),
                             Bytes(input.begin() + 4 + static_cast<std::ptrdiff_t>(wal), input.end()));
}

}

TEST(journal_record_with_an_out_of_range_number_is_treated_as_torn) {
  const fuzz::RecordedSession r = fuzz::record_session(3, 24);
  const fuzz::ReplayResult whole = fuzz::replay_journal(r.input);
  REQUIRE(whole.ok);
  CHECK_EQ(whole.revision, r.revision);
  CHECK_EQ(whole.discarded, std::uint64_t{0});
  for (const char *value : {"1.79617e+219", "-4e9", "1e400"}) {
    const Bytes bad = edit_wal(r.input, "time_ms", value, true);
    REQUIRE(!bad.empty());
    const fuzz::ReplayResult cut = fuzz::replay_journal(bad);
    REQUIRE(cut.ok);
    CHECK(cut.revision < r.revision);
    CHECK(cut.discarded > 0);
  }
}

TEST(journal_with_a_canvas_larger_than_the_editor_supports_is_not_recovered) {
  const fuzz::RecordedSession r = fuzz::record_session(4, 6);
  const Bytes wide = edit_wal(r.input, "width", "70000", false);
  REQUIRE(!wide.empty());
  CHECK(!fuzz::replay_journal(wide).ok);
  CHECK(fuzz::replay_journal(r.input).ok);
}
