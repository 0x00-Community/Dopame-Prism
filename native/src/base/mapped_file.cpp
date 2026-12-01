#include "editor/base/mapped_file.hpp"

#include "editor/base/status.hpp"
#include "editor/base/unique_fd.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace editor {

namespace {

std::string errno_text() { return std::strerror(errno); }

}

MappedFile::MappedFile(const std::string &path) {
  UniqueFd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
  if (!fd) {
    fail(StatusCode::InternalError, "cannot open asset file: " + errno_text());
  }
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0) {
    fail(StatusCode::InternalError, "cannot stat asset file: " + errno_text());
  }
  const std::size_t size = static_cast<std::size_t>(st.st_size);
  if (size > 0) {
    void *addr = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd.get(), 0);
    if (addr == MAP_FAILED) {
      fail(StatusCode::OutOfBudget, "cannot map asset file: " + errno_text());
    }
    addr_ = addr;
    size_ = size;
    ::madvise(addr_, size_, MADV_SEQUENTIAL);
    fd_ = std::move(fd);
  }
}

bool MappedFile::read(std::size_t offset, std::size_t size, std::uint8_t *dst) const {
  if (!fd_ || offset > size_ || size > size_ - offset) {
    return false;
  }
  while (size > 0) {
    const ssize_t n = ::pread(fd_.get(), dst, size, static_cast<off_t>(offset));
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      return false;
    }
    dst += n;
    offset += static_cast<std::size_t>(n);
    size -= static_cast<std::size_t>(n);
  }
  return true;
}

MappedFile::~MappedFile() { reset(); }

MappedFile::MappedFile(MappedFile &&other) noexcept
    : addr_(other.addr_), size_(other.size_), fd_(std::move(other.fd_)) {
  other.addr_ = nullptr;
  other.size_ = 0;
}

MappedFile &MappedFile::operator=(MappedFile &&other) noexcept {
  if (this != &other) {
    reset();
    addr_ = other.addr_;
    size_ = other.size_;
    fd_ = std::move(other.fd_);
    other.addr_ = nullptr;
    other.size_ = 0;
  }
  return *this;
}

void MappedFile::reset() {
  if (addr_) {
    ::munmap(addr_, size_);
  }
  addr_ = nullptr;
  size_ = 0;
  fd_.reset();
}

}
