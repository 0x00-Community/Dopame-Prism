#pragma once

#include "editor/assets/store/journal.hpp"
#include "editor/base/json_types.hpp"
#include "editor/base/mapped_file.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/document.hpp"
#include "editor/document/kernel/journal_layout.hpp"
#include "editor/document/kernel/receipts.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace editor {

class ThreadPool;

namespace journal_replay {

using TileMap = std::map<std::pair<int, int>, std::string>;

struct MaskReplay {
  std::uint8_t value = 255;
  bool enabled = true;
  TileMap tiles;
};

struct Replay {
  std::string name;
  int width = 0;
  int height = 0;
  std::uint64_t revision = 0;
  std::int64_t time_ms = 0;
  Json nodes = Json::array();
  std::map<std::string, TileMap> layers;
  std::map<std::string, MaskReplay> masks;
  bool selection = false;
  std::uint64_t selection_generation = 0;
  TileMap selection_tiles;
  Json channels = Json::array();
  Json paths = Json::array();
  Json comps = Json::array();
  Json annotations = Json::object();
  Json light = Json::object();
  Json palette = Json::array();
  Json duotone = Json::array();
  Json guides = Json::object();
  Json info = Json::object();
  Json psd_kept;
  int depth = 8;
  bool gray = false;
  std::string mode = "rgb";
  Json profile;
  bool started = false;
  std::size_t records = 0;
  std::set<std::string> ids;
  std::string public_id;
  std::vector<std::pair<std::string, std::string>> aliases;
  std::deque<ReceiptRecord> receipts;
  std::vector<PrecisionNote> precision;
  std::string recover_from;
  std::string recover_to;
  std::string next;
  std::vector<std::string> link_packs;
};

class RecordDamage : public std::runtime_error {
public:
  explicit RecordDamage(const std::string &why) : std::runtime_error(why) {}
};

struct PackEntry {
  const std::uint8_t *base = nullptr;
  std::size_t offset = 0;
  std::uint32_t size = 0;
  Sha256Digest digest{};
};

struct PackSet {
  bool hashed = false;
  std::vector<MappedFile> files;
  std::map<std::string, PackEntry> index;
  std::map<std::string, std::string> where;
  std::map<std::string, std::uint64_t> damaged;
};

PackSet index_packs(const Journal &journal, const std::vector<std::string> &packs, bool hashed, ThreadPool *pool);

struct Damage {
  std::string file;
  std::uint64_t offset = 0;
  std::string reason;
  std::size_t log = 0;
  bool empty() const { return file.empty(); }
};

struct LogRead {
  std::uint64_t valid = 0;
  std::uint64_t size = 0;
  bool read = false;
};

struct JournalRead {
  Manifest manifest;
  std::string manifest_file;
  Replay r;
  Damage damage;
  std::vector<LogRead> logs;
  std::uint64_t bytes = 0;
};

JournalRead read_journal(const Journal &journal, const Manifest &m, const PackSet *packs);
bool read_manifest(const Journal &journal, const std::string &name, Manifest &out, std::string &why);

struct LegacyChain {
  Replay r;
  std::vector<std::string> logs;
  std::vector<std::uint64_t> ends;
  std::vector<std::uint64_t> bases;
  std::vector<std::string> packs;
  std::string missing;
  bool corrupt = false;
  bool stopped = false;
  bool torn = false;
  std::uint64_t bad_at = 0;
  std::string corrupt_file;
  std::string reason;
  std::string placed;
  std::vector<std::string> unplaced;
};

LegacyChain read_legacy_chain(const Journal &journal, const std::string &id);

struct Restored {
  DocState state;
  std::string name;
  std::uint64_t revision = 0;
  std::size_t records = 0;
  std::uint64_t clock = 0;
  std::size_t restored = 0;
  std::vector<std::string> packed;
  std::vector<std::pair<std::string, std::string>> where;
  std::vector<PrecisionNote> precision;
};

std::uint64_t numeric_id(const std::string &id, char prefix);
Restored restore_state(const std::string &journal_id, const Replay &r, const PackSet &packs, ThreadPool &pool);
void validate_nodes(const Json &nodes, const Json *previous, int depth);
void validate_channels(const Json &channels);
void validate_paths(const Json &paths);
void validate_document_fields(const Json &guides, const Json &light, const Json &duotone, const Json *psd_kept);

}
}
