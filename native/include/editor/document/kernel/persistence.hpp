#pragma once

#include "editor/assets/store/journal.hpp"
#include "editor/base/json_types.hpp"
#include "editor/document/document.hpp"
#include "editor/document/kernel/document_table.hpp"
#include "editor/document/kernel/journal_layout.hpp"
#include "editor/document/kernel/receipts.hpp"
#include "editor/document/kernel/transaction.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace editor {

class ThreadPool;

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
  std::string damaged_file;
  std::uint64_t damaged_at = 0;
  std::uint64_t damaged_revision = 0;
  std::vector<std::string> unplaced;
  std::string damaged_reason;
  bool adopted = false;
};

struct JournalHealth {
  std::vector<KeptFile> kept;
  std::vector<std::string> undiscarded;
  std::vector<std::string> remove_failed;
  std::vector<std::string> read_only;
  std::vector<std::string> adopted;
  std::vector<std::string> unreadable;
  std::string request_log = "ok";
  // Set when the journal folder itself cannot be read: nothing was indexed and no journal is written until it can.
  std::string directory;
};

struct JournalCleanup {
  std::vector<KeptFile> removed;
  std::vector<std::string> refused;
  std::vector<std::string> failed;
};

struct Recovery {
  const Document *doc = nullptr;
  std::string journal_id;
  std::uint64_t revision = 0;
  std::size_t records = 0;
  std::uint64_t discarded_bytes = 0;
  std::size_t tiles = 0;
  bool attached = false;
  bool damaged = false;
};

struct JournalCatalogEntry {
  std::string journal;
  std::vector<std::string> ids;
};

using JournalGenerations = std::vector<std::pair<std::uint64_t, std::string>>;
using JournalLayouts = std::map<std::string, JournalGenerations>;

struct JournalCompaction {
  DocState snapshot;
  CheckpointPlan plan;
  Manifest layout;
  std::vector<std::string> copied;
  std::atomic<bool> published{false};
  std::future<void> done;
};

struct DeviceFlush {
  DeviceFlush() = default;
  DeviceFlush(const DeviceFlush &) = delete;
  DeviceFlush &operator=(const DeviceFlush &) = delete;
  ~DeviceFlush();

  std::mutex mutex;
  std::condition_variable wake;
  std::string path;
  std::chrono::steady_clock::time_point due;
  std::uint64_t requested = 0;
  std::uint64_t flushed = 0;
  std::uint64_t calls = 0;
  std::uint64_t nanos = 0;
  bool running = false;
  bool stop = false;
  std::future<void> done;
};

// The permanent stamp of a keyed request whose effect no revision guards (create, open, duplicate, recover,
// discard). It outlives the receipt window, close and discard, so the same key never runs such a request twice.
enum class StampState : std::uint8_t { Reserved, Committed, Rejected, Absent, Uncertain };

struct KeyStamp {
  std::string key;
  std::string method;
  std::string digest;
  std::string scope;
  std::string journal;
  std::string result;
  std::string error;
  std::uint64_t revision = 0;
  std::int64_t time_ms = 0;
  StampState state = StampState::Reserved;
  // Read from a line that failed its checksum: only the key is trusted, and any request with it is uncertain.
  bool salvaged = false;
};

struct DiscardResult {
  bool removed = false;
};

struct DeviceFlushStats {
  std::uint64_t requested = 0;
  std::uint64_t flushed = 0;
  std::uint64_t calls = 0;
  std::uint64_t nanos = 0;
};

class Persistence {
public:
  Persistence(ThreadPool &pool, Journal &journal) : pool_(pool), journal_(journal) {}

  void set_compaction(std::uint64_t min_bytes, double ratio, double keep = 0.5) {
    compact_min_ = min_bytes;
    compact_ratio_ = ratio;
    keep_ = keep;
  }
  std::int64_t journal_document(Document &doc, const std::string &kind, const RequestStamp &request);
  Json step_record(const Document &doc, const char *kind, std::uint64_t revision, const std::string &transaction_id,
                   const DocState &target, const Affected &affected, const Json *transaction,
                   const RequestStamp &request);
  void add_precision_state(Json &record, const std::vector<PrecisionNote> &in_effect) const;
  StagedReceipt stage_receipt(const std::string &document_id, const RequestStamp &request,
                              const std::string &transaction_id);
  void publish_receipt(StagedReceipt &staged, std::uint64_t revision, std::int64_t time_ms) noexcept;
  void reserve(RequestStamp &request, const std::string &result);
  const KeyStamp *stamp(const std::string &key) const;
  void settle_stamp(const std::string &key, StampState state, const std::string &error) noexcept;
  std::size_t stamps() const { return stamps_.size(); }
  void load_receipts();
  void reject(const RequestStamp &request, const std::string &code) noexcept;
  ReceiptIndex &receipts() { return receipts_; }
  const ReceiptIndex &receipts() const { return receipts_; }
  void persist(Document &doc, const DocState &from, const DocState &to, const Affected &affected);
  void remember(Document &doc, std::vector<std::string> &fresh);
  std::vector<PackBlob> collect_blobs(const DocState &from, const DocState &to, const Affected &affected,
                                      const std::unordered_set<std::string> *skip, std::vector<std::string> &fresh);
  void write(const Document &doc, const std::vector<PackBlob> &blobs, const Json &record);
  void append(const Document &doc, const Json &record);
  void remove(Document &doc);
  void checkpoint(Document &doc);
  void checkpoint_quietly(Document &doc);
  void settle(Document &doc);
  void request_device_flush(Document &doc);
  void set_device_flush(bool on, std::chrono::milliseconds idle = std::chrono::milliseconds(1000)) {
    device_flush_ = on;
    flush_idle_ = idle;
  }
  DeviceFlushStats device_flushes(const Document &doc) const;

