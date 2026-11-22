#pragma once

#include "editor/unique_fd.hpp"

#include <map>
#include <string>

namespace editor {

class Journal {
public:
  explicit Journal(std::string data_dir);
  ~Journal();
  Journal(const Journal &) = delete;
  Journal &operator=(const Journal &) = delete;

  const std::string &directory() const { return dir_; }
  std::string path_for(const std::string &document_id) const;
  void append(const std::string &document_id, const std::string &line);
  void close(const std::string &document_id);
  void close_all();

private:
  int open_fd(const std::string &document_id);

  std::string dir_;
  std::map<std::string, UniqueFd> fds_;
};

}
