#pragma once

#include "editor/assets/store/wal_frame.hpp"
#include "editor/base/json_types.hpp"

#include <filesystem>
#include <fstream>
#include <map>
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

struct JournalFiles {
  std::string uuid;
  std::string manifest;
  editor::Json layout;
  std::vector<std::string> logs;
  std::vector<std::string> packs;
  std::string public_id;
};

inline std::vector<editor::Json> log_records(const std::string &path) {
  std::vector<editor::Json> out;
  for (editor::Json &j : wal_json(path)) {
    if (!(j.is_object() && j.value("kind", "") == "header")) {
      out.push_back(std::move(j));
    }
  }
  return out;
}

inline std::vector<JournalFiles> journal_layouts(const std::string &dir) {
  std::map<std::string, std::pair<std::uint64_t, std::string>> top;
  std::error_code ec;
  for (const auto &e : std::filesystem::directory_iterator(dir, ec)) {
    const std::string name = e.path().filename().string();
    const std::size_t a = name.find('.');
    const std::size_t b = a == std::string::npos ? a : name.find('.', a + 1);
    if (b == std::string::npos || name.compare(b, std::string::npos, ".jman") != 0) {
      continue;
    }
    const std::uint64_t gen = std::stoull(name.substr(a + 1, b - a - 1));
    auto &slot = top[name.substr(0, a)];
    if (slot.second.empty() || gen > slot.first) {
      slot = {gen, name};
    }
  }
  std::vector<JournalFiles> out;
  for (const auto &kv : top) {
    JournalFiles f;
    f.uuid = kv.first;
    f.manifest = dir + "/" + kv.second.second;
    const std::vector<editor::Json> frames = wal_json(f.manifest);
    if (frames.empty() || !frames[0].is_object()) {
      continue;
    }
    f.layout = frames[0];
    for (const editor::Json &l : f.layout["logs"]) {
      f.logs.push_back(dir + "/" + l["name"].get<std::string>());
      if (l.contains("pack")) {
        f.packs.push_back(dir + "/" + l["pack"].get<std::string>());
      }
    }
    for (const editor::Json &p : f.layout["packs"]) {
      f.packs.push_back(dir + "/" + p.get<std::string>());
    }
    for (std::size_t i = 0; i < f.logs.size(); ++i) {
      const std::string &log = f.logs[i];
      if (f.layout["logs"][i].value("legacy", false) && f.layout.contains("adopted")) {
        f.public_id = f.layout["adopted"].get<std::string>();
        continue;
      }
      for (const editor::Json &r : log_records(log)) {
        if (!r.is_object()) {
          continue;
        }
        if (r.value("kind", "") == "recover" && r.contains("to")) {
          f.public_id = r["to"].get<std::string>();
        } else if (r.contains("snapshot") && r.contains("document_id")) {
          f.public_id = r["document_id"].get<std::string>();
        }
      }
    }
    out.push_back(std::move(f));
  }
  return out;
}

inline JournalFiles journal_for(const std::string &dir, const std::string &doc) {
  for (JournalFiles &f : journal_layouts(dir)) {
    if (f.public_id == doc) {
      return f;
    }
  }
  return JournalFiles{};
}

inline std::vector<editor::Json> journal_records(const std::string &dir, const std::string &doc) {
  std::vector<editor::Json> out;
  for (const std::string &log : journal_for(dir, doc).logs) {
    for (editor::Json &r : log_records(log)) {
      out.push_back(std::move(r));
    }
  }
  return out;
}

inline std::string tail_log(const std::string &dir, const std::string &doc) {
  const JournalFiles f = journal_for(dir, doc);
  return f.logs.empty() ? std::string() : f.logs.back();
}

}
