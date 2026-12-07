#pragma once

#include "editor/base/fault.hpp"

#include <cstddef>
#include <string>

namespace test_support {

// FailOom fails the point like Fail and then makes an allocation on the same thread fail: the `skip`-th one after
// the point (0 = the next), so that a test can walk the whole failure path.
enum class FaultMode { Exit, Fail, Throw, Hold, FailOom };

constexpr int kKilledExit = 86;

void arm_fault(const std::string &point, int nth, FaultMode mode, std::size_t skip = 0);
void disarm_faults();
void release_held_faults();
int fault_hits(const std::string &point);

class ArmedFault {
public:
  ArmedFault(const std::string &point, int nth, FaultMode mode, std::size_t skip = 0) { arm_fault(point, nth, mode, skip); }
  ~ArmedFault() { disarm_faults(); }
  ArmedFault(const ArmedFault &) = delete;
  ArmedFault &operator=(const ArmedFault &) = delete;
};

}
