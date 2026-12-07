#include "editor/document/kernel/persistence.hpp"

#include "editor/assets/store/journal.hpp"
#include "editor/assets/store/wal_frame.hpp"
#include "journal_replay.hpp"
#include "kernel_internal.hpp"
#include "editor/base/mapped_file.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/tile_grid.hpp"
#include "editor/document/args/adjust_args.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/args/blend_if_args.hpp"
#include "editor/document/args/fill_layer_args.hpp"
#include "editor/document/args/filter_args.hpp"
#include "editor/document/args/shape_args.hpp"
#include "editor/document/args/style_args.hpp"
#include "editor/document/smart_filter.hpp"
#include "editor/operators/composite/blend.hpp"
#include "editor/operators/filter/palette.hpp"
#include "editor/operators/selection/layer_mask.hpp"
#include "editor/operators/selection/selection.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <deque>
#include <limits>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <vector>
#include <sys/stat.h>

namespace editor {

using namespace kernel_internal;
using namespace journal_replay;

namespace {

std::uint64_t leading_id(const std::string &name) {
  if (name.size() < 2 || name[0] != 'D' || name[1] < '0' || name[1] > '9') {
    return 0;
  }
  std::uint64_t n = 0;
  for (std::size_t i = 1; i < name.size() && name[i] >= '0' && name[i] <= '9'; ++i) {
    if (n > (UINT64_MAX - 9) / 10) {
      return 0;
    }
    n = n * 10 + static_cast<std::uint64_t>(name[i] - '0');
  }
  return n;
}

std::string journal_fingerprint(const Journal &journal, const std::string &id) {
  MappedFile wal(journal.path_for(id));
  return to_hex(sha256(wal.data(), wal.size()));
}

std::size_t next_frame(const char *text, std::size_t size, std::size_t from) {
  for (std::size_t at = from; at < size; ++at) {
    const void *hit = std::memchr(text + at, 'R', size - at);
    if (!hit) {
      return size;
    }
    at = static_cast<std::size_t>(static_cast<const char *>(hit) - text);
    if (read_wal_frame(text, size, at).kind == WalFrameKind::Framed) {
      return at;
    }
  }
  return size;
}

}

void Persistence::report_kept(const std::set<std::string> &referenced, bool complete) {
  for (const KeptFile &f : journal_.temporaries()) {
    health_.kept.push_back(f);
  }
  const std::vector<std::string> ids = journal_.list();
  const std::set<std::string> wals(ids.begin(), ids.end());
  for (const std::string &name : journal_.names()) {
    if (name.find(".cut-") != std::string::npos) {
      health_.kept.push_back(KeptFile{name, journal_.file_bytes(name)});
      continue;
    }
    for (const char *suffix : {".segpack", ".seg", ".pack"}) {
      const std::size_t n = std::strlen(suffix);
      if (name.size() > n && name.compare(name.size() - n, n, suffix) == 0) {
        const std::string stem = name.substr(0, name.size() - n);
        const bool segment = std::strcmp(suffix, ".pack") != 0;
        if ((segment && referenced.count(stem) == 0) || (!segment && wals.count(stem) == 0)) {
          health_.kept.push_back(KeptFile{name, journal_.file_bytes(name)});
        }
        break;
      }
    }
  }
  if (health_.kept.empty()) {
    return;
  }
  std::uint64_t bytes = 0;
  for (const KeptFile &f : health_.kept) {
    bytes += f.bytes;
  }
  std::fprintf(stderr,
               "[editor-worker] kept %zu journal file(s) (%llu bytes) that no journal refers to or that an interrupted "
               "compaction left%s\n",
               health_.kept.size(), static_cast<unsigned long long>(bytes),
               complete ? "" : "; some journals are damaged, so they may still belong to one");
}

std::string Persistence::roll_forward(const std::string &id, const std::string &from, const std::string &to) {
  if (from.empty() || to.empty() || from == to || !valid_segment_name(to) || !valid_segment_name(from)) {
    return id;
  }
  if (from == id && !file_exists(journal_.path_for(to))) {
    if (file_exists(journal_.pack_path(to))) {
      std::fprintf(stderr,
                   "[editor-worker] did not finish the recovery of journal %s as %s: a tile pack named %s is already "
                   "there; both are kept\n",
                   from.c_str(), to.c_str(), to.c_str());
      return id;
    }
    journal_.rename(from, to);
    std::fprintf(stderr, "[editor-worker] finished the recovery of journal %s as %s\n", from.c_str(), to.c_str());
    return to;
  }
  if (to == id && file_exists(journal_.pack_path(from)) && file_exists(journal_.pack_path(to))) {
    std::fprintf(stderr,
                 "[editor-worker] the tile pack of %s is still named %s, but a pack named %s is already there; both are "
                 "kept\n",
                 to.c_str(), from.c_str(), to.c_str());
  } else if (to == id && file_exists(journal_.pack_path(from))) {
    if (journal_.rename_pack(from, to)) {
      std::fprintf(stderr, "[editor-worker] finished renaming the tile pack of %s to %s\n", from.c_str(), to.c_str());
    } else {
      std::fprintf(stderr, "[editor-worker] the tile pack of %s could not be renamed to %s\n", from.c_str(), to.c_str());
    }
  }
  return id;
}

void Persistence::load_receipts() {
  health_ = JournalHealth{};
  std::set<std::string> referenced;
  bool complete = true;
  for (const std::string &id : journal_.list()) {
    try {
      const Chain c = read_chain(journal_, id);
      for (const std::string &s : chain_files(journal_, c)) {
        referenced.insert(s);
      }
      complete = complete && !c.corrupt;
      const std::string now = roll_forward(id, c.r.recover_from, c.r.recover_to);
      for (const ReceiptRecord &r : c.r.receipts) {
        receipts_.add(now, r);
      }
      if (!c.r.recover_from.empty() && c.r.recover_to == now) {
        receipts_.rename(c.r.recover_from, now);
      }
    } catch (const std::exception &e) {
      complete = false;
      std::fprintf(stderr, "[editor-worker] receipts of journal %s not indexed: %s\n", id.c_str(), e.what());
    }
  }
  report_kept(referenced, complete);
  if (!file_exists(journal_.requests_path())) {
    return;
  }
  std::vector<std::string> lines;
  std::uint64_t good_end = 0;
  bool torn = false;
  {
    MappedFile log(journal_.requests_path());
    const char *text = reinterpret_cast<const char *>(log.data());
    std::size_t pos = 0;
    while (pos < log.size()) {
      const WalFrame f = read_wal_frame(text, log.size(), pos);
      if (f.kind == WalFrameKind::Framed) {
        lines.emplace_back(text + f.json, f.size);
        pos = f.next;
        good_end = pos;
        continue;
      }
      const std::size_t resume = next_frame(text, log.size(), pos + 1);
      if (resume >= log.size()) {
        torn = true;
        break;
      }
      health_.request_log = "damaged";
      std::fprintf(stderr, "[editor-worker] request log: skipped %zu damaged bytes at %zu\n", resume - pos, pos);
      pos = resume;
    }
  }
  if (torn) {
    if (journal_.seal_requests(good_end)) {
      std::fprintf(stderr, "[editor-worker] request log: removed an unfinished record after byte %llu\n",
                   static_cast<unsigned long long>(good_end));
    } else {
      health_.request_log = "unsealed";
      std::fprintf(stderr, "[editor-worker] request log: an unfinished record after byte %llu could not be removed\n",
                   static_cast<unsigned long long>(good_end));
    }
  }
  for (const std::string &line : lines) {
    const Json j = Json::parse(line, nullptr, false);
    if (!j.is_object()) {
      continue;
    }
    for (const char *field : {"from", "document_id"}) {
      if (j.contains(field) && j[field].is_string()) {
        logged_high_ = std::max(logged_high_, leading_id(j[field].get<std::string>()));
      }
    }
  }
  const std::size_t keep_from = lines.size() > kReceiptWindow ? lines.size() - kReceiptWindow : 0;
  for (std::size_t i = keep_from; i < lines.size(); ++i) {
    ReceiptRecord r;
    if (!receipt_from_json(Json::parse(lines[i], nullptr, false), r)) {
      continue;
    }
    if (r.outcome == ReceiptOutcome::Discarded && !r.from.empty() && file_exists(journal_.path_for(r.from)) &&
        !finish_discard(r)) {
      continue;
    }
    receipts_.log(std::move(r));
  }
  if (lines.size() > 2 * kReceiptWindow && health_.request_log == "ok") {
    try {
      journal_.rewrite_requests(std::vector<std::string>(lines.begin() + static_cast<std::ptrdiff_t>(keep_from), lines.end()));
    } catch (const std::exception &e) {
      std::fprintf(stderr, "[editor-worker] request log not compacted: %s\n", e.what());
    }
  }
}

bool Persistence::finish_discard(const ReceiptRecord &r) {
  std::string now;
  try {
    now = journal_fingerprint(journal_, r.from);
  } catch (const std::exception &) {
  }
  if (r.fingerprint.empty() || now != r.fingerprint) {
    health_.undiscarded.push_back(r.from);
    std::fprintf(stderr,
                 "[editor-worker] kept journal %s: a discard of that name is recorded, but %s, so it may be another "
                 "document\n",
                 r.from.c_str(), r.fingerprint.empty() ? "the record does not identify the file" : "the file differs from the one discarded");
    return true;
  }
  try {
    const std::vector<std::string> failed = journal_.remove(r.from, removable_files(journal_, read_chain(journal_, r.from)));
    if (!failed.empty()) {
      health_.remove_failed.push_back(r.from);
      std::fprintf(stderr, "[editor-worker] journal %s only partly discarded: %s could not be removed\n", r.from.c_str(),
                   failed.front().c_str());
      return !file_exists(journal_.path_for(r.from));
    }
    receipts_.drop(r.from);
    std::fprintf(stderr, "[editor-worker] finished discarding journal %s\n", r.from.c_str());
    return true;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "[editor-worker] journal %s not discarded: %s\n", r.from.c_str(), e.what());
  }
  return !file_exists(journal_.path_for(r.from));
}

