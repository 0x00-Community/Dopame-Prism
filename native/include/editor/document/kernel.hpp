#pragma once

#include "editor/assets/asset_store.hpp"
#include "editor/assets/journal.hpp"
#include "editor/base/blob.hpp"
#include "editor/base/memory.hpp"
#include "editor/base/name_table.hpp"
#include "editor/base/parsed.hpp"
#include "editor/base/proof_lut.hpp"
#include "editor/document/document.hpp"
#include "editor/document/read_cache.hpp"
#include "editor/document/transaction.hpp"
#include "editor/operators/find_photos.hpp"
#include "editor/operators/raster_ops.hpp"
#include "editor/text/text_layout.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace editor {

class Interrupt;
class ThreadPool;

struct Reply {
  Json result;
  Blob binary;
};

Reply text_layout_reply(TextEngine &typeset, const Json &payload);

enum class ProfilePolicy : std::uint8_t { Keep, Convert, Discard };

inline constexpr NameEntry<ProfilePolicy> kProfilePolicies[] = {
    {"keep", ProfilePolicy::Keep}, {"convert", ProfilePolicy::Convert}, {"discard", ProfilePolicy::Discard}};

struct NewDocument {
  std::uint64_t number = 0;
  std::string name;
  int width = 0;
  int height = 0;
  std::string profile;
  Rgba8 background{{255, 255, 255, 255}};
};

struct OpenOptions {
  Parsed<std::string> name;
  Parsed<ProfilePolicy> policy;
};

struct StagedOpen {
  std::unique_ptr<Document> doc;
  std::optional<Json> import_report;
  Json profile_report;
  std::string kind;
};

enum class ThumbnailChannel : std::uint8_t { Pixels, Mask };

struct FoundPhotos {
  std::vector<FoundPhoto> photos;
  int step = 1;
};

enum class ExportFormat : std::uint8_t { Png, Jpeg, Gif, Tiff, Bmp, Psd };

struct ExportPlan {
  DocState solo_state;
  std::vector<CompositeLayer> layers;
  IRect area;
};

struct ExportOptions {
  ExportFormat format = ExportFormat::Png;
  int quality = 90;
  int width = 0;
  int height = 0;
  std::optional<Rgba8> matte;
  std::string name;
  bool convert_srgb = false;
  bool embed_profile = true;
  Parsed<bool> dither;
  Parsed<std::int64_t> colors;
};

struct ExportResult {
  AssetInfo info;
  std::optional<std::string> profile;
  std::optional<Json> report;
};

struct JournalSummary {
  std::string journal_id;
  std::string name;
  std::uint64_t revision = 0;
  int width = 0;
  int height = 0;
  std::int64_t time_ms = 0;
  std::size_t records = 0;
  std::size_t bytes = 0;
  bool recoverable = false;
};

struct Recovery {
  const Document *doc = nullptr;
  std::string journal_id;
  std::uint64_t revision = 0;
  std::size_t records = 0;
  std::uint64_t discarded_bytes = 0;
  std::size_t tiles = 0;
};

enum class ProofDisplay : std::uint8_t { Srgb, DisplayP3 };

struct ProofResult {
  ProofLut lut;
  std::string name;
  bool reused = false;
};

struct AssetProfile {
  bool embedded = false;
  bool supported = false;
  std::string reason;
  std::string name;
  std::string hash;
  bool srgb = false;
};

struct TxRequest {
  const Json *body = nullptr;
  TxHeader header;
  Parsed<int> channel;
  Parsed<bool> preview;
};

struct CommitReceipt {
  std::string transaction_id;
  bool amended = false;
  std::size_t trimmed = 0;
  std::uint64_t revision = 0;
  std::string journal_id;
};

struct StepReceipt {
  std::string transaction_id;
  std::uint64_t revision = 0;
  std::string journal_id;
  Affected affected;
};

struct HistoryMemory {
  std::uint64_t history_bytes = 0;
  std::uint64_t budget_bytes = 0;
  const char *budget_from = "";
  std::uint64_t snapshot_bytes = 0;
  std::uint64_t document_bytes = 0;
  std::uint64_t physical_bytes = 0;
};

struct HistorySettings {
  std::optional<std::size_t> limit;
  std::optional<std::uint64_t> budget;
  std::optional<HistorySource> source;
};

struct HistoryLimits {
  std::size_t limit = 0;
  std::uint64_t budget_bytes = 0;
  std::uint64_t automatic_budget_bytes = 0;
};

struct HistoryPurge {
  std::size_t purged = 0;
  std::uint64_t freed_bytes = 0;
};

struct CommitJob {
  Document *doc = nullptr;
  const Json *tx = nullptr;
  TxHeader header;
  MappedFile mapped;
  std::vector<BinarySlice> binaries;
  int channel = -1;
  bool preview = false;
  bool amend = false;
  bool park = false;
  std::string preview_tx;
  std::vector<HistoryEntry> parked;
  std::uint64_t next_layer_id = 0;
  TxOutcome outcome;
  Affected affected;
  HistoryEntry entry;
  std::uint64_t clock = 0;
  std::uint64_t revision = 0;
  std::vector<std::string> fresh;
};

class Kernel {
public:
  Kernel(ThreadPool &pool, Journal &journal, AssetStore &assets);

