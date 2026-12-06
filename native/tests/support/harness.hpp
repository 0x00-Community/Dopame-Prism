#pragma once

#include <cmath>
#include <cstdio>
#include <functional>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace testing {

struct TestCase {
  const char *name;
  std::function<void()> fn;
};

std::vector<TestCase> &registry();
int &failures();
void report(const char *file, int line, const std::string &message);
void skip(const std::string &reason);
void record(const std::string &line);

struct Registrar {
  Registrar(const char *name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

template <typename T> void print_value(std::ostringstream &os, const T &v) {
  if constexpr (std::is_arithmetic_v<T>) {
    os << +v;
  } else {
    os << v;
  }
}

template <typename A, typename B> std::string describe(const A &a, const B &b) {
  std::ostringstream os;
  os << "got ";
  print_value(os, a);
  os << ", expected ";
  print_value(os, b);
  return os.str();
}

}

#define TEST_CONCAT2(a, b) a##b
#define TEST_CONCAT(a, b) TEST_CONCAT2(a, b)
#define TEST(name)                                                                                                     \
  static void name();                                                                                                  \
  static testing::Registrar TEST_CONCAT(registrar_, name)(#name, name);                                                \
  static void name()

#define CHECK(cond)                                                                                                    \
  do {                                                                                                                 \
    if (!(cond)) {                                                                                                     \
      testing::report(__FILE__, __LINE__, "CHECK(" #cond ")");                                                         \
    }                                                                                                                  \
  } while (0)

#define CHECK_EQ(a, b)                                                                                                 \
  do {                                                                                                                 \
    auto check_a_ = (a);                                                                                               \
    auto check_b_ = (b);                                                                                               \
    if (!(check_a_ == check_b_)) {                                                                                     \
      testing::report(__FILE__, __LINE__, std::string(#a " == " #b ": ") + testing::describe(check_a_, check_b_));     \
    }                                                                                                                  \
  } while (0)

#define CHECK_NEAR(a, b, eps)                                                                                          \
  do {                                                                                                                 \
    double check_a_ = (a);                                                                                             \
    double check_b_ = (b);                                                                                             \
    if (!(std::fabs(check_a_ - check_b_) <= (eps))) {                                                                  \
      testing::report(__FILE__, __LINE__, std::string(#a " ~= " #b ": ") + testing::describe(check_a_, check_b_));     \
    }                                                                                                                  \
  } while (0)

#define REQUIRE(cond)                                                                                                  \
  do {                                                                                                                 \
    if (!(cond)) {                                                                                                     \
      testing::report(__FILE__, __LINE__, "REQUIRE(" #cond ")");                                                       \
      return;                                                                                                          \
    }                                                                                                                  \
  } while (0)

#define SKIP(reason)                                                                                                   \
  do {                                                                                                                 \
    testing::skip(reason);                                                                                             \
    return;                                                                                                            \
  } while (0)

#define RECORD(line) testing::record(line)
