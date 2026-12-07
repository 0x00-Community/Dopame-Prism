#pragma once

#include <string>
#include <vector>

namespace test_support {

class DurableLedger {
public:
  DurableLedger(std::string root, std::string store);
  DurableLedger(const DurableLedger &) = delete;
  DurableLedger &operator=(const DurableLedger &) = delete;

  void barrier(int fd);
  void materialise(const std::string &into) const;
  std::vector<std::string> barriers() const;

private:
  void record_directory(const std::string &path, unsigned long long ino);
  void record_file(const std::string &path, unsigned long long ino);
  void note(const std::string &line);

  std::string root_;
  std::string store_;
  unsigned long long root_ino_ = 0;
};

void install_ledger(DurableLedger *ledger);

}
