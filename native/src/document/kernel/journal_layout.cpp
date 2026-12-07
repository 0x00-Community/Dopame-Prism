#include "editor/document/kernel/journal_layout.hpp"

#include "editor/assets/store/journal.hpp"

#include <cstring>
#include <random>

namespace editor {

namespace {

constexpr char kHexDigits[] = "0123456789abcdef";

std::string random_hex(std::size_t digits) {
  std::random_device device;
  std::string out;
  out.reserve(digits);
  while (out.size() < digits) {
    std::uint32_t word = device();
    for (int i = 0; i < 8 && out.size() < digits; ++i) {
      out.push_back(kHexDigits[word & 0xFu]);
      word >>= 4;
    }
  }
  return out;
}

bool lower_hex(const std::string &s, std::size_t at, std::size_t n) {
  if (at + n > s.size()) {
    return false;
  }
  for (std::size_t i = at; i < at + n; ++i) {
    const char c = s[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}

bool parse_decimal(const std::string &s, std::uint64_t &out) {
  if (s.empty() || s.size() > 20 || (s.size() > 1 && s[0] == '0')) {
    return false;
  }
  std::uint64_t v = 0;
  for (const char c : s) {
    if (c < '0' || c > '9') {
      return false;
    }
    const std::uint64_t d = static_cast<std::uint64_t>(c - '0');
    if (v > (UINT64_MAX - d) / 10) {
      return false;
    }
    v = v * 10 + d;
  }
  out = v;
  return true;
}

bool ends_with(const std::string &name, const char *suffix) {
  const std::size_t n = std::strlen(suffix);
  return name.size() > n && name.compare(name.size() - n, n, suffix) == 0;
}

std::vector<std::string> split_dots(const std::string &name) {
  std::vector<std::string> parts;
  std::size_t from = 0;
  for (;;) {
    const std::size_t dot = name.find('.', from);
    parts.push_back(name.substr(from, dot == std::string::npos ? std::string::npos : dot - from));
    if (dot == std::string::npos) {
      return parts;
    }
    from = dot + 1;
  }
}

bool plain_file_name(const std::string &name) {
  return !name.empty() && name.size() <= 255 && name != "." && name != ".." && name.find('/') == std::string::npos &&
         name.find('\0') == std::string::npos;
}

bool whole(const Json &j, const char *key, std::uint64_t &out) {
  if (!j.contains(key)) {
    return false;
  }
  const Json &v = j.at(key);
  if (v.is_number_unsigned()) {
    out = v.get<std::uint64_t>();
    return true;
  }
  if (v.is_number_integer() && v.get<std::int64_t>() >= 0) {
    out = static_cast<std::uint64_t>(v.get<std::int64_t>());
    return true;
  }
  return false;
}

bool text(const Json &j, const char *key, std::string &out) {
  if (!j.contains(key) || !j.at(key).is_string()) {
    return false;
  }
  out = j.at(key).get<std::string>();
  return true;
}

bool legacy_log_name(const std::string &name) {
  return journal_file_kind(name) == JournalFileKind::Legacy && (ends_with(name, ".wal") || ends_with(name, ".seg"));
}

bool legacy_pack_name(const std::string &name) {
  return journal_file_kind(name) == JournalFileKind::Legacy && (ends_with(name, ".pack") || ends_with(name, ".segpack"));
}

bool own_artifact(const std::string &journal, const std::string &name, const char *ext) {
  std::string owner;
  std::uint64_t file = 0;
  return ends_with(name, ext) && parse_artifact_name(name, owner, file) && owner == journal;
}

}

std::vector<std::string> Manifest::files() const {
  std::vector<std::string> out;
  for (const LogEntry &l : logs) {
    out.push_back(l.name);
    if (!l.pack.empty()) {
      out.push_back(l.pack);
    }
  }
  out.insert(out.end(), packs.begin(), packs.end());
  return out;
}

Json manifest_json(const Manifest &m) {
  Json logs = Json::array();
  for (const LogEntry &l : m.logs) {
    Json e{{"name", l.name}, {"base_revision", l.base_revision}};
    if (!l.pack.empty()) {
      e["pack"] = l.pack;
    }
    if (l.sealed) {
      e["end"] = l.end;
    }
    if (l.legacy) {
      e["legacy"] = true;
    }
    logs.push_back(std::move(e));
  }
  Json out{{"kind", "manifest"},  {"format", kJournalFormat}, {"journal", m.journal}, {"generation", m.generation},
           {"next_file", m.next_file}, {"logs", std::move(logs)}, {"packs", m.packs},   {"retained", m.retained},
           {"time_ms", m.time_ms}};
  if (!m.stop.empty()) {
    out["stop"] = Json{{"file", m.stop.file}, {"offset", m.stop.offset}, {"revision", m.stop.revision}, {"reason", m.stop.reason}};
  }
  if (!m.adopted.empty()) {
    out["adopted"] = m.adopted;
  }
  if (!m.document.empty()) {
    out["document"] = m.document;
  }
  if (!m.aliases.empty()) {
    Json aliases = Json::array();
    for (const auto &a : m.aliases) {
      aliases.push_back(Json::array({a.first, a.second}));
    }
    out["aliases"] = std::move(aliases);
  }
  return out;
}

bool manifest_from_json(const Json &j, Manifest &out, std::string &why) {
  Manifest m;
  std::uint64_t format = 0;
  if (!j.is_object() || j.value("kind", "") != "manifest" || !whole(j, "format", format)) {
    why = "not a manifest";
    return false;
  }
  if (format != static_cast<std::uint64_t>(kJournalFormat)) {
    why = "manifest format " + std::to_string(format) + " is not supported";
    return false;
  }
  if (!text(j, "journal", m.journal) || !valid_journal_uuid(m.journal) || !whole(j, "generation", m.generation) ||
      !whole(j, "next_file", m.next_file) || !j.contains("logs") || !j.at("logs").is_array() || j.at("logs").empty()) {
    why = "manifest fields are missing or malformed";
    return false;
  }
  for (const Json &e : j.at("logs")) {
    LogEntry l;
    if (!e.is_object() || !text(e, "name", l.name) || !whole(e, "base_revision", l.base_revision)) {
      why = "a manifest log entry is malformed";
      return false;
    }
    l.legacy = e.value("legacy", false);
    if (e.contains("pack") && !text(e, "pack", l.pack)) {
      why = "a manifest pack name is malformed";
      return false;
    }
    if (e.contains("end")) {
      if (!whole(e, "end", l.end)) {
        why = "a manifest log end is malformed";
        return false;
      }
      l.sealed = true;
    }
    const bool log_ok = l.legacy ? legacy_log_name(l.name) : own_artifact(m.journal, l.name, ".jlog");
    const bool pack_ok = l.pack.empty() || (l.legacy ? legacy_pack_name(l.pack) || own_artifact(m.journal, l.pack, ".jpack")
                                                     : own_artifact(m.journal, l.pack, ".jpack"));
    if (!log_ok || !pack_ok) {
      why = "manifest names a file that is not part of journal " + m.journal;
      return false;
    }
    m.logs.push_back(std::move(l));
  }
  for (const char *field : {"packs", "retained"}) {
    if (!j.contains(field) || !j.at(field).is_array()) {
      why = std::string("manifest ") + field + " is malformed";
      return false;
    }
    for (const Json &p : j.at(field)) {
      if (!p.is_string() || !plain_file_name(p.get<std::string>())) {
        why = std::string("manifest ") + field + " holds a bad name";
        return false;
      }
      const std::string name = p.get<std::string>();
      if (std::strcmp(field, "packs") == 0 && !own_artifact(m.journal, name, ".jpack") && !legacy_pack_name(name)) {
        why = "manifest lists a pack that is not part of journal " + m.journal;
        return false;
      }
      (std::strcmp(field, "packs") == 0 ? m.packs : m.retained).push_back(name);
    }
  }
  if (j.contains("stop")) {
    const Json &s = j.at("stop");
    if (!s.is_object() || !text(s, "file", m.stop.file) || !whole(s, "offset", m.stop.offset) ||
        !whole(s, "revision", m.stop.revision) || !text(s, "reason", m.stop.reason) || !plain_file_name(m.stop.file)) {
      why = "manifest stop is malformed";
      return false;
    }
  }
  if (j.contains("adopted") && !text(j, "adopted", m.adopted)) {
    why = "manifest adopted is malformed";
    return false;
  }
  if (j.contains("document") && !text(j, "document", m.document)) {
    why = "manifest document is malformed";
    return false;
  }
  if (j.contains("aliases")) {
    if (!j.at("aliases").is_array()) {
      why = "manifest aliases are malformed";
      return false;
    }
    for (const Json &a : j.at("aliases")) {
      if (!a.is_array() || a.size() != 2 || !a[0].is_string() || !a[1].is_string()) {
        why = "manifest aliases are malformed";
        return false;
      }
      m.aliases.emplace_back(a[0].get<std::string>(), a[1].get<std::string>());
    }
  }
  if (j.contains("time_ms")) {
    const Json &t = j.at("time_ms");
    if (!t.is_number_integer() ||
        (t.is_number_unsigned() && t.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))) {
      why = "manifest time_ms is not a whole number in range";
      return false;
    }
    m.time_ms = t.get<std::int64_t>();
  }
  out = std::move(m);
  return true;
}

Json header_json(const LogHeader &h) {
  return Json{{"kind", "header"},       {"format", kJournalFormat},    {"journal", h.journal},
              {"file", h.file},         {"predecessor", h.predecessor}, {"base_revision", h.base_revision},
              {"generation", h.generation}};
}

bool header_from_json(const Json &j, LogHeader &out) {
  std::uint64_t format = 0;
  LogHeader h;
  if (!j.is_object() || j.value("kind", "") != "header" || !whole(j, "format", format) ||
      format != static_cast<std::uint64_t>(kJournalFormat) || !text(j, "journal", h.journal) ||
      !text(j, "file", h.file) || !text(j, "predecessor", h.predecessor) || !whole(j, "base_revision", h.base_revision) ||
      !whole(j, "generation", h.generation)) {
    return false;
  }
  out = std::move(h);
  return true;
}

std::string new_journal_uuid() { return random_hex(32); }

std::string new_attempt() { return random_hex(8); }

bool valid_journal_uuid(const std::string &id) { return id.size() == 32 && lower_hex(id, 0, 32); }

std::string manifest_name(const std::string &journal, std::uint64_t generation) {
  return journal + "." + std::to_string(generation) + ".jman";
}

bool parse_manifest_name(const std::string &name, std::string &journal, std::uint64_t &generation) {
  const std::vector<std::string> parts = split_dots(name);
  if (parts.size() != 3 || parts[2] != "jman" || !valid_journal_uuid(parts[0]) || !parse_decimal(parts[1], generation)) {
    return false;
  }
  journal = parts[0];
  return true;
}

std::string artifact_stem(const std::string &journal, std::uint64_t file, const std::string &attempt) {
  return journal + "." + std::to_string(file) + "." + attempt;
}

bool parse_artifact_name(const std::string &name, std::string &journal, std::uint64_t &file) {
  const std::vector<std::string> parts = split_dots(name);
  if (parts.size() != 4 || (parts[3] != "jlog" && parts[3] != "jpack") || !valid_journal_uuid(parts[0]) ||
      !parse_decimal(parts[1], file) || parts[2].size() != 8 || !lower_hex(parts[2], 0, 8)) {
    return false;
  }
  journal = parts[0];
  return true;
}

JournalFileKind journal_file_kind(const std::string &name) {
  if (name == "requests.log") {
    return JournalFileKind::Requests;
  }
  if (name.find(".cut-") != std::string::npos) {
    return JournalFileKind::Cut;
  }
  if (temporary_name(name)) {
    return JournalFileKind::Temporary;
  }
  std::string journal;
  std::uint64_t n = 0;
  if (parse_manifest_name(name, journal, n)) {
    return JournalFileKind::Manifest;
  }
  if (parse_artifact_name(name, journal, n)) {
    return ends_with(name, ".jlog") ? JournalFileKind::Log : JournalFileKind::Pack;
  }
  for (const char *suffix : {".wal", ".pack", ".segpack", ".seg"}) {
    if (ends_with(name, suffix) && valid_segment_name(name.substr(0, name.size() - std::strlen(suffix)))) {
      return JournalFileKind::Legacy;
    }
  }
  return JournalFileKind::Other;
}

}
