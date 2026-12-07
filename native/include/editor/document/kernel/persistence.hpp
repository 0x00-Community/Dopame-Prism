#pragma once

#include "editor/assets/store/journal.hpp"
#include "editor/base/json_types.hpp"
#include "editor/document/document.hpp"
#include "editor/document/kernel/document_table.hpp"
#include "editor/document/kernel/receipts.hpp"
#include "editor/document/kernel/transaction.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <mutex>
#include <set>
#include <string>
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
};

struct JournalHealth {
  std::vector<KeptFile> kept;
  std::vector<std::string> undiscarded;
  std::vector<std::string> remove_failed;
  std::vector<std::string> read_only;
  std::string request_log = "ok";
};

struct Recovery {
  const Document *doc = nullptr;
  std::string journal_id;
  std::uint64_t revision = 0;
  std::size_t records = 0;
  std::uint64_t discarded_bytes = 0;
  std::size_t tiles = 0;
};

struct JournalCompaction {
  DocState snapshot;
  CheckpointPlan plan;
  std::vector<std::string> packs;
  std::vector<std::string> copied;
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
  void journal_document(Document &doc, const std::string &kind, const RequestStamp &request);
  Json step_record(const Document &doc, const char *kind, std::uint64_t revision, const std::string &transaction_id,
                   const DocState &target, const Affected &affected, const Json *transaction,
                   const RequestStamp &request);
  void add_precision_state(Json &record, const std::vector<PrecisionNote> &in_effect) const;
  void note(const Document &doc, const RequestStamp &request, std::uint64_t revision,
            const std::string &transaction_id) noexcept;
  void load_receipts();
  void reject(const RequestStamp &request, const std::string &code) noexcept;
  ReceiptIndex &receipts() { return receipts_; }
  std::string journal_path(const std::string &id) const { return journal_.path_for(id); }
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
  JournalHealth health() const;
  void require_writable(const Document &doc) const { journal_.refuse_broken(doc.id); }
  std::vector<JournalSummary> journals(const DocumentTable &documents);
  void discard(const DocumentTable &documents, const std::string &journal_id,
               const RequestStamp &request = RequestStamp{});
  Recovery recover(DocumentTable &documents, const std::string &journal_id, bool truncate_corrupt = false,
                   const RequestStamp &request = RequestStamp{});

private:
  Json hash_tiles(const std::vector<TileChange> &changes);
  Json selection_record(const DocState &from, const DocState &to);
  Json mask_records(const DocState &from, const DocState &to);
  void maybe_checkpoint(Document &doc);
  void rotate(Document &doc, bool background);
  void finish(Document &doc, JournalCompaction &job);
  std::uint64_t pack_bytes(const Document &doc) const;
  std::string roll_forward(const std::string &id, const std::string &from, const std::string &to);
  void log_request(const ReceiptRecord &record, bool sync, const char *point);
  bool finish_discard(const ReceiptRecord &record);
  void report_kept(const std::set<std::string> &referenced, bool complete);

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
};

}
