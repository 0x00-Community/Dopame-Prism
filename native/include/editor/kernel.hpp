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
#include <unordered_set>
#include <vector>

namespace editor {

class ThreadPool;

struct Reply {
  Json result;
  Blob binary;
};

class Kernel {
public:
  Kernel(ThreadPool &pool, Journal &journal, AssetStore &assets);

  Reply create_document(const Json &payload);
  Reply duplicate_document(const Json &payload);
  Reply open_png(const Json &payload, const std::vector<std::uint8_t> &binary);
  Reply open_asset(const Json &payload);
  Reply asset_profile(const Json &payload);
  Reply snapshot(const Json &payload);
  Reply close_document(const Json &payload);
  Reply export_png(const Json &payload);
  Reply export_asset(const Json &payload);
  Reply layer_read(const Json &payload);
  Reply composite_read(const Json &payload);
  Reply composite_histogram(const Json &payload);
  Reply find_photos(const Json &payload);
  Reply layer_thumbnail(const Json &payload);
  Reply selection_read(const Json &payload);
  Reply mask_read(const Json &payload);
  Reply trace_bitmap(const Json &payload, const std::vector<std::uint8_t> &binary);
  Reply channel_read(const Json &payload);
  Reply validate(const Json &payload, const std::vector<std::uint8_t> &binary);
  Reply commit(const Json &payload, const std::vector<std::uint8_t> &binary);
  Reply undo(const Json &payload);
  Reply redo(const Json &payload);
  Reply drop_preview(const Json &payload);
  Reply keep_preview(const Json &payload);
  Reply history(const Json &payload);
  Reply history_snapshot(const Json &payload);
  Reply history_purge(const Json &payload);
  Reply history_configure(const Json &payload);
  Reply journal_list(const Json &payload);
  Reply journal_discard(const Json &payload);
  Reply recover(const Json &payload);

  const Document *document(const std::string &id) const;
  void set_compaction(std::uint64_t min_bytes, double ratio) {
    compact_min_ = min_bytes;
    compact_ratio_ = ratio;
  }
  ThreadPool &pool() { return pool_; }
  AssetStore &assets() { return assets_; }

private:
  OverflowPtr ghost_overflow(const Layer &layer);
  Document &document_for(const Json &payload);
  Document &install_document(std::unique_ptr<Document> doc, const std::string &kind);
  Json hash_tiles(const std::vector<TileChange> &changes);
  Json selection_record(const DocState &from, const DocState &to);
  Json mask_records(const DocState &from, const DocState &to);
  Json step_record(const Document &doc, const char *kind, std::uint64_t revision, const std::string &transaction_id,
                   const DocState &target, const Affected &affected, const Json *transaction);
  void persist(Document &doc, const DocState &from, const DocState &to, const Affected &affected);
  std::vector<PackBlob> collect_blobs(const DocState &from, const DocState &to, const Affected &affected,
                                      const std::unordered_set<std::string> *skip, std::vector<std::string> &fresh);
  void checkpoint(Document &doc);
  void maybe_checkpoint(Document &doc);
  void checkpoint_quietly(Document &doc);
  Reply step_history(const Json &payload, bool forward);
  std::vector<CompositeLayer> visible_layers(const Document &doc) const;
  std::vector<BinarySlice> binaries_for(const Json &ops, const std::vector<std::uint8_t> &binary, MappedFile &mapped);
  std::unique_ptr<Document> new_document(const std::string &name, int width, int height);
  Reply open_flat(const Json &payload, const std::uint8_t *data, std::size_t size, int width, int height,
                  const char *kind);
  void reserve_journal_ids();

  ThreadPool &pool_;
  Journal &journal_;
  AssetStore &assets_;
  std::map<std::string, std::unique_ptr<Document>> docs_;
  std::uint64_t next_document_id_ = 0;
  std::uint64_t compact_min_ = 64ull << 20;
  std::size_t history_limit_ = 50;
  double compact_ratio_ = 3.0;
  std::uint64_t next_layer_id_ = 0;
  OverflowPtr ghost_source_;
  Raster ghost_;
  OverflowPtr masked_source_;
  MaskPtr masked_grid_;
  OffCanvasPtr<Mask> masked_outside_;
  int masked_value_ = -1;
  OverflowPtr masked_;
  MaskPtr mask_view_source_;
  int mask_view_value_ = -1;
  Raster mask_view_;
};

}
