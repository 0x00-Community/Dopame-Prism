#pragma once

#include <cstddef>
#include <string>

namespace editor {

template <typename E> struct NameEntry {
  const char *name;
  E value;
};

template <typename E, std::size_t N> bool find_name(const NameEntry<E> (&table)[N], const std::string &name, E &out) {
  for (const NameEntry<E> &e : table) {
    if (name == e.name) {
      out = e.value;
      return true;
    }
  }
  return false;
}

template <typename E, std::size_t N> const char *name_of(const NameEntry<E> (&table)[N], E value) {
  for (const NameEntry<E> &e : table) {
    if (e.value == value) {
      return e.name;
    }
  }
  return "";
}

template <typename E, std::size_t N> std::string name_list(const NameEntry<E> (&table)[N], bool quoted) {
  std::string out;
  for (std::size_t i = 0; i < N; ++i) {
    if (i > 0) {
      out += i + 1 == N ? " or " : ", ";
    }
    out += quoted ? "\"" + std::string(table[i].name) + "\"" : std::string(table[i].name);
  }
  return out;
}

}
