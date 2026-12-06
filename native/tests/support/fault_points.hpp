#pragma once

#include "editor/base/fault.hpp"

#include <string>

namespace test_support {

enum class FaultMode { Exit, Fail, Throw, Hold };

constexpr int kKilledExit = 86;

void arm_fault(const std::string &point, int nth, FaultMode mode);
void disarm_faults();
void release_held_faults();
int fault_hits(const std::string &point);

class ArmedFault {
public:
  ArmedFault(const std::string &point, int nth, FaultMode mode) { arm_fault(point, nth, mode); }
  ~ArmedFault() { disarm_faults(); }
  ArmedFault(const ArmedFault &) = delete;
  ArmedFault &operator=(const ArmedFault &) = delete;
};

}
