#include "harness.hpp"

#include <cstring>
#include <exception>

namespace testing {

std::vector<TestCase> &registry() {
  static std::vector<TestCase> tests;
  return tests;
}

int &failures() {
  static int count = 0;
  return count;
}

void report(const char *file, int line, const std::string &message) {
  ++failures();
  std::fprintf(stderr, "  FAIL %s:%d: %s\n", file, line, message.c_str());
}

}

int main(int argc, char **argv) {
  const char *filter = argc > 1 ? argv[1] : nullptr;
  int run = 0;
  int failed_tests = 0;
  for (const auto &t : testing::registry()) {
    if (filter && std::strstr(t.name, filter) == nullptr) {
      continue;
    }
    int before = testing::failures();
    try {
      t.fn();
    } catch (const std::exception &e) {
      testing::report(__FILE__, __LINE__, std::string("uncaught exception: ") + e.what());
    }
    ++run;
    bool ok = testing::failures() == before;
    if (!ok) {
      ++failed_tests;
    }
    std::fprintf(stderr, "[%s] %s\n", ok ? " ok " : "FAIL", t.name);
  }
  std::fprintf(stderr, "%d tests, %d failed, %d failed checks\n", run, failed_tests, testing::failures());
  return failed_tests == 0 ? 0 : 1;
}
