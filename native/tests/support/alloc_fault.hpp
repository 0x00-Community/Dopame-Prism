#pragma once

#include "harness.hpp"

#include <cstddef>
#include <new>
#include <string>

namespace test_support {

class AllocFault {
public:
  explicit AllocFault(std::size_t skip, std::size_t min_size = 0);
  ~AllocFault();
  AllocFault(const AllocFault &) = delete;
  AllocFault &operator=(const AllocFault &) = delete;

  bool fired() const;
};

class AllocCount {
public:
  explicit AllocCount(std::size_t min_size = 0);
  ~AllocCount();
  AllocCount(const AllocCount &) = delete;
  AllocCount &operator=(const AllocCount &) = delete;

  std::size_t count() const;
};

constexpr std::size_t kOutsideJson = 4096;

// The same failure armed from a fault point (FaultMode::FailOom): the `skip`-th allocation after the point on this
// thread throws std::bad_alloc.
void arm_allocation_failure(std::size_t skip);
bool allocation_failure_fired();
void disarm_allocation_failure();

template <typename Fn> void sweep_faults(const char *what, std::size_t min_size, Fn &&run) {
  const std::string clean = run();
  for (std::size_t k = 0; k < 200000; ++k) {
    bool fired = false;
    bool threw = false;
    std::string got;
    {
      AllocFault fault(k, min_size);
      try {
        got = run();
      } catch (const std::bad_alloc &) {
        threw = true;
      }
      fired = fault.fired();
    }
    if (!fired) {
      CHECK_EQ(got, clean);
      if (k == 0) {
        testing::report(__FILE__, __LINE__, std::string(what) + ": no allocation was failed");
      }
      return;
    }
    if (!threw) {
      testing::report(__FILE__, __LINE__,
                      std::string(what) + ": allocation failure " + std::to_string(k) + " was swallowed as " + got);
      return;
    }
  }
  testing::report(__FILE__, __LINE__, std::string(what) + ": never finished");
}

}
