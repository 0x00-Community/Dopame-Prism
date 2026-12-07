#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fuzz {

constexpr std::uint64_t kMaxFuzzPixels = std::uint64_t{1} << 22;
constexpr std::uint64_t kMaxFuzzBytes = std::uint64_t{1} << 30;

struct Target {
  const char *name;
  void (*run)(const std::uint8_t *data, std::size_t size);
};

const std::vector<Target> &targets();
const Target *find_target(const std::string &name);
std::vector<std::uint8_t> journal_input(const std::vector<std::uint8_t> &wal, const std::vector<std::uint8_t> &pack);
// Sets `key` of the first or last journal record to the raw JSON text `value`; with `reframe` the record is framed
// again so its checksum holds and only the meaning is wrong.
std::vector<std::uint8_t> edit_journal_record(const std::vector<std::uint8_t> &input, const std::string &key,
                                              const std::string &value, bool last, bool reframe);

struct RecordedSession {
  std::vector<std::uint8_t> input;
  std::string digest;
  std::uint64_t revision = 0;
  int ops = 0;
};

RecordedSession record_session(unsigned seed, int ops);
std::string replay_digest(const std::vector<std::uint8_t> &input);

struct ReplayResult {
  bool ok = false;
  std::string digest;
  std::uint64_t revision = 0;
  std::uint64_t discarded = 0;
  bool damaged = false;
};

ReplayResult replay_journal(const std::vector<std::uint8_t> &input);

}
