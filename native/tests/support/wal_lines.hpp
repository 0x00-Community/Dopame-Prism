#pragma once

#include "editor/assets/store/wal_frame.hpp"
#include "editor/base/json_types.hpp"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace test_support {

inline std::string file_text(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline std::vector<std::string> wal_lines(const std::string &path) {
  const std::string text = file_text(path);
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (pos < text.size()) {
    const editor::WalFrame f = editor::read_wal_frame(text.data(), text.size(), pos);
    if (f.kind == editor::WalFrameKind::Bad) {
      break;
    }
    out.push_back(text.substr(f.json, f.size));
    pos = f.next;
  }
  return out;
}

inline std::vector<editor::Json> wal_json(const std::string &path) {
  std::vector<editor::Json> out;
  for (const std::string &line : wal_lines(path)) {
    out.push_back(editor::Json::parse(line, nullptr, false));
  }
  return out;
}

}
