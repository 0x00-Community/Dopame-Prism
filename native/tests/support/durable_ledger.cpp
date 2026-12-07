#include "durable_ledger.hpp"

#include "editor/base/c_handle.hpp"
#include "editor/base/unique_fd.hpp"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <map>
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

namespace {

struct Edge {
  char kind = 0;
  unsigned long long ino = 0;
};

using Edges = std::map<std::string, Edge>;

Edges parse_edges(const std::string &text) {
  Edges out;
  std::istringstream edges(text);
  char kind = 0;
  unsigned long long ino = 0;
  std::string name;
  while (edges >> kind >> ino && std::getline(edges >> std::ws, name)) {
    out[name] = Edge{kind, ino};
  }
  return out;
}

// The tree as it is now (what the page cache holds after the process died): every directory's entries by inode,
// and where each inode is.
struct LiveTree {
  std::map<unsigned long long, Edges> dirs;
  std::map<unsigned long long, std::string> paths;

  explicit LiveTree(const std::string &root) {
    struct stat rs{};
    if (::lstat(root.c_str(), &rs) != 0) {
      return;
    }
    std::vector<std::pair<std::string, unsigned long long>> pending{{root, static_cast<unsigned long long>(rs.st_ino)}};
    paths[static_cast<unsigned long long>(rs.st_ino)] = root;
    while (!pending.empty()) {
      const auto at = pending.back();
      pending.pop_back();
      Edges &edges = dirs[at.second];
      const editor::UniqueDir d(::opendir(at.first.c_str()));
      while (dirent *e = d ? ::readdir(d.get()) : nullptr) {
        const std::string name = e->d_name;
        if (name == "." || name == "..") {
          continue;
        }
        const std::string path = at.first + "/" + name;
        struct stat es{};
        if (::lstat(path.c_str(), &es) != 0 || !(S_ISDIR(es.st_mode) || S_ISREG(es.st_mode))) {
          continue;
        }
        const unsigned long long ino = static_cast<unsigned long long>(es.st_ino);
        edges[name] = Edge{S_ISDIR(es.st_mode) ? 'd' : 'f', ino};
        paths[ino] = path;
        if (S_ISDIR(es.st_mode)) {
          pending.emplace_back(path, ino);
        }
      }
    }
  }
};

}

CutPlan CutPlan::keep_all() {
  CutPlan p;
  p.new_name = [](const std::string &) { return true; };
  p.keep_bytes = [](const std::string &, std::size_t unsynced) { return unsynced; };
  return p;
}

CutPlan CutPlan::names_only(std::function<bool(const std::string &)> chosen) {
  CutPlan p;
  p.new_name = std::move(chosen);
  return p;
}

CutPlan CutPlan::prefix(std::function<std::size_t(const std::string &, std::size_t)> kept) {
  CutPlan p;
  p.keep_bytes = std::move(kept);
  return p;
}

void DurableLedger::failed_sync(int fd) {
  if (failed_syncs_ == FailedSync::Persisted) {
    barrier(fd);
  }
}

void DurableLedger::materialise(const std::string &into, const CutPlan &plan) const {
  const LiveTree live(root_);
  auto durable_edges = [&](unsigned long long ino) {
    const std::string path = store_ + "/d-" + std::to_string(ino);
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 ? parse_edges(slurp(path)) : Edges{};
  };
  auto contents = [&](const std::string &relative, unsigned long long ino) {
    const std::string synced_path = store_ + "/f-" + std::to_string(ino);
    struct stat st{};
    const std::string synced = ::stat(synced_path.c_str(), &st) == 0 ? slurp(synced_path) : std::string();
    auto at = live.paths.find(ino);
    if (at == live.paths.end() || !plan.keep_bytes) {
      return synced;
    }
    const std::string now = slurp(at->second);
    if (now.size() <= synced.size() || now.compare(0, synced.size(), synced) != 0) {
      return synced;
    }
    const std::size_t unsynced = now.size() - synced.size();
    return synced + now.substr(synced.size(), std::min(unsynced, plan.keep_bytes(relative, unsynced)));
  };
  struct Pending {
    unsigned long long ino;
    std::string path;
    std::string relative;
    int depth;
  };
  std::vector<Pending> pending{{std::stoull(slurp(store_ + "/root")), into, "", 0}};
  ::mkdir(into.c_str(), 0700);
  while (!pending.empty()) {
    const Pending at = pending.back();
    pending.pop_back();
    if (at.depth > 16) {
      continue;
    }
    const Edges synced = durable_edges(at.ino);
    auto found = live.dirs.find(at.ino);
    const Edges now = found == live.dirs.end() ? Edges{} : found->second;
    Edges chosen;
    std::map<unsigned long long, bool> took_new;
    // Names that exist now: the new entry or the old one, per name.
    for (const auto &kv : now) {
      const std::string relative = at.relative + "/" + kv.first;
      auto old = synced.find(kv.first);
      const bool same = old != synced.end() && old->second.ino == kv.second.ino && old->second.kind == kv.second.kind;
      const bool fresh = same || (plan.new_name && plan.new_name(relative));
      if (fresh) {
        chosen[kv.first] = kv.second;
      } else if (old != synced.end()) {
        chosen[kv.first] = old->second;
      }
      if (!same) {
        took_new[kv.second.ino] = fresh;
      }
    }
    // Names that are gone now: a rename source follows its target, an unlinked name is decided on its own.
    for (const auto &kv : synced) {
      if (now.count(kv.first) != 0) {
        continue;
      }
      auto renamed = took_new.find(kv.second.ino);
      const bool gone = renamed != took_new.end() ? renamed->second
                                                  : (plan.new_name && plan.new_name(at.relative + "/" + kv.first));
      if (!gone) {
        chosen[kv.first] = kv.second;
      }
    }
    for (const auto &kv : chosen) {
      const std::string path = at.path + "/" + kv.first;
      const std::string relative = at.relative + "/" + kv.first;
      if (kv.second.kind == 'd') {
        ::mkdir(path.c_str(), 0700);
        pending.push_back({kv.second.ino, path, relative, at.depth + 1});
      } else {
        spill(path, contents(relative, kv.second.ino));
      }
    }
  }
}

}