void Persistence::log_request(const ReceiptRecord &record, bool sync, const char *point) {
  journal_.append_request(dump_line(receipt_json(record)), sync, point);
}

void Persistence::reject(const RequestStamp &request, const std::string &code) noexcept {
  if (request.empty()) {
    return;
  }
  try {
    ReceiptRecord r;
    r.key = request.key;
    r.method = request.method;
    r.digest = request.digest;
    r.outcome = ReceiptOutcome::Rejected;
    r.error = code;
    r.time_ms = now_ms();
    log_request(r, false, nullptr);
    receipts_.log(std::move(r));
  } catch (...) {
  }
}

void Persistence::reserve_ids(DocumentTable &documents) {
  documents.raise_number(logged_high_);
  for (const std::string &name : journal_.names()) {
    documents.raise_number(leading_id(name));
  }
}

JournalHealth Persistence::health() const {
  JournalHealth out = health_;
  out.read_only = journal_.broken_ids();
  return out;
}

std::vector<JournalSummary> Persistence::journals(const DocumentTable &documents) {
  std::vector<JournalSummary> out;
  for (const std::string &id : journal_.list()) {
    if (documents.contains(id)) {
      continue;
    }
    const Chain c = read_chain(journal_, id);
    const Replay &r = c.r;
    if (r.records == 0 && !c.corrupt) {
      continue;
    }
    JournalSummary summary{id, r.name, r.revision, r.width, r.height, r.time_ms, r.records,
                           static_cast<std::size_t>(c.bytes), file_exists(journal_.pack_path(id)), "", 0, 0, {}};
    if (c.corrupt) {
      summary.damaged_file = c.corrupt_file;
      summary.damaged_at = r.bad_at;
      summary.damaged_revision = r.revision;
      summary.unplaced = c.unplaced;
    }
    out.push_back(std::move(summary));
  }
  return out;
}

