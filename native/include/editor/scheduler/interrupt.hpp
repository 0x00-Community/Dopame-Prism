#pragma once

#include <atomic>

namespace editor {

class Interrupt {
public:
  void request() noexcept { flag_.store(true, std::memory_order_relaxed); }
  bool requested() const noexcept { return flag_.load(std::memory_order_relaxed); }

  void report(double fraction, const char *stage) noexcept {
    const double f = fraction < 0.0 ? 0.0 : (fraction > 1.0 ? 1.0 : fraction);
    permille_.store(static_cast<unsigned>(f * 1000.0 + 0.5), std::memory_order_relaxed);
    if (stage) {
      stage_.store(stage, std::memory_order_relaxed);
    }
  }
  double fraction() const noexcept { return permille_.load(std::memory_order_relaxed) / 1000.0; }
  const char *stage() const noexcept { return stage_.load(std::memory_order_relaxed); }

  static Interrupt *current() noexcept;
  static void check();
  static void progress(double fraction, const char *stage) noexcept {
    if (Interrupt *i = current()) {
      i->report(fraction, stage);
    }
  }

private:
  std::atomic<bool> flag_{false};
  std::atomic<unsigned> permille_{0};
  std::atomic<const char *> stage_{nullptr};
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
