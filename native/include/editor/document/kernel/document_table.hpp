#pragma once

#include "editor/document/document.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>

namespace editor {

class DocumentTable {
public:
  // A table entry allocated before a document's first record is written, so that installing the document once the
  // record is on disk cannot fail.
  using Slot = std::map<std::string, std::unique_ptr<Document>>::node_type;

  const Document *get(const std::string &id) const;
  Document &find(const std::string &id);
  const Layer &find_layer(const Document &doc, const std::string &layer_id) const;
  bool contains(const std::string &id) const { return docs_.count(id) != 0; }
  Document &install(std::unique_ptr<Document> doc);
  Slot stage(const std::string &id) const;
  Document &install(Slot &&slot, std::unique_ptr<Document> doc) noexcept;
  void erase(const std::string &id) { docs_.erase(id); }

  std::uint64_t reserve_number() { return ++next_document_; }
  std::uint64_t issued() const { return next_document_; }
  void raise_number(std::uint64_t at_least);
  std::string next_layer_id() { return "L" + std::to_string(++next_layer_); }
  std::uint64_t &layer_counter() { return next_layer_; }
  void raise_layer_counter(std::uint64_t at_least);

  template <typename Fn> void for_each(Fn &&fn) {
    for (auto &kv : docs_) {
      fn(*kv.second);
    }
  }

private:
  std::map<std::string, std::unique_ptr<Document>> docs_;
  std::uint64_t next_document_ = 0;
  std::uint64_t next_layer_ = 0;
};

}
