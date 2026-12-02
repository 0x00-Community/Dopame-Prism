#include "editor/document/args/args.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace editor {

namespace {

[[noreturn]] void invalid(const char *key, const std::string &what) {
  fail(StatusCode::InvalidArgument, std::string(key) + ": " + what);
}

void expect_keys(const Json &obj, const char *const *keys, std::size_t count, const char *where) {
  if (!obj.is_object()) {
    return;
  }
  for (auto it = obj.begin(); it != obj.end(); ++it) {
    bool known = false;
    for (std::size_t i = 0; i < count && !known; ++i) {
      known = it.key() == keys[i];
    }
    if (known) {
      continue;
    }
    std::string message = std::string(where) + "." + it.key() + ": unknown key";
    if (count == 0) {
      message += "; this takes no keys";
    } else if (count <= 16) {
      message += "; expected one of";
      for (std::size_t i = 0; i < count; ++i) {
        message += std::string(i == 0 ? " " : ", ") + keys[i];
      }
    }
    fail(StatusCode::InvalidArgument, message);
  }
}

}

bool has_field(const Json &obj, const char *key) {
  if (!obj.is_object()) {
    return false;
  }
  auto it = obj.find(key);
  return it != obj.end() && !it->is_null();
}

const Json &require_field(const Json &obj, const char *key) {
  if (!obj.is_object()) {
    invalid(key, "parent is not an object");
  }
  auto it = obj.find(key);
  if (it == obj.end() || it->is_null()) {
    invalid(key, "is required");
  }
  return *it;
}

const Json &require_object(const Json &obj, const char *key) {
  const Json &v = require_field(obj, key);
  if (!v.is_object()) {
    invalid(key, "must be an object");
  }
  return v;
}

std::string get_string(const Json &obj, const char *key) {
  const Json &v = require_field(obj, key);
  if (!v.is_string()) {
    invalid(key, "must be a string");
  }
  return v.get<std::string>();
}

std::string get_string_or(const Json &obj, const char *key, const std::string &fallback) {
  return has_field(obj, key) ? get_string(obj, key) : fallback;
}

std::int64_t as_int(const Json &value, const char *key) {
  if (value.is_number_integer()) {
    if (value.is_number_unsigned() && value.get<std::uint64_t>() > static_cast<std::uint64_t>(INT64_MAX)) {
      invalid(key, "out of range");
    }
    return value.get<std::int64_t>();
  }
  if (value.is_number_float()) {
    double d = value.get<double>();
    if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) < 9.0e15) {
      return static_cast<std::int64_t>(d);
    }
  }
  invalid(key, "must be an integer");
}

std::int64_t get_int(const Json &obj, const char *key) { return as_int(require_field(obj, key), key); }

std::int64_t get_int_or(const Json &obj, const char *key, std::int64_t fallback) {
  return has_field(obj, key) ? get_int(obj, key) : fallback;
}

std::int64_t get_int_in(const Json &obj, const char *key, std::int64_t lo, std::int64_t hi) {
  std::int64_t v = get_int(obj, key);
  if (v < lo || v > hi) {
    invalid(key, "must be in [" + std::to_string(lo) + ", " + std::to_string(hi) + "]");
  }
  return v;
}

double as_number(const Json &value, const char *key) {
  if (!value.is_number()) {
    invalid(key, "must be a number");
  }
  double d = value.get<double>();
  if (!std::isfinite(d)) {
    invalid(key, "must be finite");
  }
  return d;
}

double finite_coordinate(const Json &value, const char *key) {
  double v = as_number(value, key);
  if (std::fabs(v) > 1.0e7) {
    fail(StatusCode::InvalidArgument, std::string(key) + ": must be within +-1e7");
  }
  return v;
}

double get_number(const Json &obj, const char *key) { return as_number(require_field(obj, key), key); }

double get_number_or(const Json &obj, const char *key, double fallback) {
  return has_field(obj, key) ? get_number(obj, key) : fallback;
}

double get_number_in(const Json &obj, const char *key, double lo, double hi) {
  const double v = get_number(obj, key);
  if (!(v >= lo && v <= hi)) {
    char text[96];
    std::snprintf(text, sizeof(text), " must be between %g and %g", lo, hi);
    fail(StatusCode::InvalidArgument, key + std::string(text));
  }
  return v;
}

double get_unit(const Json &obj, const char *key, double fallback, bool required) {
  double v = required ? get_number(obj, key) : get_number_or(obj, key, fallback);
  if (v < 0.0 || v > 1.0) {
    invalid(key, "must be in [0, 1]");
  }
  return v;
}

bool get_bool(const Json &obj, const char *key) {
  const Json &v = require_field(obj, key);
  if (!v.is_boolean()) {
    invalid(key, "must be a boolean");
  }
  return v.get<bool>();
}

bool get_bool_or(const Json &obj, const char *key, bool fallback) {
  return has_field(obj, key) ? get_bool(obj, key) : fallback;
}

Rgba8 parse_color(const Json &value, std::size_t channels, const char *key) {
  if (!value.is_array() || value.size() != channels) {
    invalid(key, "must be an array of " + std::to_string(channels) + " integers 0..255");
  }
  Rgba8 out{{0, 0, 0, 255}};
  for (std::size_t i = 0; i < channels; ++i) {
    std::int64_t v = as_int(value[i], key);
    if (v < 0 || v > 255) {
      invalid(key, "channels must be in [0, 255]");
    }
    out[i] = static_cast<std::uint8_t>(v);
  }
  return out;
}

IRect parse_rect(const Json &value, const IRect &canvas, const char *key) {
  if (!value.is_object()) {
    invalid(key, "must be an object {x, y, w, h}");
  }
  std::int64_t x = get_int(value, "x");
  std::int64_t y = get_int(value, "y");
  std::int64_t w = get_int(value, "w");
  std::int64_t h = get_int(value, "h");
  if (w < 0 || h < 0) {
    invalid(key, "w and h must be >= 0");
  }
  const std::int64_t limit = std::int64_t{1} << 40;
  if (std::llabs(x) > limit || std::llabs(y) > limit || w > limit || h > limit) {
    invalid(key, "out of range");
  }
  return clip_rect64(x, y, w, h, canvas);
}

void expect_only(const Json &obj, std::initializer_list<const char *> keys, const char *where) {
  expect_keys(obj, keys.begin(), keys.size(), where);
}

void expect_only(const Json &obj, const std::vector<const char *> &keys, const char *where) {
  expect_keys(obj, keys.data(), keys.size(), where);
}

}