  void reserve_ids(DocumentTable &documents);
  JournalHealth health(DocumentTable &documents);
  void require_writable(const Document &doc) const { journal_.refuse_broken(doc.id); }
  std::vector<JournalSummary> journals(const DocumentTable &documents);
  // Whether `journal_id` was discarded but some of its files are still there (a retry removes them).
  bool retiring(const std::string &journal_id) const;
  DiscardResult discard(const DocumentTable &documents, const std::string &journal_id,
                        const RequestStamp &request = RequestStamp{});
  Recovery recover(DocumentTable &documents, const std::string &journal_id, bool truncate_corrupt = false,
                   const RequestStamp &request = RequestStamp{});
  JournalCleanup cleanup(DocumentTable &documents, const std::vector<std::string> &names);
  std::string resolve(const std::string &journal_id) const;
  // Records in the request log that a keyed recover attached to the already recovered document `target`.
  void stamp_attach(const RequestStamp &request, const std::string &journal, const std::string &target,
                    std::uint64_t revision) noexcept;
  // Whether a key without any record may still have been used: the folder could not be read, or the request log
  // has damaged lines whose keys could not be read. request.status then never answers "unknown".
  bool absence_unproven() const { return absence_unproven_; }
  bool journaled(const std::string &journal_id) const { return catalog_.count(journal_id) != 0; }

private:
  Json hash_tiles(const std::vector<TileChange> &changes);
  Json selection_record(const DocState &from, const DocState &to);
  Json mask_records(const DocState &from, const DocState &to);
  void maybe_checkpoint(Document &doc);
  void rotate(Document &doc, bool background);
  void finish(Document &doc, JournalCompaction &job);
  const std::string &tail_pack(const Document &doc) const;
  void drop_tail(Document &doc);
  void abandon(Document &doc, bool published);
  void forget_older_layouts(const Manifest &now) const;
  void ensure_epoch();
  std::uint64_t pack_bytes(const Document &doc) const;
  void log_request(const ReceiptRecord &record, bool sync, const char *point);
  KeyStamp &stamp_slot(const RequestStamp &request, const std::string &journal, const std::string &result);
  std::vector<std::string> committed_stamps(const std::string &journal) const;
  void read_requests(std::vector<std::string> &lines);
  void read_damaged_requests(const char *text, std::size_t size);
  void load_from_disk();
  void refuse_unreadable(const std::string &why);
  void migrate(JournalLayouts &layouts, const std::set<std::string> &retiring);
  void collect(const std::string &journal, const JournalGenerations &generations, const Manifest &latest,
               bool quiet) const;
  bool latest(const JournalGenerations &generations, Manifest &out, std::string &why) const;
  JournalLayouts layouts() const;
  JournalGenerations generations(const std::string &journal) const;
  Manifest layout_of(const Document &doc, std::uint64_t generation) const;
  void publish(const Manifest &m) const;
  void open_tail(Document &doc, std::uint64_t base_revision);
  void retire(const std::string &journal, const std::vector<std::string> &ids, const std::vector<std::string> &files,
              const char *reason, const ReceiptRecord *receipt, const std::vector<std::string> &keep = {});
  std::vector<std::string> remove_journal(const std::string &journal, const std::vector<std::string> &also,
                                          const std::vector<std::string> &keep = {});
  std::vector<KeptFile> kept_files(DocumentTable &documents) const;
  Recovery open_journal(DocumentTable &documents, const std::string &journal, const std::string &asked,
                        const std::string &target, bool truncate_corrupt, const RequestStamp &request);
  void note_id(const std::string &id);

  ThreadPool &pool_;
  Journal &journal_;
  std::uint64_t compact_min_ = 64ull << 20;
  double compact_ratio_ = 3.0;
  double keep_ = 0.5;
  bool device_flush_ = true;
  std::chrono::milliseconds flush_idle_{1000};
  ReceiptIndex receipts_;
  JournalHealth health_;
  std::uint64_t logged_high_ = 0;
  std::map<std::string, JournalCatalogEntry> catalog_;
  std::set<std::string> retiring_;
  // Fenced journals whose retirement may or may not be on disk (the write failed and could not be rolled back):
  // their files stay until a restart reads the log, since only a retirement known to be on disk allows removal.
  std::set<std::string> unproven_;
  std::unordered_map<std::string, KeyStamp> stamps_;
  // Keys named by request-log lines that failed their checksum: such a line may be a reservation, so the key is
  // uncertain, never absent.
  std::map<std::string, std::string> doubtful_;
  bool absence_unproven_ = false;
  bool epoch_ = false;
};

}
