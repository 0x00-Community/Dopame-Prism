#pragma once

#include "editor/assets/psd/psd_codec.hpp"
#include "editor/assets/psd/psd_filter_effects.hpp"
#include "editor/model/smart_object.hpp"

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
  std::shared_ptr<const SmartFile> link;
  std::string why;
  std::vector<std::string> notes;
};

struct PsdSmartContext {
  const std::vector<PsdLinkedFile> &files;
  const std::vector<PsdFilterEffect> &effects;
  int width = 0;
  int height = 0;
};

struct PsdSmartExport {
  std::vector<PsdBlock> blocks;
  std::string placed;
  std::vector<std::uint8_t> effect;
  std::vector<std::string> notes;
};

using PsdSmartCache = std::map<std::string, SmartPtr>;

PsdSmartImport smart_from_psd(const PsdLayer &l, const PsdSmartContext &context, PsdSmartCache &cache,
                              ThreadPool &pool, TextEngine &typeset);
std::shared_ptr<const SmartFile> smart_file_for(const SmartObject &smart, const std::string &name, ThreadPool &pool);
std::string psd_placed_id(const std::vector<std::uint8_t> &sold);
PsdSmartExport smart_to_psd(const SmartObject &smart, const SmartFile &file, const std::string &seed, int width,
                            int height, ThreadPool &pool);

}
