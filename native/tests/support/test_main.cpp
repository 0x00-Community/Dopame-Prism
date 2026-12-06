#include "harness.hpp"

#include <cstring>
#include <exception>
#include <string>
#include <vector>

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

namespace {

std::string &skip_reason() {
  static std::string reason;
  return reason;
}

std::vector<std::string> &records() {
  static std::vector<std::string> lines;
  return lines;
}

const char *platform() {
#if defined(__APPLE__)
  const char *os = "darwin";
#elif defined(__linux__)
  const char *os = "linux";
#else
  const char *os = "other";
#endif
#if defined(__aarch64__) || defined(__arm64__)
  static const std::string name = std::string(os) + "-arm64";
#elif defined(__x86_64__)
  static const std::string name = std::string(os) + "-x64";
#else
  static const std::string name = std::string(os) + "-unknown";
#endif
  return name.c_str();
}

}

void skip(const std::string &reason) { skip_reason() = reason.empty() ? std::string("no reason given") : reason; }

void record(const std::string &line) {
  records().push_back(line);
  std::fprintf(stderr, "  record: %s\n", line.c_str());
}

}

int main(int argc, char **argv) {
  const char *filter = argc > 1 ? argv[1] : nullptr;
  int run = 0;
  int failed_tests = 0;
  std::vector<std::string> skipped;
  std::vector<std::string> failed;
  for (const auto &t : testing::registry()) {
    if (filter && std::strstr(t.name, filter) == nullptr) {
      continue;
    }
    int before = testing::failures();
    testing::skip_reason().clear();
    try {
      t.fn();
    } catch (const std::exception &e) {
      testing::report(__FILE__, __LINE__, std::string("uncaught exception: ") + e.what());
    }
    ++run;
    const bool ok = testing::failures() == before;
    const bool skip = ok && !testing::skip_reason().empty();
    if (!ok) {
      ++failed_tests;
      failed.push_back(t.name);
    }
    if (skip) {
      skipped.push_back(std::string(t.name) + ": " + testing::skip_reason());
    }
    std::fprintf(stderr, "[%s] %s\n", !ok ? "FAIL" : skip ? "skip" : " ok ", t.name);
  }
  std::fprintf(stderr, "%d tests, %d failed, %d failed checks\n", run, failed_tests, testing::failures());
  for (const std::string &s : skipped) {
    std::fprintf(stderr, "skipped: %s\n", s.c_str());
  }
  for (const std::string &f : failed) {
    std::fprintf(stderr, "failed: %s\n", f.c_str());
  }
  std::fprintf(stderr, "editor_tests summary: platform %s, registered %zu, run %d, skipped %zu, failed %d, records %zu\n",
               testing::platform(), testing::registry().size(), run - static_cast<int>(skipped.size()), skipped.size(), failed_tests,
               testing::records().size());
  return failed_tests == 0 ? 0 : 1;
}
