#pragma once

#include "editor/assets/store/journal.hpp"
#include "editor/base/json_types.hpp"
#include "editor/base/sha256.hpp"
#include "editor/document/document.hpp"
#include "editor/document/kernel/receipts.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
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
  std::size_t records = 0;
  std::uint64_t valid_bytes = 0;
  std::uint64_t bad_at = 0;
  bool corrupt = false;
  bool stopped = false;
  std::set<std::string> ids;
  std::string next;
  std::vector<std::string> packs;
  std::deque<ReceiptRecord> receipts;
  std::vector<PrecisionNote> precision;
  std::string recover_from;
  std::string recover_to;
};

struct PackEntry {
  const std::uint8_t *base = nullptr;
  std::size_t offset = 0;
  std::uint32_t size = 0;
  Sha256Digest digest{};
};

struct Chain {
  Replay r;
  std::vector<std::string> segments;
  std::vector<std::string> packs;
  std::string last;
  std::uint64_t last_size = 0;
  std::uint64_t bytes = 0;
  std::string missing;
  bool corrupt = false;
  std::string corrupt_file;
  std::string placed;
  std::size_t linked_segments = 0;
  std::vector<std::string> unplaced;
};

struct Restored {
  DocState state;
  std::string name;
  std::uint64_t revision = 0;
  std::size_t records = 0;
  std::uint64_t valid_bytes = 0;
  std::uint64_t discarded = 0;
  std::uint64_t pack_valid = 0;
  std::uint64_t clock = 0;
  std::size_t restored = 0;
  std::vector<std::string> packed;
  std::string last;
  std::vector<std::string> packs;
  std::vector<std::pair<std::string, std::string>> where;
  std::vector<PrecisionNote> precision;
};

bool file_exists(const std::string &path);
void replay_into(Replay &r, const std::uint8_t *data, std::size_t size);
Chain read_chain(const Journal &journal, const std::string &id);
std::vector<std::string> chain_files(const Journal &journal, const Chain &c);
std::vector<std::string> removable_files(const Journal &journal, const Chain &c);
std::map<std::string, PackEntry> index_pack(const std::uint8_t *data, std::size_t size, std::uint64_t &valid,
                                            ThreadPool &pool);
std::uint64_t numeric_id(const std::string &id, char prefix);
Restored restore_journal(const std::string &old_id, const Journal &journal, ThreadPool &pool, bool truncate_corrupt);

}
}
