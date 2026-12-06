#include "harness.hpp"

#include "editor/assets/store/wal_frame.hpp"
#include "editor/base/crc32c.hpp"

#include <cstdio>
#include <string>

using namespace editor;

TEST(wal_frame_round_trips_and_names_length_and_checksum) {
  const std::string json = "{\"kind\":\"commit\",\"revision\":2}";
  const std::string frame = frame_wal_record(json);
  char crc[9];
  std::snprintf(crc, sizeof crc, "%08x", crc32c(json.data(), json.size()));
  CHECK_EQ(frame, "R1 " + std::to_string(json.size()) + " " + crc + " " + json + "\n");
  const WalFrame f = read_wal_frame(frame.data(), frame.size(), 0);
  CHECK(f.kind == WalFrameKind::Framed);
  CHECK_EQ(frame.substr(f.json, f.size), json);
  CHECK_EQ(f.next, frame.size());
}

TEST(wal_frame_rejects_every_single_byte_change_and_every_cut) {
  const std::string json = "{\"kind\":\"commit\",\"revision\":12,\"transaction_id\":\"tx-1\"}";
  const std::string frame = frame_wal_record(json);
  int rejected = 0;
  for (std::size_t i = 0; i < frame.size(); ++i) {
    for (unsigned char bit : {0x01, 0x10, 0x80}) {
      std::string bad = frame;
      bad[i] = static_cast<char>(bad[i] ^ bit);
      rejected += read_wal_frame(bad.data(), bad.size(), 0).kind == WalFrameKind::Framed ? 0 : 1;
    }
  }
  CHECK_EQ(rejected, static_cast<int>(frame.size() * 3));
  for (std::size_t cut = 0; cut < frame.size(); ++cut) {
    CHECK(read_wal_frame(frame.data(), cut, 0).kind == WalFrameKind::Bad);
  }
  std::string parses = frame;
  const std::size_t digit = parses.find("12");
  parses[digit] = '7';
  CHECK(read_wal_frame(parses.data(), parses.size(), 0).kind == WalFrameKind::Bad);
}

TEST(wal_frame_reads_legacy_lines_and_finds_later_frames) {
  const std::string legacy = "{\"kind\":\"create\",\"revision\":0}\n";
  WalFrame f = read_wal_frame(legacy.data(), legacy.size(), 0);
  CHECK(f.kind == WalFrameKind::Legacy);
  CHECK_EQ(f.size, legacy.size() - 1);
  CHECK(read_wal_frame(legacy.data(), legacy.size() - 1, 0).kind == WalFrameKind::Bad);
  const std::string a = frame_wal_record("{\"revision\":1,\"name\":\"R1 3 00000000 abc\"}");
  const std::string b = frame_wal_record("{\"revision\":2}");
  std::string file = a + b;
  CHECK(wal_frame_follows(file.data(), file.size(), 1));
  CHECK(!wal_frame_follows(file.data(), file.size(), a.size() + 1));
  file[5] = 'x';
  CHECK(read_wal_frame(file.data(), file.size(), 0).kind == WalFrameKind::Bad);
  CHECK(wal_frame_follows(file.data(), file.size(), 1));
  const std::string zeros(600, '\0');
  CHECK(read_wal_frame(zeros.data(), zeros.size(), 0).kind == WalFrameKind::Bad);
  CHECK(!wal_frame_follows(zeros.data(), zeros.size(), 0));
}
