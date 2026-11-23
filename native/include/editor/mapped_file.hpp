#pragma once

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

private:
  void reset();

  void *addr_ = nullptr;
  std::size_t size_ = 0;
};

}
