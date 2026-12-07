#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace editor {

enum class WalFrameKind : std::uint8_t { Framed, Legacy, Bad };

struct WalFrame {
  WalFrameKind kind = WalFrameKind::Bad;
  std::size_t json = 0;
  std::size_t size = 0;
  std::size_t next = 0;
};

std::string frame_wal_record(const std::string &json);
WalFrame read_wal_frame(const char *data, std::size_t size, std::size_t pos);
bool wal_frame_follows(const char *data, std::size_t size, std::size_t from);
// Whether a whole framed record (tag, length, checksum digits and the newline where the length puts it) starts at
// `pos`, whatever its checksum: an append cut short never leaves one, so a bad record like this is damage.
bool wal_frame_complete(const char *data, std::size_t size, std::size_t pos);

}
