#include "fault_points.hpp"

#include <map>
#include <mutex>
#include <new>
#include <unistd.h>

namespace {

struct Arm {
  int nth = 0;
  test_support::FaultMode mode = test_support::FaultMode::Exit;
};

struct Plan {
  std::mutex mutex;
  std::map<std::string, Arm> arms;
  std::map<std::string, int> hits;
};

Plan &plan() {
  static Plan p;
  return p;
}

}

namespace editor {
namespace fault {

Action hit(const char *point) {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  const int n = ++p.hits[point];
  auto arm = p.arms.find(point);
  if (arm == p.arms.end() || n != arm->second.nth) {
    return Action::None;
  }
  switch (arm->second.mode) {
  case test_support::FaultMode::Exit:
    _exit(test_support::kKilledExit);
  case test_support::FaultMode::Fail:
    return Action::Fail;
  case test_support::FaultMode::Throw:
    throw std::bad_alloc();
  }
  return Action::None;
}

}
}

namespace test_support {

void arm_fault(const std::string &point, int nth, FaultMode mode) {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  p.arms[point] = Arm{nth, mode};
  p.hits.clear();
}

void disarm_faults() {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  p.arms.clear();
  p.hits.clear();
}

int fault_hits(const std::string &point) {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  auto it = p.hits.find(point);
  return it == p.hits.end() ? 0 : it->second;
}

}
