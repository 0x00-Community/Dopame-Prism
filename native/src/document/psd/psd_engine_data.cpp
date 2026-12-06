#include "psd_text_internal.hpp"

#include "editor/base/hex.hpp"
#include "editor/base/status.hpp"
#include "editor/base/text_encoding.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace editor {

namespace {

constexpr int kMaxDepth = 64;

struct EngineParser {
  const std::uint8_t *p;
  std::size_t n;
  std::size_t i = 0;

  [[noreturn]] void bad(const std::string &why) const {
    throw ParseError("EngineData: " + why + " at byte " + std::to_string(i));
  }

  void ws() {
    while (i < n && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n' || p[i] == 0)) {
      ++i;
    }
  }

  static bool delimiter(std::uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0 || c == '/' || c == '<' || c == '>' ||
           c == '[' || c == ']' || c == '(' || c == ')';
  }

  std::string word() {
    const std::size_t start = i;
    while (i < n && !delimiter(p[i])) {
      ++i;
    }
    return std::string(reinterpret_cast<const char *>(p + start), i - start);
  }

  Descriptor string() {
    ++i;
    std::vector<std::uint8_t> bytes;
    while (true) {
      if (i >= n) {
        bad("unterminated string");
      }
      const std::uint8_t c = p[i++];
      if (c == ')') {
        break;
      }
      if (c == '\\') {
        if (i >= n) {
          bad("unterminated string");
        }
        bytes.push_back(p[i++]);
        continue;
      }
      bytes.push_back(c);
    }
    if (bytes.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
      std::vector<std::uint16_t> units;
      for (std::size_t k = 2; k + 1 < bytes.size(); k += 2) {
        units.push_back(static_cast<std::uint16_t>((bytes[k] << 8) | bytes[k + 1]));
      }
      return utf16_to_utf8(units);
    }
    return Descriptor{{"_bytes", to_hex(bytes.data(), bytes.size())}};
  }

  Descriptor body() {
    Descriptor d = Descriptor::object();
    while (true) {
      ws();
      if (i >= n) {
        return d;
      }
      if (p[i] != '/') {
        bad("key expected");
      }
      ++i;
      const std::string key = word();
      d[key] = value(1);
    }
  }

  Descriptor value(int depth) {
    if (depth > kMaxDepth) {
      bad("nested too deeply");
    }
    ws();
    if (i >= n) {
      bad("value expected");
    }
    const std::uint8_t c = p[i];
    if (c == '<' && i + 1 < n && p[i + 1] == '<') {
      i += 2;
      Descriptor d = Descriptor::object();
      while (true) {
        ws();
        if (i + 1 < n && p[i] == '>' && p[i + 1] == '>') {
          i += 2;
          return d;
        }
        if (i >= n || p[i] != '/') {
          bad("key expected");
        }
        ++i;
        const std::string key = word();
        d[key] = value(depth + 1);
      }
    }
    if (c == '[') {
      ++i;
      Descriptor a = Descriptor::array();
      while (true) {
        ws();
        if (i < n && p[i] == ']') {
          ++i;
          return a;
        }
        a.push_back(value(depth + 1));
      }
    }
    if (c == '(') {
      return string();
    }
    if (c == '/') {
      ++i;
      return Descriptor{{"_name", word()}};
    }
    const std::string w = word();
    if (w == "true") {
      return true;
    }
    if (w == "false") {
      return false;
    }
    if (w == "null") {
      return nullptr;
    }
    if (w.empty()) {
      bad("unexpected byte");
    }
    const bool real = w.find_first_of(".eE") != std::string::npos;
    char *end = nullptr;
    if (real) {
      const double v = std::strtod(w.c_str(), &end);
      if (*end != 0) {
        bad("bad number '" + w + "'");
      }
      return v;
    }
    const long long v = std::strtoll(w.c_str(), &end, 10);
    if (*end != 0) {
      bad("bad token '" + w + "'");
    }
    return static_cast<std::int64_t>(v);
  }
};

std::string number_text(double v) {
  if (!std::isfinite(v)) {
    v = 0.0;
  }
  char buf[64];
  if (std::fabs(v - std::round(v)) < 1e-12 && std::fabs(v) < 1e15) {
    std::snprintf(buf, sizeof buf, "%.1f", std::round(v));
    return buf;
  }
  std::snprintf(buf, sizeof buf, "%.8f", v);
  std::string s = buf;
  while (!s.empty() && s.back() == '0') {
    s.pop_back();
  }
  if (s.compare(0, 2, "0.") == 0) {
    s.erase(0, 1);
  } else if (s.compare(0, 3, "-0.") == 0) {
    s.erase(1, 1);
  }
  return s;
}

void put_bytes(std::string &out, const std::vector<std::uint8_t> &bytes) {
  out += '(';
  for (std::uint8_t b : bytes) {
    if (b == '(' || b == ')' || b == '\\') {
      out += '\\';
    }
    out += static_cast<char>(b);
  }
  out += ')';
}

bool scalar(const Descriptor &v) { return !v.is_array() && !(v.is_object() && !v.contains("_name") && !v.contains("_bytes")); }

void put_value(std::string &out, const Descriptor &v, int indent);

void put_dict(std::string &out, const Descriptor &d, int indent) {
  const std::string tabs(static_cast<std::size_t>(indent), '\t');
  out += "<<\n";
  for (auto it = d.begin(); it != d.end(); ++it) {
    out += tabs + "\t/" + it.key();
    if (it.value().is_object() && !scalar(it.value())) {
      out += "\n" + tabs + "\t";
    } else {
      out += ' ';
    }
    put_value(out, it.value(), indent + 1);
    out += '\n';
  }
  out += tabs + ">>";
}

void put_value(std::string &out, const Descriptor &v, int indent) {
  if (v.is_object() && v.contains("_name")) {
    out += "/" + v["_name"].get<std::string>();
  } else if (v.is_object() && v.contains("_bytes")) {
    put_bytes(out, hex_decode(v["_bytes"].get<std::string>()));
  } else if (v.is_object()) {
    put_dict(out, v, indent);
  } else if (v.is_array()) {
    const bool flat = std::all_of(v.begin(), v.end(), [](const Descriptor &x) { return scalar(x); });
    if (flat) {
      out += "[";
      for (const Descriptor &x : v) {
        out += ' ';
        put_value(out, x, indent);
      }
      out += " ]";
    } else {
      const std::string tabs(static_cast<std::size_t>(indent), '\t');
      out += "[\n";
      for (const Descriptor &x : v) {
        out += tabs + "\t";
        put_value(out, x, indent + 1);
        out += '\n';
      }
      out += tabs + "]";
    }
  } else if (v.is_boolean()) {
    out += v.get<bool>() ? "true" : "false";
  } else if (v.is_number_integer()) {
    out += std::to_string(v.get<std::int64_t>());
  } else if (v.is_number()) {
    out += number_text(v.get<double>());
  } else if (v.is_string()) {
    const std::vector<std::uint16_t> units = utf8_to_utf16(v.get<std::string>());
    std::vector<std::uint8_t> bytes{0xFE, 0xFF};
    for (std::uint16_t u : units) {
      bytes.push_back(static_cast<std::uint8_t>(u >> 8));
      bytes.push_back(static_cast<std::uint8_t>(u & 0xFF));
    }
    put_bytes(out, bytes);
  } else {
    out += "null";
  }
}

void put_body_value(std::string &out, const Descriptor &v);

void put_body_dict(std::string &out, const Descriptor &d) {
  std::vector<std::string> keys;
  for (auto it = d.begin(); it != d.end(); ++it) {
    keys.push_back(it.key());
  }
  std::stable_sort(keys.begin(), keys.end(), [](const std::string &a, const std::string &b) {
    const bool na = !a.empty() && std::all_of(a.begin(), a.end(), [](char c) { return c >= '0' && c <= '9'; });
    const bool nb = !b.empty() && std::all_of(b.begin(), b.end(), [](char c) { return c >= '0' && c <= '9'; });
    if (na && nb && a.size() != b.size()) {
      return a.size() < b.size();
    }
    return a < b;
  });
  for (const std::string &k : keys) {
    out += " /" + k + " ";
    put_body_value(out, d[k]);
  }
}

void put_body_value(std::string &out, const Descriptor &v) {
  if (v.is_object() && !scalar(v)) {
    out += "<<";
    put_body_dict(out, v);
    out += " >>";
  } else if (v.is_array()) {
    out += "[";
    for (const Descriptor &x : v) {
      out += ' ';
      put_body_value(out, x);
    }
    out += " ]";
  } else {
    put_value(out, v, 0);
  }
}

}