  Document &find_document(const std::string &id);
  std::uint64_t reserve_document_number();
  const Document &create_document(const NewDocument &spec);
  const Document &duplicate_document(const Document &source, std::uint64_t number, const std::string &name);
  StagedOpen stage_open_png(const std::vector<std::uint8_t> &binary, const OpenOptions &options);
  StagedOpen stage_open_asset(const std::string &asset_id, const OpenOptions &options);
  void journal_document(Document &doc, const std::string &kind);
  const Document &adopt(StagedOpen &staged);
  AssetProfile asset_profile(const std::string &asset_id);
  void close_document(const std::string &id);
  ByteBuffer export_png(const Document &doc);
  void plan_export(const Document &doc, const std::string &solo, bool trim, ExportPlan &plan);
  ExportResult export_asset(const Document &doc, const ExportPlan &plan, const ExportOptions &options);
  const Layer &find_layer(const Document &doc, const std::string &layer_id) const;
  const Raster *mask_gray(const Document &doc, const LayerMask &mask);
  const Raster *fitted_outside(const Document &doc, const Layer &layer);
  OverflowPtr outside(const Layer &layer);
  Raster outside_ghost(const Document &doc, const Overflow &outside, const IRect &rect, int level, int dx, int dy);
  Blob composite(const Document &doc, const IRect &rect, int level);
  void composite_to_srgb(const Document &doc, const IRect &rect, Blob &pixels);
  Blob edges(const Document &doc, const IRect &rect);
  std::array<std::uint32_t, 1024> histogram(const Document &doc);
  FoundPhotos find_photos(const Document &doc, int threshold);
  std::vector<std::uint8_t> thumbnail(const Layer &layer, ThumbnailChannel channel, int max, int &width, int &height);
  Json trace_alpha(const std::uint8_t *rgba, int width, int height, double tolerance);
  ProofResult proof_lut(const Document &doc, ProofSettings settings, ProofDisplay display, int size,
                        const std::string &profile_path);
  std::vector<std::string> validate(Document &doc, const TxRequest &tx, const std::vector<std::uint8_t> &binary);
  CommitJob begin_commit(Document &doc, const TxRequest &tx, const std::vector<std::uint8_t> &binary);
  void run_commit(CommitJob &job, Interrupt *interrupt);
  CommitReceipt finish_commit(CommitJob &job);
  StepReceipt undo(Document &doc, std::int64_t expected_revision);
  StepReceipt redo(Document &doc, std::int64_t expected_revision);
  StepReceipt drop_preview(Document &doc, const std::string &transaction_id, const Parsed<std::int64_t> &expected);
  bool keep_preview(Document &doc, const Parsed<std::string> &transaction_id);
  HistoryMemory history_memory(const Document &doc) const;
  void take_snapshot(Document &doc, const Parsed<std::string> &name);
  HistoryPurge purge_history(Document &doc);
  HistoryLimits configure_history(Document *target, const HistorySettings &settings);
  std::vector<JournalSummary> journals();
  void discard_journal(const std::string &journal_id);
  Recovery recover(const std::string &journal_id);

  const Document *document(const std::string &id) const;
  void set_compaction(std::uint64_t min_bytes, double ratio) {
    compact_min_ = min_bytes;
    compact_ratio_ = ratio;
  }
  ThreadPool &pool() { return pool_; }
  AssetStore &assets() { return assets_; }
  TextEngine &typeset() { return typeset_; }
  void set_memory(std::uint64_t physical, std::uint64_t (*footprint)()) {
    physical_ = physical;
    footprint_ = footprint;
  }
  std::uint64_t history_budget(const Document &doc) const;
  std::uint64_t process_budget() const;

private:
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
  void check_revision(const Document &doc, const TxHeader &header) const;
  StepReceipt step_history(Document &doc, std::int64_t expected, bool forward);
  std::size_t trim_history(Document &doc, std::size_t cap_max, std::size_t byte_max);
  std::size_t keep_source(Document &doc, std::size_t drop);
  void admit(std::uint64_t estimate, bool partial, const std::string &what) const;
  void admit_places(const Json &ops, const std::vector<BinarySlice> &binaries) const;
  std::vector<CompositeLayer> visible_layers(const Document &doc) const;
  std::vector<BinarySlice> binaries_for(const Json &ops, const std::vector<std::uint8_t> &binary, MappedFile &mapped);
  std::unique_ptr<Document> new_document(const std::string &name, int width, int height);
  StagedOpen open_flat(const OpenOptions &options, const std::uint8_t *data, std::size_t size, int width, int height,
                       const char *kind);
  void reserve_journal_ids();

  ThreadPool &pool_;
  Journal &journal_;
  AssetStore &assets_;
  std::map<std::string, std::unique_ptr<Document>> docs_;
  std::uint64_t next_document_id_ = 0;
  std::uint64_t compact_min_ = 64ull << 20;
  std::size_t history_limit_ = 50;
  std::uint64_t history_budget_ = 0;
  std::uint64_t physical_ = physical_memory();
  std::uint64_t (*footprint_)() = process_footprint;
  double compact_ratio_ = 3.0;
  std::uint64_t next_layer_id_ = 0;
  ReadCache read_cache_;
  TextEngine typeset_;
};

}
