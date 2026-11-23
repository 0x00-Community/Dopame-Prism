#include "editor/psd_descriptor.hpp"

#include "editor/endian.hpp"

#include <cstring>
#include <stdexcept>

namespace editor {

namespace {

constexpr int kMaxDepth = 32;

class In {
public:
  In(const std::uint8_t *data, std::size_t size, std::size_t pos) : data_(data), size_(size), pos_(pos) {}
  std::size_t pos() const { return pos_; }
  void need(std::size_t n) const {
    if (n > size_ - pos_) {
      throw std::runtime_error("descriptor runs past its block");
    }
  }
  std::uint32_t u32() {
    need(4);
    const std::uint32_t v = load_be32(data_ + pos_);
    pos_ += 4;
    return v;
  }
  std::uint8_t u8() {
    need(1);
    return data_[pos_++];
  }
  double f64() {
    need(8);
    std::uint64_t bits = (static_cast<std::uint64_t>(load_be32(data_ + pos_)) << 32) | load_be32(data_ + pos_ + 4);
    pos_ += 8;
    double v = 0;
    std::memcpy(&v, &bits, 8);
    return v;
  }
  std::string raw(std::size_t n) {
    need(n);
    std::string s(reinterpret_cast<const char *>(data_ + pos_), n);
    pos_ += n;
    return s;
  }
  std::string id() {
    const std::uint32_t n = u32();
    return raw(n == 0 ? 4 : n);
  }
  std::string unicode() {
    const std::uint32_t n = u32();
    if (n > (1u << 20)) {
      throw std::runtime_error("descriptor string too long");
    }
    need(std::size_t{n} * 2);
    std::string s;
    for (std::uint32_t i = 0; i < n; ++i) {
      const std::uint16_t c = load_be16(data_ + pos_ + i * 2);
      if (c == 0) {
        continue;
      }
      if (c < 0x80) {
        s.push_back(static_cast<char>(c));
      } else if (c < 0x800) {
        s.push_back(static_cast<char>(0xC0 | (c >> 6)));
        s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
      } else {
        s.push_back(static_cast<char>(0xE0 | (c >> 12)));
        s.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        s.push_back(static_cast<char>(0x80 | (c & 0x3F)));
      }
    }
    pos_ += std::size_t{n} * 2;
    return s;
  }

private:
  const std::uint8_t *data_;
  std::size_t size_;
  std::size_t pos_;
};

Descriptor read_body(In &in, int depth);

Descriptor read_value(In &in, const std::string &type, int depth) {
  if (depth > kMaxDepth) {
    throw std::runtime_error("descriptor nested too deeply");
  }
  if (type == "Objc" || type == "GlbO") {
    return read_body(in, depth + 1);
  }
  if (type == "VlLs") {
    const std::uint32_t n = in.u32();
    Descriptor list = Descriptor::array();
    for (std::uint32_t i = 0; i < n; ++i) {
      const std::string t = in.raw(4);
      list.push_back(read_value(in, t, depth + 1));
    }
    return list;
  }
  if (type == "doub") {
    return in.f64();
  }
  if (type == "UntF") {
    const std::string unit = in.raw(4);
    return desc_unit(unit, in.f64());
  }
  if (type == "long") {
    return static_cast<std::int32_t>(in.u32());
  }
  if (type == "comp") {
    const std::uint64_t hi = in.u32();
    const std::uint64_t lo = in.u32();
    return static_cast<std::int64_t>((hi << 32) | lo);
  }
  if (type == "bool") {
    return in.u8() != 0;
  }
  if (type == "TEXT") {
    return in.unicode();
  }
  if (type == "enum") {
    const std::string t = in.id();
    return desc_enum(t, in.id());
  }
  if (type == "type" || type == "GlbC") {
    in.unicode();
    return Descriptor{{"_classref", in.id()}};
  }
  if (type == "tdta" || type == "alis") {
    const std::uint32_t n = in.u32();
    const std::string bytes = in.raw(n);
    static const char kDigits[] = "0123456789abcdef";
    std::string hex;
    for (unsigned char c : bytes) {
      hex.push_back(kDigits[c >> 4]);
      hex.push_back(kDigits[c & 15]);
    }
    return Descriptor{{"_raw", type}, {"_hex", hex}};
  }
  throw std::runtime_error("descriptor value type '" + type + "' is not supported");
}

Descriptor read_body(In &in, int depth) {
  Descriptor d = Descriptor::object();
  const std::string name = in.unicode();
  d["_class"] = in.id();
  if (!name.empty()) {
    d["_name"] = name;
  }
  const std::uint32_t count = in.u32();
  if (count > 4096) {
    throw std::runtime_error("descriptor has too many items");
  }
  for (std::uint32_t i = 0; i < count; ++i) {
    const std::string key = in.id();
    const std::string type = in.raw(4);
    d[key] = read_value(in, type, depth);
  }
  return d;
}

void put32(std::vector<std::uint8_t> &out, std::uint32_t v) {
  const std::size_t at = out.size();
  out.resize(at + 4);
  store_be32(out.data() + at, v);
}

void put_raw(std::vector<std::uint8_t> &out, const std::string &s) { out.insert(out.end(), s.begin(), s.end()); }

void put_id(std::vector<std::uint8_t> &out, const std::string &id) {
  if (id.size() == 4) {
    put32(out, 0);
  } else {
    put32(out, static_cast<std::uint32_t>(id.size()));
  }
  put_raw(out, id);
}

void put_unicode(std::vector<std::uint8_t> &out, const std::string &s) {
  std::vector<std::uint16_t> units;
  for (std::size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    std::uint32_t cp = c;
    std::size_t n = 1;
    if (c >= 0xE0 && i + 2 < s.size()) {
      cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
           (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
      n = 3;
    } else if (c >= 0xC0 && i + 1 < s.size()) {
      cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
      n = 2;
    }
    units.push_back(static_cast<std::uint16_t>(cp));
    i += n;
  }
  put32(out, static_cast<std::uint32_t>(units.size() + 1));
  for (std::uint16_t u : units) {
    out.push_back(static_cast<std::uint8_t>(u >> 8));
    out.push_back(static_cast<std::uint8_t>(u));
  }
  out.push_back(0);
  out.push_back(0);
}

void put_f64(std::vector<std::uint8_t> &out, double v) {
  std::uint64_t bits = 0;
  std::memcpy(&bits, &v, 8);
  put32(out, static_cast<std::uint32_t>(bits >> 32));
  put32(out, static_cast<std::uint32_t>(bits));
}

void write_body(std::vector<std::uint8_t> &out, const Descriptor &d);

void write_value(std::vector<std::uint8_t> &out, const Descriptor &v) {
  if (v.is_object() && v.contains("_class")) {
    put_raw(out, "Objc");
    write_body(out, v);
  } else if (v.is_object() && v.contains("_enum")) {
    put_raw(out, "enum");
    put_id(out, v["_enum"].get<std::string>());
    put_id(out, v["_value"].get<std::string>());
  } else if (v.is_object() && v.contains("_unit")) {
    put_raw(out, "UntF");
    put_raw(out, v["_unit"].get<std::string>());
    put_f64(out, v["_value"].get<double>());
  } else if (v.is_object() && v.contains("_raw")) {
    const std::string type = v["_raw"].get<std::string>();
    const std::string hex = v["_hex"].get<std::string>();
    put_raw(out, type);
    put32(out, static_cast<std::uint32_t>(hex.size() / 2));
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
      out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
  } else if (v.is_array()) {
    put_raw(out, "VlLs");
    put32(out, static_cast<std::uint32_t>(v.size()));
    for (const Descriptor &item : v) {
      write_value(out, item);
    }
  } else if (v.is_boolean()) {
    put_raw(out, "bool");
    out.push_back(v.get<bool>() ? 1 : 0);
  } else if (v.is_number_float()) {
    put_raw(out, "doub");
    put_f64(out, v.get<double>());
  } else if (v.is_number_integer()) {
    put_raw(out, "long");
    put32(out, static_cast<std::uint32_t>(v.get<std::int64_t>()));
  } else if (v.is_string()) {
    put_raw(out, "TEXT");
    put_unicode(out, v.get<std::string>());
  } else {
    throw std::runtime_error("descriptor value cannot be written");
  }
}

void write_body(std::vector<std::uint8_t> &out, const Descriptor &d) {
  put_unicode(out, d.value("_name", std::string()));
  put_id(out, d.value("_class", std::string("null")));
  std::uint32_t count = 0;
  for (auto it = d.begin(); it != d.end(); ++it) {
    count += it.key()[0] == '_' ? 0 : 1;
  }
  put32(out, count);
  for (auto it = d.begin(); it != d.end(); ++it) {
    if (it.key()[0] == '_') {
      continue;
    }
    put_id(out, it.key());
    write_value(out, it.value());
  }
}

}

bool read_descriptor(const std::uint8_t *data, std::size_t size, std::size_t &pos, Descriptor &out,
                     std::string &error) {
  try {
    In in(data, size, pos);
    out = read_body(in, 0);
    pos = in.pos();
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

void write_descriptor(std::vector<std::uint8_t> &out, const Descriptor &d) { write_body(out, d); }

bool read_versioned_descriptor(const std::vector<std::uint8_t> &block, std::size_t offset, Descriptor &out,
                               std::string &error) {
  if (block.size() < offset + 4 || load_be32(block.data() + offset) != 16) {
    error = "descriptor version is not 16";
    return false;
  }
  std::size_t pos = offset + 4;
  return read_descriptor(block.data(), block.size(), pos, out, error);
}

std::vector<std::uint8_t> versioned_descriptor(const Descriptor &d, std::size_t prefix) {
  std::vector<std::uint8_t> out(prefix, 0);
  put32(out, 16);
  write_body(out, d);
  return out;
}

Descriptor desc_object(const std::string &cls) { return Descriptor{{"_class", cls}}; }

Descriptor desc_enum(const std::string &type, const std::string &value) {
  return Descriptor{{"_enum", type}, {"_value", value}};
}

Descriptor desc_unit(const std::string &unit, double value) { return Descriptor{{"_unit", unit}, {"_value", value}}; }

double desc_number(const Descriptor &d, const char *key, double fallback) {
  if (!d.is_object() || !d.contains(key)) {
    return fallback;
  }
  const Descriptor &v = d[key];
  if (v.is_number()) {
    return v.get<double>();
  }
  if (v.is_object() && v.contains("_value") && v["_value"].is_number()) {
    return v["_value"].get<double>();
  }
  return fallback;
}

bool desc_bool(const Descriptor &d, const char *key, bool fallback) {
  return d.is_object() && d.contains(key) && d[key].is_boolean() ? d[key].get<bool>() : fallback;
}

std::string desc_enum_value(const Descriptor &d, const char *key) {
  if (!d.is_object() || !d.contains(key) || !d[key].is_object() || !d[key].contains("_value")) {
    return {};
  }
  return d[key]["_value"].get<std::string>();
}

}