bool parse_engine_body(const std::uint8_t *data, std::size_t size, Descriptor &out, std::string &error) {
  try {
    EngineParser p{data, size};
    out = p.body();
    return true;
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    error = e.what();
    return false;
  }
}

bool engine_body_array(const std::uint8_t *data, std::size_t size, const std::vector<std::string> &path,
                       std::vector<EngineSpan> &items, std::size_t &close) {
  items.clear();
  try {
    EngineParser p{data, size};
    bool top = true;
    for (std::size_t level = 0; level < path.size(); ++level) {
      bool found = false;
      while (true) {
        p.ws();
        if (top ? p.i >= p.n : (p.i + 1 < p.n && p.p[p.i] == '>' && p.p[p.i + 1] == '>')) {
          break;
        }
        if (p.i >= p.n || p.p[p.i] != '/') {
          p.bad("key expected");
        }
        ++p.i;
        if (p.word() == path[level]) {
          found = true;
          break;
        }
        p.value(1);
      }
      if (!found) {
        return false;
      }
      p.ws();
      if (level + 1 < path.size()) {
        if (!(p.i + 1 < p.n && p.p[p.i] == '<' && p.p[p.i + 1] == '<')) {
          return false;
        }
        p.i += 2;
        top = false;
      }
    }
    if (p.i >= p.n || p.p[p.i] != '[') {
      return false;
    }
    ++p.i;
    while (true) {
      p.ws();
      if (p.i >= p.n) {
        p.bad("unterminated array");
      }
      if (p.p[p.i] == ']') {
        close = p.i;
        return true;
      }
      const std::size_t begin = p.i;
      p.value(1);
      items.push_back({begin, p.i});
    }
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    return false;
  }
}

std::string write_engine_body_value(const Descriptor &value) {
  std::string out;
  put_body_value(out, value);
  return out;
}

std::vector<std::uint8_t> write_engine_body(const Descriptor &value) {
  std::string out;
  put_body_dict(out, value);
  return std::vector<std::uint8_t>(out.begin(), out.end());
}

bool parse_engine_data(const std::uint8_t *data, std::size_t size, Descriptor &out, std::string &error) {
  try {
    EngineParser p{data, size};
    p.ws();
    out = p.value(0);
    return true;
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    error = e.what();
    return false;
  }
}

std::vector<std::uint8_t> write_engine_data(const Descriptor &value) {
  std::string out = "\n\n";
  put_value(out, value, 0);
  out += '\n';
  return std::vector<std::uint8_t>(out.begin(), out.end());
}

}
