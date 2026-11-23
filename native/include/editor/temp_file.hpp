#pragma once

#include <string>
#include <unistd.h>
#include <utility>

namespace editor {

class TempFile {
public:
  TempFile() = default;
  explicit TempFile(std::string path) : path_(std::move(path)), armed_(true) {}
  ~TempFile() { discard(); }
  TempFile(TempFile &&other) noexcept : path_(std::move(other.path_)), armed_(other.armed_) { other.armed_ = false; }
  TempFile &operator=(TempFile &&other) noexcept {
    if (this != &other) {
      discard();
      path_ = std::move(other.path_);
      armed_ = other.armed_;
      other.armed_ = false;
    }
    return *this;
  }
  TempFile(const TempFile &) = delete;
  TempFile &operator=(const TempFile &) = delete;

  const std::string &path() const { return path_; }
  bool armed() const { return armed_; }
  void moved_to(std::string path) noexcept { path_ = std::move(path); }
  void commit() noexcept { armed_ = false; }

  void discard() noexcept {
    if (armed_) {
      ::unlink(path_.c_str());
      armed_ = false;
    }
  }

private:
  std::string path_;
  bool armed_ = false;
};

}
