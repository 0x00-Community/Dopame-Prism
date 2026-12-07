#include "editor/document/kernel/document_table.hpp"

#include "editor/base/status.hpp"

#include <algorithm>

namespace editor {

const Document *DocumentTable::get(const std::string &id) const {
  auto it = docs_.find(id);
  return it == docs_.end() ? nullptr : it->second.get();
}

Document &DocumentTable::find(const std::string &id) {
  auto it = docs_.find(id);
  if (it == docs_.end()) {
    fail(StatusCode::NotFound, "document " + id + " not found");
  }
  return *it->second;
}

const Layer &DocumentTable::find_layer(const Document &doc, const std::string &layer_id) const {
  int idx = editor::find_layer(doc.state, layer_id);
  if (idx < 0) {
    fail(StatusCode::NotFound, "layer " + layer_id + " not found");
  }
  return doc.state.layers[static_cast<std::size_t>(idx)];
}

Document &DocumentTable::install(std::unique_ptr<Document> doc) {
  Document &ref = *doc;
  const std::string id = doc->id;
  docs_[id] = std::move(doc);
  return ref;
}

DocumentTable::Slot DocumentTable::stage(const std::string &id) const {
  std::map<std::string, std::unique_ptr<Document>> one;
  one.emplace(id, nullptr);
  return one.extract(one.begin());
}

Document &DocumentTable::install(Slot &&slot, std::unique_ptr<Document> doc) noexcept {
  Document &ref = *doc;
  auto at = docs_.find(slot.key());
  if (at != docs_.end()) {
    at->second = std::move(doc);
    return ref;
  }
  slot.mapped() = std::move(doc);
  (void)docs_.insert(std::move(slot));
  return ref;
}

void DocumentTable::raise_number(std::uint64_t at_least) { next_document_ = std::max(next_document_, at_least); }

void DocumentTable::raise_layer_counter(std::uint64_t at_least) { next_layer_ = std::max(next_layer_, at_least); }

}
