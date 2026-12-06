#pragma once

#include <cstdint>
#include <new>
#include <stdexcept>
#include <string>

namespace editor {

enum class StatusCode : std::uint8_t {
  Ok,
  InvalidArgument,
  NotFound,
  RevisionConflict,
  PermissionDenied,
  OutOfBudget,
  Unsupported,
  Interrupted,
  DeadlineExceeded,
  InternalError,
  Cancelled,
  IdempotencyConflict
};

const char *status_name(StatusCode code);
bool status_retryable(StatusCode code);

class Error : public std::runtime_error {
public:
  Error(StatusCode code, const std::string &message) : std::runtime_error(message), code_(code) {}
  StatusCode code() const { return code_; }

private:
  StatusCode code_;
};

class ParseError : public Error {
public:
  explicit ParseError(const std::string &message) : Error(StatusCode::InvalidArgument, message) {}
};

inline bool parse_failure(const std::exception &e) noexcept {
  if (dynamic_cast<const std::bad_alloc *>(&e) != nullptr) {
    return false;
  }
  return dynamic_cast<const Error *>(&e) == nullptr || dynamic_cast<const ParseError *>(&e) != nullptr;
}

class MemoryRefusal : public Error {
public:
  MemoryRefusal(const std::string &message, std::uint64_t estimate, std::uint64_t available, std::uint64_t budget,
                bool partial)
      : Error(StatusCode::OutOfBudget, message), estimate(estimate), available(available), budget(budget),
        partial(partial) {}

  std::uint64_t estimate;
  std::uint64_t available;
  std::uint64_t budget;
  bool partial;
};

[[noreturn]] inline void fail(StatusCode code, const std::string &message) { throw Error(code, message); }

}
