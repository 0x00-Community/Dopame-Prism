#pragma once

#include "editor/base/unique_fd.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace editor {

class MappedFile {
public:
  MappedFile() = default;
  explicit MappedFile(const std::string &path);
  ~MappedFile();
  MappedFile(MappedFile &&other) noexcept;
  MappedFile &operator=(MappedFile &&other) noexcept;
  MappedFile(const MappedFile &) = delete;
  MappedFile &operator=(const MappedFile &) = delete;

  const std::uint8_t *data() const { return static_cast<const std::uint8_t *>(addr_); }
  std::size_t size() const { return size_; }
  bool read(std::size_t offset, std::size_t size, std::uint8_t *dst) const;

private:
  void reset();

  void *addr_ = nullptr;
  std::size_t size_ = 0;
  UniqueFd fd_;
};

}