void Persistence::discard(const DocumentTable &documents, const std::string &id, const RequestStamp &request) {
  if (documents.contains(id)) {
    fail(StatusCode::InvalidArgument, "journal " + id + " belongs to an open document");
  }
  if (!file_exists(journal_.path_for(id))) {
    fail(StatusCode::NotFound, "journal " + id + " not found");
  }
  const std::vector<std::string> files = removable_files(journal_, read_chain(journal_, id));
  ReceiptRecord r;
  if (!request.empty()) {
    r.key = request.key;
    r.method = request.method;
    r.digest = request.digest;
    r.outcome = ReceiptOutcome::Discarded;
    r.from = id;
    r.fingerprint = journal_fingerprint(journal_, id);
    r.time_ms = now_ms();
    log_request(r, true, "discard.recorded");
  }
  const std::vector<std::string> failed = journal_.remove(id, files);
  if (failed.empty()) {
    receipts_.drop(id);
  }
  if (!request.empty() && !file_exists(journal_.path_for(id))) {
    receipts_.log(std::move(r));
  }
  if (!failed.empty()) {
    health_.remove_failed.push_back(id);
    throw JournalFailure("journal: the discard of " + id + " was recorded, but " + failed.front() +
                             " could not be removed; the files that are left are kept and listed again",
                         false);
  }
}

