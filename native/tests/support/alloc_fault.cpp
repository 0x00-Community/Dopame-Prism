#include "alloc_fault.hpp"

#include <cstdlib>
#include <new>

namespace {

struct ThreadFaults {
  bool armed = false;
  bool fired = false;
  std::size_t skip = 0;
  std::size_t fault_min = 0;
  bool counting = false;
  std::size_t count_min = 0;
  std::size_t count = 0;
};

thread_local ThreadFaults faults;

void *allocate(std::size_t size) {
  ThreadFaults &f = faults;
  if (f.counting && size >= f.count_min) {
    ++f.count;
  }
  if (f.armed && size >= f.fault_min) {
    if (f.skip == 0) {
      f.armed = false;
      f.fired = true;
      throw std::bad_alloc();
    }
    --f.skip;
  }
  for (;;) {
    if (void *p = std::malloc(size == 0 ? 1 : size)) {
      return p;
    }
    std::new_handler handler = std::get_new_handler();
    if (!handler) {
      throw std::bad_alloc();
    }
    handler();
  }
}

}

void *operator new(std::size_t size) { return allocate(size); }
void *operator new[](std::size_t size) { return allocate(size); }
void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
void operator delete[](void *p, std::size_t) noexcept { std::free(p); }

namespace test_support {

AllocFault::AllocFault(std::size_t skip, std::size_t min_size) {
  faults.armed = true;
  faults.fired = false;
  faults.skip = skip;
  faults.fault_min = min_size;
}

AllocFault::~AllocFault() { faults.armed = false; }

bool AllocFault::fired() const { return faults.fired; }

AllocCount::AllocCount(std::size_t min_size) {
  faults.counting = true;
  faults.count_min = min_size;
  faults.count = 0;
}

AllocCount::~AllocCount() { faults.counting = false; }

std::size_t AllocCount::count() const { return faults.count; }

void arm_allocation_failure(std::size_t skip) {
  faults.armed = true;
  faults.fired = false;
  faults.skip = skip;
  faults.fault_min = 0;
}

bool allocation_failure_fired() { return faults.fired; }

void disarm_allocation_failure() { faults.armed = false; }

}
