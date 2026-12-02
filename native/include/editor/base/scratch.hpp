#pragma once

#include <atomic>
#include <cstddef>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace editor {

template <class T> struct IsVector : std::false_type {};
template <class T, class A> struct IsVector<std::vector<T, A>> : std::true_type {};

template <class T> std::size_t held_bytes(const std::vector<T> &items) {
  std::size_t bytes = items.capacity() * sizeof(T);
  if constexpr (IsVector<T>::value) {
    for (const T &item : items) {
      bytes += held_bytes(item);
    }
  }
  return bytes;
}

class ScratchSlot {
public:
  ScratchSlot();
  ScratchSlot(const ScratchSlot &) = delete;
  ScratchSlot &operator=(const ScratchSlot &) = delete;
  virtual ~ScratchSlot();

protected:
  bool lease() noexcept {
    for (;;) {
      int state = kIdle;
      if (state_.compare_exchange_weak(state, kLeased, std::memory_order_acquire)) {
        return true;
      }
      if (state == kLeased) {
        return false;
      }
      std::this_thread::yield();
    }
  }
  void close() noexcept {
    for (;;) {
      int state = kIdle;
      if (state_.compare_exchange_weak(state, kClosed, std::memory_order_acquire)) {
        return;
      }
      std::this_thread::yield();
    }
  }
  void open() noexcept { state_.store(kIdle, std::memory_order_release); }

private:
  friend std::size_t trim_scratch(std::size_t keep_bytes);
  static constexpr int kIdle = 0;
  static constexpr int kLeased = 1;
  static constexpr int kClosed = 2;
  virtual std::size_t drop_if_larger(std::size_t keep_bytes) noexcept = 0;
  std::size_t try_trim(std::size_t keep_bytes) noexcept;
  std::atomic<int> state_{kClosed};
  ScratchSlot *prev_ = nullptr;
  ScratchSlot *next_ = nullptr;
};

std::size_t trim_scratch(std::size_t keep_bytes);

template <class T> class ScratchLease;

template <class T> class ScratchBuffer final : public ScratchSlot {
public:
  ScratchBuffer() { open(); }
  ~ScratchBuffer() override { close(); }

private:
  friend class ScratchLease<T>;
  std::size_t drop_if_larger(std::size_t keep_bytes) noexcept override {
    const std::size_t held = held_bytes(items_);
    if (held <= keep_bytes) {
      return 0;
    }
    std::vector<T>().swap(items_);
    return held;
  }
  std::vector<T> items_;
};

template <class T> class ScratchLease {
public:
  explicit ScratchLease(ScratchBuffer<T> &buffer, std::size_t min_size = 0) : buffer_(buffer), owner_(buffer.lease()) {
    if (buffer_.items_.size() < min_size) {
      try {
        buffer_.items_.resize(min_size);
      } catch (...) {
        end_lease();
        throw;
      }
    }
  }
  ScratchLease(const ScratchLease &) = delete;
  ScratchLease &operator=(const ScratchLease &) = delete;
  ~ScratchLease() { end_lease(); }

  std::vector<T> &get() noexcept { return buffer_.items_; }
  operator std::vector<T> &() noexcept { return buffer_.items_; }
  T *data() noexcept { return buffer_.items_.data(); }
  std::size_t size() const noexcept { return buffer_.items_.size(); }
  bool empty() const noexcept { return buffer_.items_.empty(); }
  T &operator[](std::size_t i) noexcept { return buffer_.items_[i]; }
  auto begin() noexcept { return buffer_.items_.begin(); }
  auto end() noexcept { return buffer_.items_.end(); }
  T &back() noexcept { return buffer_.items_.back(); }
  void resize(std::size_t n) { buffer_.items_.resize(n); }
  void resize(std::size_t n, const T &value) { buffer_.items_.resize(n, value); }
  void assign(std::size_t n, const T &value) { buffer_.items_.assign(n, value); }
  template <class It> void assign(It first, It last) { buffer_.items_.assign(first, last); }
  template <class... Args> T &emplace_back(Args &&...args) { return buffer_.items_.emplace_back(std::forward<Args>(args)...); }
  void clear() noexcept { buffer_.items_.clear(); }
  void push_back(const T &value) { buffer_.items_.push_back(value); }
  void pop_back() noexcept { buffer_.items_.pop_back(); }

private:
  void end_lease() noexcept {
    if (owner_) {
      buffer_.open();
    }
  }
  ScratchBuffer<T> &buffer_;
  bool owner_;
};

}
