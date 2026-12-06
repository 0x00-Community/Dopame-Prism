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

}
