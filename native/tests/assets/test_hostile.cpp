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
