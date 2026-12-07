#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace test_support {

// What a power cut leaves of the writes that no barrier covered (docs/native.md §6.114, §6.121). Every name and
// byte a barrier covered survives. Beyond that:
// - a directory entry added, removed or replaced since its directory's last barrier comes out as it was at that
//   barrier (old) or as it is now (new), chosen per name by `new_name`; a rename inside one directory takes one
//   side as a whole, never both names and never neither;
// - a file that only grew since its last barrier keeps a prefix of the unsynced bytes, `keep_bytes` long (cut to
//   what was written); a file rewritten or cut short keeps its synced bytes.
// The default plan is the strictest: no unsynced name and no unsynced byte.
struct CutPlan {
  std::function<bool(const std::string &relative)> new_name;
  std::function<std::size_t(const std::string &relative, std::size_t unsynced)> keep_bytes;

  static CutPlan drop_all() { return CutPlan{}; }
  static CutPlan keep_all();
  static CutPlan names_only(std::function<bool(const std::string &)> chosen);
  static CutPlan prefix(std::function<std::size_t(const std::string &, std::size_t)> kept);
};

// Whether a sync that a fault point made fail still reached the disk. An fsync that reports EIO may have written
// the data or not, so a test runs both.
enum class FailedSync { Lost, Persisted };

class DurableLedger {
public:
  DurableLedger(std::string root, std::string store);
  DurableLedger(const DurableLedger &) = delete;
  DurableLedger &operator=(const DurableLedger &) = delete;

  void barrier(int fd);
  void failed_sync(int fd);
  void set_failed_syncs(FailedSync mode) { failed_syncs_ = mode; }
  void materialise(const std::string &into, const CutPlan &plan = CutPlan{}) const;
  std::vector<std::string> barriers() const;

private:
  void record_directory(const std::string &path, unsigned long long ino);
  void record_file(const std::string &path, unsigned long long ino);
  void note(const std::string &line);

  std::string root_;
  std::string store_;
  unsigned long long root_ino_ = 0;
  FailedSync failed_syncs_ = FailedSync::Lost;
};

void install_ledger(DurableLedger *ledger);

}
