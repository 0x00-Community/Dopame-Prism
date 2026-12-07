#include "durable_ledger.hpp"

#include "editor/base/c_handle.hpp"
#include "editor/base/unique_fd.hpp"

#include <cerrno>
#include <climits>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace test_support {

namespace {

std::string slurp(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void spill(const std::string &path, const std::string &bytes) {
  const std::string tmp = path + ".part";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) {
      throw std::runtime_error("ledger: cannot write " + tmp);
    }
  }
  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    throw std::runtime_error("ledger: cannot rename " + tmp);
  }
}

bool fd_path(int fd, std::string &out) {
#if defined(__APPLE__)
  char buf[PATH_MAX];
  if (::fcntl(fd, F_GETPATH, buf) != 0) {
    return false;
  }
  out = buf;
  return true;
#else
  char buf[PATH_MAX];
  const std::string link = "/proc/self/fd/" + std::to_string(fd);
  const ssize_t n = ::readlink(link.c_str(), buf, sizeof buf - 1);
  if (n <= 0) {
    return false;
  }
  out.assign(buf, static_cast<std::size_t>(n));
  return true;
#endif
}

std::string canonical(const std::string &path) {
  char buf[PATH_MAX];
  return ::realpath(path.c_str(), buf) ? std::string(buf) : path;
}

}

DurableLedger::DurableLedger(std::string root, std::string store) : root_(canonical(root)), store_(std::move(store)) {
  struct stat st{};
  if (::stat(root_.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
    throw std::runtime_error("ledger: " + root_ + " is not a directory");
  }
  root_ino_ = static_cast<unsigned long long>(st.st_ino);
  std::vector<std::string> pending{root_};
  while (!pending.empty()) {
    const std::string dir = pending.back();
    pending.pop_back();
    struct stat ds{};
    if (::stat(dir.c_str(), &ds) != 0) {
      continue;
    }
    record_directory(dir, static_cast<unsigned long long>(ds.st_ino));
    const editor::UniqueDir d(::opendir(dir.c_str()));
    while (dirent *e = d ? ::readdir(d.get()) : nullptr) {
      const std::string name = e->d_name;
      if (name == "." || name == "..") {
        continue;
      }
      const std::string path = dir + "/" + name;
      struct stat es{};
      if (::lstat(path.c_str(), &es) != 0) {
        continue;
      }
      if (S_ISDIR(es.st_mode)) {
        pending.push_back(path);
      } else if (S_ISREG(es.st_mode)) {
        record_file(path, static_cast<unsigned long long>(es.st_ino));
      }
    }
  }
  spill(store_ + "/root", std::to_string(root_ino_));
}

void DurableLedger::note(const std::string &line) {
  std::ofstream out(store_ + "/barriers", std::ios::app);
  out << line << '\n';
}

void DurableLedger::record_directory(const std::string &path, unsigned long long ino) {
  std::ostringstream edges;
  const editor::UniqueDir d(::opendir(path.c_str()));
  while (dirent *e = d ? ::readdir(d.get()) : nullptr) {
    const std::string name = e->d_name;
    if (name == "." || name == "..") {
      continue;
    }
    struct stat es{};
    if (::lstat((path + "/" + name).c_str(), &es) != 0 || !(S_ISDIR(es.st_mode) || S_ISREG(es.st_mode))) {
      continue;
    }
    edges << (S_ISDIR(es.st_mode) ? 'd' : 'f') << ' ' << static_cast<unsigned long long>(es.st_ino) << ' ' << name << '\n';
  }
  spill(store_ + "/d-" + std::to_string(ino), edges.str());
}

void DurableLedger::record_file(const std::string &path, unsigned long long ino) {
  editor::UniqueFd in(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
  struct stat st{};
  if (!in || ::fstat(in.get(), &st) != 0 || static_cast<unsigned long long>(st.st_ino) != ino) {
    return;
  }
  std::string bytes;
  char buf[1 << 16];
  for (;;) {
    const ssize_t n = ::read(in.get(), buf, sizeof buf);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      break;
    }
    bytes.append(buf, static_cast<std::size_t>(n));
  }
  spill(store_ + "/f-" + std::to_string(ino), bytes);
}

void DurableLedger::barrier(int fd) {
  struct stat st{};
  std::string path;
  if (::fstat(fd, &st) != 0 || !fd_path(fd, path)) {
    return;
  }
  path = canonical(path);
  if (path.compare(0, root_.size(), root_) != 0 || (path.size() > root_.size() && path[root_.size()] != '/')) {
    return;
  }
  const unsigned long long ino = static_cast<unsigned long long>(st.st_ino);
  if (S_ISDIR(st.st_mode)) {
    record_directory(path, ino);
    note("dir " + path.substr(root_.size()));
  } else if (S_ISREG(st.st_mode)) {
    record_file(path, ino);
    note("file " + path.substr(root_.size()));
  }
}

std::vector<std::string> DurableLedger::barriers() const {
  std::vector<std::string> out;
  std::istringstream in(slurp(store_ + "/barriers"));
  std::string line;
  while (std::getline(in, line)) {
    out.push_back(line);
  }
  return out;
}

void DurableLedger::materialise(const std::string &into) const {
  struct Pending {
    unsigned long long ino;
    std::string path;
    int depth;
  };
  std::vector<Pending> pending{{std::stoull(slurp(store_ + "/root")), into, 0}};
  ::mkdir(into.c_str(), 0700);
  while (!pending.empty()) {
    const Pending at = pending.back();
    pending.pop_back();
    if (at.depth > 16) {
      continue;
    }
    std::istringstream edges(slurp(store_ + "/d-" + std::to_string(at.ino)));
    char kind = 0;
    unsigned long long ino = 0;
    std::string name;
    while (edges >> kind >> ino && std::getline(edges >> std::ws, name)) {
      const std::string path = at.path + "/" + name;
      if (kind == 'd') {
        ::mkdir(path.c_str(), 0700);
        pending.push_back({ino, path, at.depth + 1});
      } else {
        spill(path, slurp(store_ + "/f-" + std::to_string(ino)));
      }
    }
  }
}

}
