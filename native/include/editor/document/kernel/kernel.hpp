#pragma once

#include "editor/assets/codecs/raw_codec.hpp"
#include "editor/assets/store/asset_store.hpp"
#include "editor/base/name_table.hpp"
#include "editor/base/parsed.hpp"
#include "editor/document/document.hpp"
#include "editor/document/kernel/document_table.hpp"
#include "editor/document/kernel/exporters.hpp"
#include "editor/document/kernel/history.hpp"
#include "editor/document/kernel/persistence.hpp"
#include "editor/document/kernel/readers.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/text/text_layout.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace editor {

class Interrupt;
class ThreadPool;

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
  // The document number, taken before the job runs so that a keyed open can fence its result id first.
  std::uint64_t number = 0;
  Parsed<std::string> name;
  Parsed<ProfilePolicy> policy;
  Parsed<std::optional<RawLayout>> raw;
};

struct StagedOpen {
  std::unique_ptr<Document> doc;
  std::optional<Json> import_report;
  Json profile_report;
  std::string kind;
  RequestStamp request{};
  // Allocated before the first record is written, so installing after it cannot fail.
  StagedReceipt receipt{};
  DocumentTable::Slot slot{};
  std::int64_t time_ms = 0;
};

// The lease an asset reference names: `asset_id`, or the content address `asset_sha256` + `asset_size`.
std::string asset_lease(AssetStore &assets, const Json &args);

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
  Json receipt;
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
  Json receipt;
  std::string journal;
  RequestStamp request;
  StagedReceipt staged;
  std::int64_t time_ms = 0;
};

class Kernel {
public:
  Kernel(ThreadPool &pool, Journal &journal, AssetStore &assets);

  const Document &create_document(const NewDocument &spec);
  const Document &duplicate_document(const Document &source, std::uint64_t number, const std::string &name);
  StagedOpen stage_open_png(const std::vector<std::uint8_t> &binary, const OpenOptions &options);
  StagedOpen stage_open_asset(const std::string &asset_id, const OpenOptions &options);
  // On the main thread before the open job: the result id, its table slot and receipt, and a keyed request's
  // reservation. Returns the document number for OpenOptions.
  std::uint64_t prepare_open(StagedOpen &staged);
  void journal_open(StagedOpen &staged);
  const Document &adopt(StagedOpen &staged) noexcept;
  AssetProfile asset_profile(const std::string &asset_id);
  void close_document(const std::string &id);
  std::vector<std::string> validate(Document &doc, const TxRequest &tx, const std::vector<std::uint8_t> &binary);
  CommitJob begin_commit(Document &doc, const TxRequest &tx, const std::vector<std::uint8_t> &binary);
  void run_commit(CommitJob &job, Interrupt *interrupt);
  CommitReceipt finish_commit(CommitJob &job);
  StepReceipt undo(Document &doc, std::int64_t expected_revision);
  StepReceipt redo(Document &doc, std::int64_t expected_revision);
  StepReceipt drop_preview(Document &doc, const std::string &transaction_id, const Parsed<std::int64_t> &expected);
  bool keep_preview(Document &doc, const Parsed<std::string> &transaction_id);
  HistoryPurge purge_history(Document &doc);

  DocumentTable &documents() { return documents_; }
  Persistence &persistence() { return persistence_; }
  History &history() { return history_; }
  const DocumentTable &documents() const { return documents_; }
  ThreadPool &pool() { return pool_; }
  AssetStore &assets() { return assets_; }
  TextEngine &typeset() { return typeset_; }
  Readers &readers() { return readers_; }
  Exporters &exporters() { return exporters_; }
  void set_memory(std::uint64_t physical, std::uint64_t (*footprint)()) {
    memory_.physical = physical;
    memory_.footprint = footprint;
  }
  std::uint64_t process_budget() const;
  const RequestStamp &request() const { return request_; }

  class RequestScope {
  public:
    RequestScope(Kernel &kernel, RequestStamp stamp) : kernel_(kernel), saved_(std::move(kernel.request_)) {
      kernel_.request_ = std::move(stamp);
    }
    ~RequestScope() { kernel_.request_ = std::move(saved_); }
    RequestScope(const RequestScope &) = delete;
    RequestScope &operator=(const RequestScope &) = delete;

  private:
    Kernel &kernel_;
    RequestStamp saved_;
  };

private:
  Document &install_document(std::unique_ptr<Document> doc, const std::string &kind);
  void check_revision(const Document &doc, const TxHeader &header) const;
  StepReceipt step_history(Document &doc, std::int64_t expected, bool forward);
  void admit(std::uint64_t estimate, bool partial, const std::string &what) const;
  void admit_places(const Json &ops, const std::vector<BinarySlice> &binaries) const;
  std::vector<BinarySlice> binaries_for(const Json &ops, const std::vector<std::uint8_t> &binary, MappedFile &mapped);
  std::unique_ptr<Document> new_document(const OpenOptions &options, int width, int height);
  StagedOpen open_flat(const OpenOptions &options, const std::uint8_t *data, std::size_t size, int width, int height,
                       const char *kind);
  StagedOpen open_raw(const OpenOptions &options, const std::uint8_t *data, std::size_t size, const RawLayout &layout);

  ThreadPool &pool_;
  AssetStore &assets_;
  DocumentTable documents_;
  MemoryProbe memory_;
  History history_;
  Persistence persistence_;
  TextEngine typeset_;
  Readers readers_;
  Exporters exporters_;
  RequestStamp request_;
};

}