Recovery Persistence::recover(DocumentTable &documents, const std::string &old_id, bool truncate_corrupt,
                              const RequestStamp &request) {
  if (documents.contains(old_id)) {
    fail(StatusCode::InvalidArgument, "journal " + old_id + " belongs to an open document");
  }
  if (!file_exists(journal_.path_for(old_id))) {
    fail(StatusCode::NotFound, "journal " + old_id + " not found");
  }
  Restored rs = restore_journal(old_id, journal_, pool_, truncate_corrupt);
  journal_.truncate(old_id, rs.last, rs.valid_bytes, rs.pack_valid);
  auto doc = std::make_unique<Document>();
  doc->id = "D" + std::to_string(documents.reserve_number());
  doc->name = rs.name;
  doc->revision = rs.revision;
  doc->generation_clock = rs.clock;
  doc->state = std::move(rs.state);
  doc->base_precision = std::move(rs.precision);
  doc->chain.segment = rs.last;
  doc->chain.packs = rs.packs;
  doc->chain.where = std::unordered_map<std::string, std::string>(rs.where.begin(), rs.where.end());
  for (const std::string &sha : rs.packed) {
    doc->packed.insert(sha);
  }
  for (const Layer &l : doc->state.layers) {
    documents.raise_layer_counter(numeric_id(l.id, 'L'));
  }
  const std::string new_id = doc->id;
  Json record{{"kind", "recover"},  {"document_id", old_id}, {"from", old_id},
              {"to", new_id},       {"revision", rs.revision}, {"journal_id", journal_id(rs.revision)},
              {"time_ms", now_ms()}};
  if (!request.empty()) {
    record["request"] = request_json(request);
  }
  journal_.append(old_id, rs.last, dump_line(record));
  journal_.close(old_id, rs.last);
  journal_.rename(old_id, new_id);
  receipts_.rename(old_id, new_id);
  if (!request.empty()) {
    ReceiptRecord r;
    r.key = request.key;
    r.method = request.method;
    r.digest = request.digest;
    r.revision = rs.revision;
    r.from = old_id;
    r.time_ms = now_ms();
    receipts_.add(new_id, std::move(r));
  }
  Document &ref = documents.install(std::move(doc));
  return Recovery{&ref, old_id, rs.revision, rs.records, rs.discarded, rs.restored};
}

}
