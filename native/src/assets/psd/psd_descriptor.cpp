#include "psd_descriptor_internal.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/hex.hpp"
#include "editor/base/status.hpp"
#include "editor/base/text_encoding.hpp"

#include <cstring>
#include <stdexcept>

namespace editor {

namespace {

constexpr int kMaxDepth = 32;

std::string read_id(ByteReader &in) {
  const std::uint32_t n = in.u32();
  return in.raw(n == 0 ? 4 : n);
}

std::string read_unicode(ByteReader &in) {
  const std::uint32_t n = in.u32();
  if (n > (1u << 20)) {
    throw ParseError("descriptor string too long");
  }
  in.need(std::size_t{n} * 2);
  std::vector<std::uint16_t> units(n);
  for (std::uint16_t &u : units) {
    u = in.u16();
  }
  return utf16_to_utf8(units);
}

Descriptor read_body(ByteReader &in, int depth);

void skip_reference(ByteReader &in) {
  const std::uint32_t n = in.u32();
  if (n > 4096) {
    throw ParseError("descriptor reference too long");
  }
  for (std::uint32_t i = 0; i < n; ++i) {
    const std::string form = in.raw(4);
    if (form == "Idnt" || form == "indx") {
      in.u32();
      continue;
    }
    read_unicode(in);
    read_id(in);
    if (form == "prop") {
      read_id(in);
    } else if (form == "Enmr") {
      read_id(in);
      read_id(in);
    } else if (form == "rele") {
      in.u32();
    } else if (form == "name") {
      read_unicode(in);
    } else if (form != "Clss") {
      throw ParseError("descriptor reference form '" + form + "' is not supported");
    }
  }
}

Descriptor read_value(ByteReader &in, const std::string &type, int depth) {
  if (depth > kMaxDepth) {
    throw ParseError("descriptor nested too deeply");
  }
  if (type == "Objc") {
    return read_body(in, depth + 1);
  }
  if (type == "GlbO") {
    Descriptor d = read_body(in, depth + 1);
    d["_global"] = true;
    return d;
  }
  if (type == "obj ") {
    const std::size_t start = in.pos();
    skip_reference(in);
    const std::size_t end = in.pos();
    in.seek(start);
    const std::string hex = to_hex(in.here(), end - start);
    in.seek(end);
    return Descriptor{{"_ref", hex}};
  }
  if (type == "ObAr") {
    const std::uint32_t items = in.u32();
    Descriptor d = read_body(in, depth + 1);
    d["_objarray"] = items;
    return d;
  }
  if (type == "UnFl") {
    const std::string unit = in.raw(4);
    const std::uint32_t n = in.u32();
    if (n > (1u << 20)) {
      throw ParseError("descriptor unit list too long");
    }
    in.need(std::size_t{n} * 8);
    Descriptor values = Descriptor::array();
    for (std::uint32_t i = 0; i < n; ++i) {
      values.push_back(in.f64());
    }
    return Descriptor{{"_unitfloats", unit}, {"_values", std::move(values)}};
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
    return Descriptor{{"_comp", static_cast<std::int64_t>(in.u64())}};
  }
  if (type == "bool") {
    return in.u8() != 0;
  }
  if (type == "TEXT") {
    return read_unicode(in);
  }
  if (type == "enum") {
    const std::string t = read_id(in);
    return desc_enum(t, read_id(in));
  }
  if (type == "type" || type == "GlbC") {
    const std::string name = read_unicode(in);
    return Descriptor{{"_classref", read_id(in)}, {"_reftype", type}, {"_refname", name}};
  }
  if (type == "tdta" || type == "alis" || type == "Pth ") {
    const std::uint32_t n = in.u32();
    in.need(n);
    const std::string hex = to_hex(in.here(), n);
    in.skip(n);
    return Descriptor{{"_raw", type}, {"_hex", hex}};
  }
  throw ParseError("descriptor value type '" + type + "' is not supported");
}

Descriptor read_body(ByteReader &in, int depth) {
  Descriptor d = Descriptor::object();
  const std::string name = read_unicode(in);
  d["_class"] = read_id(in);
  if (!name.empty()) {
    d["_name"] = name;
  }
  const std::uint32_t count = in.u32();
  if (count > 4096) {
    throw ParseError("descriptor has too many items");
  }
  for (std::uint32_t i = 0; i < count; ++i) {
    const std::string key = read_id(in);
    const std::string type = in.raw(4);
    d[key] = read_value(in, type, depth);
  }
  return d;
}

using Writer = ByteWriter<std::vector<std::uint8_t>>;

void put_id(Writer &out, const std::string &id) {
  out.u32(id.size() == 4 ? 0 : static_cast<std::uint32_t>(id.size()));
  out.raw(id);
}

void put_unicode(Writer &out, const std::string &s) {
  const std::vector<std::uint16_t> units = utf8_to_utf16(s);
  out.u32(static_cast<std::uint32_t>(units.size() + 1));
  for (std::uint16_t u : units) {
    out.u16(u);
  }
  out.u16(0);
}

void write_body(Writer &out, const Descriptor &d);

void put_hex(Writer &out, const std::string &hex) {
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.u8(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
  }
}

void write_value(Writer &out, const Descriptor &v) {
  if (v.is_object() && v.contains("_objarray")) {
    out.raw("ObAr");
    out.u32(v["_objarray"].get<std::uint32_t>());
    write_body(out, v);
  } else if (v.is_object() && v.contains("_unitfloats")) {
    out.raw("UnFl");
    out.raw(v["_unitfloats"].get<std::string>());
    out.u32(static_cast<std::uint32_t>(v["_values"].size()));
    for (const Descriptor &x : v["_values"]) {
      out.f64(x.get<double>());
    }
  } else if (v.is_object() && v.contains("_class")) {
    out.raw(v.value("_global", false) ? "GlbO" : "Objc");
    write_body(out, v);
  } else if (v.is_object() && v.contains("_ref")) {
    out.raw("obj ");
    put_hex(out, v["_ref"].get<std::string>());
  } else if (v.is_object() && v.contains("_comp")) {
    out.raw("comp");
    out.u64(static_cast<std::uint64_t>(v["_comp"].get<std::int64_t>()));
  } else if (v.is_object() && v.contains("_classref")) {
    out.raw(v.value("_reftype", std::string("type")));
    put_unicode(out, v.value("_refname", std::string()));
    put_id(out, v["_classref"].get<std::string>());
  } else if (v.is_object() && v.contains("_enum")) {
    out.raw("enum");
    put_id(out, v["_enum"].get<std::string>());
    put_id(out, v["_value"].get<std::string>());
  } else if (v.is_object() && v.contains("_unit")) {
    out.raw("UntF");
    out.raw(v["_unit"].get<std::string>());
    out.f64(v["_value"].get<double>());
  } else if (v.is_object() && v.contains("_raw")) {
    const std::string type = v["_raw"].get<std::string>();
    const std::string hex = v["_hex"].get<std::string>();
    out.raw(type);
    out.u32(static_cast<std::uint32_t>(hex.size() / 2));
    put_hex(out, hex);
  } else if (v.is_array()) {
    out.raw("VlLs");
    out.u32(static_cast<std::uint32_t>(v.size()));
    for (const Descriptor &item : v) {
      write_value(out, item);
    }
  } else if (v.is_boolean()) {
    out.raw("bool");
    out.u8(v.get<bool>() ? 1 : 0);
  } else if (v.is_number_float()) {
    out.raw("doub");
    out.f64(v.get<double>());
  } else if (v.is_number_integer()) {
    out.raw("long");
    out.u32(static_cast<std::uint32_t>(v.get<std::int64_t>()));
  } else if (v.is_string()) {
    out.raw("TEXT");
    put_unicode(out, v.get<std::string>());
  } else {
    throw std::runtime_error("descriptor value cannot be written");
  }
}

void write_body(Writer &out, const Descriptor &d) {
  put_unicode(out, d.value("_name", std::string()));
  put_id(out, d.value("_class", std::string("null")));
  std::uint32_t count = 0;
  for (auto it = d.begin(); it != d.end(); ++it) {
    count += it.key()[0] == '_' ? 0 : 1;
  }
  out.u32(count);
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
    ByteReader in(data, size, Endian::Big, "descriptor runs past its block");
    in.seek(pos);
    out = read_body(in, 0);
    pos = in.pos();
    return true;
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
    error = e.what();
    return false;
  }
}

void write_descriptor(std::vector<std::uint8_t> &out, const Descriptor &d) {
  Writer w(out);
  write_body(w, d);
}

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
  Writer w(out);
  w.u32(16);
  write_body(w, d);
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
  if (v.is_object() && v.contains("_comp")) {
    return static_cast<double>(v["_comp"].get<std::int64_t>());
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
