#include "fault_points.hpp"

#include "alloc_fault.hpp"
#include "durable_ledger.hpp"

#include <condition_variable>
#include <map>
#include <mutex>
#include <new>
#include <unistd.h>

namespace {

struct Arm {
  int nth = 0;
  test_support::FaultMode mode = test_support::FaultMode::Exit;
  std::size_t skip = 0;
};

struct Plan {
  std::mutex mutex;
  std::condition_variable released_changed;
  bool released = false;
  std::map<std::string, Arm> arms;
  std::map<std::string, int> hits;
  test_support::DurableLedger *ledger = nullptr;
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
  std::unique_lock<std::mutex> lock(p.mutex);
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
  case test_support::FaultMode::FailOom:
    test_support::arm_allocation_failure(arm->second.skip);
    return Action::Fail;
  case test_support::FaultMode::Throw:
    throw std::bad_alloc();
  case test_support::FaultMode::Hold:
    p.released_changed.wait(lock, [&] { return p.released; });
    _exit(test_support::kKilledExit);
  }
  return Action::None;
}

Action hit_sync(const char *point, int fd) {
  const Action a = hit(point);
  if (a == Action::Fail) {
    Plan &p = plan();
    std::lock_guard<std::mutex> lock(p.mutex);
    if (p.ledger) {
      p.ledger->failed_sync(fd);
    }
  }
  return a;
}

void barrier(int fd) {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  if (p.ledger) {
    p.ledger->barrier(fd);
  }
}

}
}

namespace test_support {

void install_ledger(DurableLedger *ledger) {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  p.ledger = ledger;
}

void arm_fault(const std::string &point, int nth, FaultMode mode, std::size_t skip) {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  p.arms[point] = Arm{nth, mode, skip};
  p.hits.clear();
  p.released = false;
}

void release_held_faults() {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  p.released = true;
  p.released_changed.notify_all();
}

void disarm_faults() {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  p.arms.clear();
  p.hits.clear();
  disarm_allocation_failure();
}

int fault_hits(const std::string &point) {
  Plan &p = plan();
  std::lock_guard<std::mutex> lock(p.mutex);
  auto it = p.hits.find(point);
  return it == p.hits.end() ? 0 : it->second;
}

}
