#pragma once

#include "editor/asset_store.hpp"
#include "editor/blob.hpp"
#include "editor/document.hpp"
#include "editor/journal.hpp"
#include "editor/raster_ops.hpp"
#include "editor/transaction.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

constexpr std::size_t kMaxJsonBytes = std::size_t{16} << 20;
constexpr std::size_t kMaxBinBytes = std::size_t{256} << 20;

struct Reply {
  Json result;
  Blob binary;
};

class Kernel {
public:
  Kernel(ThreadPool &pool, Journal &journal, AssetStore &assets);

  Reply create_document(const Json &payload);
  Reply open_png(const Json &payload, const std::vector<std::uint8_t> &binary);
  Reply open_asset(const Json &payload);
  Reply snapshot(const Json &payload);
  Reply close_document(const Json &payload);
  Reply export_png(const Json &payload);
  Reply export_asset(const Json &payload);
  Reply layer_read(const Json &payload);
  Reply composite_read(const Json &payload);
  Reply layer_thumbnail(const Json &payload);
  Reply selection_read(const Json &payload);
  Reply mask_read(const Json &payload);
  Reply validate(const Json &payload, const std::vector<std::uint8_t> &binary);
  Reply commit(const Json &payload, const std::vector<std::uint8_t> &binary);
  Reply undo(const Json &payload);
  Reply redo(const Json &payload);
  Reply history(const Json &payload);
  Reply journal_list(const Json &payload);
  Reply journal_discard(const Json &payload);
  Reply recover(const Json &payload);

  const Document *document(const std::string &id) const;
  ThreadPool &pool() { return pool_; }
  AssetStore &assets() { return assets_; }

private:
  Document &document_for(const Json &payload);
  Document &install_document(std::unique_ptr<Document> doc, const std::string &kind);
  Json hash_tiles(const std::vector<TileChange> &changes);
  Json selection_record(const DocState &from, const DocState &to);
  Json mask_records(const DocState &from, const DocState &to);
  void persist(Document &doc, const DocState &from, const DocState &to, const Affected &affected);
  static Json nodes_json(const DocState &state);
  Reply step_history(const Json &payload, bool forward);
  std::vector<CompositeLayer> visible_layers(const Document &doc) const;
  std::vector<BinarySlice> binaries_for(const Json &ops, const std::vector<std::uint8_t> &binary, MappedFile &mapped);
  std::unique_ptr<Document> new_document(const std::string &name, int width, int height);
  void reserve_journal_ids();

  ThreadPool &pool_;
  Journal &journal_;
  AssetStore &assets_;
  std::map<std::string, std::unique_ptr<Document>> docs_;
  std::uint64_t next_document_id_ = 0;
  std::uint64_t next_layer_id_ = 0;
};

}
