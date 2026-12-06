#include "editor/base/status.hpp"

namespace editor {

const char *status_name(StatusCode code) {
  switch (code) {
  case StatusCode::Ok:
    return "OK";
  case StatusCode::InvalidArgument:
    return "INVALID_ARGUMENT";
  case StatusCode::NotFound:
    return "NOT_FOUND";
  case StatusCode::RevisionConflict:
    return "REVISION_CONFLICT";
  case StatusCode::PermissionDenied:
    return "PERMISSION_DENIED";
  case StatusCode::OutOfBudget:
    return "OUT_OF_BUDGET";
  case StatusCode::Unsupported:
    return "UNSUPPORTED";
  case StatusCode::Interrupted:
    return "INTERRUPTED";
  case StatusCode::DeadlineExceeded:
    return "DEADLINE_EXCEEDED";
  case StatusCode::InternalError:
    return "INTERNAL_ERROR";
  case StatusCode::Cancelled:
    return "CANCELLED";
  case StatusCode::IdempotencyConflict:
    return "IDEMPOTENCY_CONFLICT";
  }
  return "INTERNAL_ERROR";
}

bool status_retryable(StatusCode code) {
  return code == StatusCode::DeadlineExceeded || code == StatusCode::Interrupted;
}

}
