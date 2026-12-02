#pragma once

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/operators/style/smart_object.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class TextEngine;
class ThreadPool;

struct PsdLinkedFile {
  std::string kind;
  std::string id;
  std::string name;
  std::string type;
  const std::vector<std::uint8_t> *block = nullptr;
  std::size_t entry = 0;
  std::size_t entry_size = 0;
  std::size_t data = 0;
  std::size_t data_size = 0;
};

bool psd_linked_key(const std::string &key);
std::vector<PsdLinkedFile> psd_linked_files(const std::vector<std::uint8_t> &block);
std::vector<std::uint8_t> psd_linked_entry(const SmartFile &file);
void append_linked_entry(std::vector<std::uint8_t> &block, const std::uint8_t *entry, std::size_t size);
std::string psd_smart_id(const std::string &key, const std::vector<std::uint8_t> &data);

struct PsdSmartImport {
  bool found = false;
  SmartPtr smart;
  std::string why;
};

using PsdSmartCache = std::map<std::string, SmartPtr>;

PsdSmartImport smart_from_psd(const PsdLayer &l, const std::vector<PsdLinkedFile> &files, PsdSmartCache &cache,
                              ThreadPool &pool, TextEngine &typeset);
std::shared_ptr<const SmartFile> smart_file_for(const SmartObject &smart, const std::string &name, ThreadPool &pool);
std::vector<PsdBlock> smart_to_psd(const SmartObject &smart, const SmartFile &file, const std::string &seed);

}
