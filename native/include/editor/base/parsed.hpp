#pragma once

#include <exception>
#include <new>
#include <optional>
#include <utility>

namespace editor {

template <typename T> class Parsed {
public:
  Parsed() = default;
  Parsed(T value) : value_(std::move(value)) {}

  template <typename Fn> static Parsed from(Fn &&fn) {
    Parsed out;
    try {
      out.value_ = fn();
    } catch (const std::bad_alloc &) {
      throw;
    } catch (...) {
      out.error_ = std::current_exception();
    }
    return out;
  }

  const T &get() const {
    if (error_) {
      std::rethrow_exception(error_);
    }
    return *value_;
  }

private:
  std::optional<T> value_;
  std::exception_ptr error_;
};

}
