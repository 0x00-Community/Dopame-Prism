#pragma once

#include "editor/base/geometry.hpp"
#include "editor/base/name_table.hpp"
#include "editor/base/status.hpp"

#include "editor/base/json_types.hpp"

#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace editor {

bool has_field(const Json &obj, const char *key);
const Json &require_field(const Json &obj, const char *key);
const Json &require_object(const Json &obj, const char *key);
std::string get_string(const Json &obj, const char *key);
std::string get_string_or(const Json &obj, const char *key, const std::string &fallback);
std::int64_t as_int(const Json &value, const char *key);
std::int64_t get_int(const Json &obj, const char *key);
std::int64_t get_int_or(const Json &obj, const char *key, std::int64_t fallback);
std::int64_t get_int_in(const Json &obj, const char *key, std::int64_t lo, std::int64_t hi);
double as_number(const Json &value, const char *key);
double finite_coordinate(const Json &value, const char *key);
double get_number(const Json &obj, const char *key);
double get_number_or(const Json &obj, const char *key, double fallback);
double get_number_in(const Json &obj, const char *key, double lo, double hi);
double get_unit(const Json &obj, const char *key, double fallback, bool required);
bool get_bool(const Json &obj, const char *key);
bool get_bool_or(const Json &obj, const char *key, bool fallback);
Rgba8 parse_color(const Json &value, std::size_t channels, const char *key);
IRect parse_rect(const Json &value, const IRect &canvas, const char *key);
void expect_only(const Json &obj, std::initializer_list<const char *> keys, const char *where = "args");
void expect_only(const Json &obj, const std::vector<const char *> &keys, const char *where = "args");

template <typename E, std::size_t N>
E name_to_enum(const std::string &name, const NameEntry<E> (&table)[N], const std::string &what, bool quoted = false) {
  E value{};
  if (!find_name(table, name, value)) {
    fail(StatusCode::InvalidArgument, what + " must be " + name_list(table, quoted));
  }
  return value;
}

template <typename E, std::size_t N>
E get_enum(const Json &obj, const char *key, const NameEntry<E> (&table)[N], bool quoted = false) {
  return name_to_enum(get_string(obj, key), table, key, quoted);
}

template <typename E, std::size_t N>
E get_enum_or(const Json &obj, const char *key, const NameEntry<E> (&table)[N], E fallback, bool quoted = false) {
  return has_field(obj, key) ? get_enum(obj, key, table, quoted) : fallback;
}

}
