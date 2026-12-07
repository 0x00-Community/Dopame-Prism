#pragma once

#include "editor/base/json_types.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace editor {

constexpr int kJournalFormat = 2;

struct LogEntry {
  std::string name;
  std::string pack;
  std::uint64_t base_revision = 0;
  bool sealed = false;
  std::uint64_t end = 0;
  bool legacy = false;
};

struct JournalStop {
  std::string file;
  std::uint64_t offset = 0;
  std::uint64_t revision = 0;
  std::string reason;
  bool empty() const { return file.empty(); }
};

struct Manifest {
  std::string journal;
  std::uint64_t generation = 0;
  std::uint64_t next_file = 1;
  std::vector<LogEntry> logs;
  std::vector<std::string> packs;
  std::vector<std::string> retained;
  JournalStop stop;
  std::string adopted;
  std::string document;
  std::vector<std::pair<std::string, std::string>> aliases;
  std::int64_t time_ms = 0;

  std::vector<std::string> files() const;
};

struct LogHeader {
  std::string journal;
  std::string file;
  std::string predecessor;
  std::uint64_t base_revision = 0;
  std::uint64_t generation = 0;
};

enum class JournalFileKind : std::uint8_t { Manifest, Log, Pack, Requests, Temporary, Cut, Legacy, Other };

Json manifest_json(const Manifest &m);
bool manifest_from_json(const Json &j, Manifest &out, std::string &why);
Json header_json(const LogHeader &h);
bool header_from_json(const Json &j, LogHeader &out);

std::string new_journal_uuid();
std::string new_attempt();
std::string manifest_name(const std::string &journal, std::uint64_t generation);
bool parse_manifest_name(const std::string &name, std::string &journal, std::uint64_t &generation);
std::string artifact_stem(const std::string &journal, std::uint64_t file, const std::string &attempt);
bool parse_artifact_name(const std::string &name, std::string &journal, std::uint64_t &file);
JournalFileKind journal_file_kind(const std::string &name);
bool valid_journal_uuid(const std::string &id);

}
