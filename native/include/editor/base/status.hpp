#pragma once

#include <cstdint>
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
  Cancelled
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

[[noreturn]] inline void fail(StatusCode code, const std::string &message) { throw Error(code, message); }

}
