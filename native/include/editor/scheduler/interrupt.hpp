#pragma once

#include <atomic>

namespace editor {

class Interrupt {
public:
  void request() noexcept { flag_.store(true, std::memory_order_relaxed); }
  bool requested() const noexcept { return flag_.load(std::memory_order_relaxed); }

  static Interrupt *current() noexcept;
  static void check();

private:
  std::atomic<bool> flag_{false};
};

class InterruptScope {
public:
  explicit InterruptScope(Interrupt *interrupt) noexcept;
  ~InterruptScope();
  InterruptScope(const InterruptScope &) = delete;
  InterruptScope &operator=(const InterruptScope &) = delete;

private:
  Interrupt *saved_;
};

}
