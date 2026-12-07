#include "editor/document/kernel/persistence.hpp"

#include "editor/assets/store/journal.hpp"
#include "editor/assets/store/wal_frame.hpp"
#include "editor/base/mapped_file.hpp"
#include "editor/base/sha256.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "journal_replay.hpp"
#include "kernel_internal.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <vector>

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

std::string owner_of(const std::string &name) {
  if (name.size() > 33 && name[32] == '.' && valid_journal_uuid(name.substr(0, 32))) {
    return name.substr(0, 32);
  }
  return "";
}

std::vector<std::string> pack_names(const Manifest &m) {
  std::vector<std::string> out;
  for (const LogEntry &l : m.logs) {
    if (!l.pack.empty()) {
      out.push_back(l.pack);
    }
  }
  out.insert(out.end(), m.packs.begin(), m.packs.end());
  return out;
}

std::vector<std::string> legacy_names(const Manifest &m) {
  std::vector<std::string> out;
  for (const std::string &name : m.files()) {
    if (journal_file_kind(name) == JournalFileKind::Legacy) {
      out.push_back(name);
    }
  }
  return out;
}

std::vector<std::string> later_segments(const Manifest &m) {
  std::vector<std::string> out;
  for (const std::string &name : m.retained) {
    if (journal_file_kind(name) == JournalFileKind::Legacy && name.size() > 4 &&
        name.compare(name.size() - 4, 4, ".seg") == 0) {
      out.push_back(name.substr(0, name.size() - 4));
    }
  }
  return out;
}

std::vector<std::pair<std::string, std::string>> merged_aliases(const std::vector<std::pair<std::string, std::string>> &a,
                                                               const std::vector<std::pair<std::string, std::string>> &b) {
  std::vector<std::pair<std::string, std::string>> out = a;
  for (const auto &p : b) {
    if (std::find(out.begin(), out.end(), p) == out.end()) {
      out.push_back(p);
    }
  }
  return out;
}

std::string file_sha(const Journal &journal, const std::string &name) {
  MappedFile f(journal.path(name));
  return to_hex(sha256(f.data(), f.size()));
}

std::uint64_t whole_or(const Json &j, const char *key) {
  if (!j.contains(key)) {
    return 0;
  }
  const Json &v = j.at(key);
  if (v.is_number_unsigned()) {
    return v.get<std::uint64_t>();
  }
  return v.is_number_integer() && v.get<std::int64_t>() >= 0 ? static_cast<std::uint64_t>(v.get<std::int64_t>()) : 0;
}

bool header_only(const Journal &journal, const std::string &name) {
  MappedFile f(journal.path(name));
  const char *text = reinterpret_cast<const char *>(f.data());
  if (f.size() == 0) {
    return true;
  }
  const WalFrame frame = read_wal_frame(text, f.size(), 0);
  if (frame.kind != WalFrameKind::Framed || frame.next != f.size()) {
    return false;
  }
  LogHeader h;
  return header_from_json(Json::parse(text + frame.json, text + frame.json + frame.size, nullptr, false), h);
}

}

void Persistence::note_id(const std::string &id) { logged_high_ = std::max(logged_high_, leading_id(id)); }

void Persistence::ensure_epoch() {
  if (epoch_) {
    return;
  }
  journal_.append_request(dump_line(Json{{"kind", "epoch"}, {"format", kJournalFormat}, {"key_epoch", kKeyEpoch}}), true,
                          nullptr);
  epoch_ = true;
}

void Persistence::read_requests(std::vector<std::string> &lines) {
  if (!journal_.exists("requests.log")) {
    return;
  }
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
  if (!torn) {
    return;
  }
  if (journal_.seal_requests(good_end)) {
    std::fprintf(stderr, "[editor-worker] request log: removed an unfinished record after byte %llu\n",
                 static_cast<unsigned long long>(good_end));
  } else {
    health_.request_log = "unsealed";
    std::fprintf(stderr, "[editor-worker] request log: an unfinished record after byte %llu could not be removed\n",
                 static_cast<unsigned long long>(good_end));
  }
}

JournalLayouts Persistence::layouts() const {
  JournalLayouts out;
  for (const std::string &name : journal_.names()) {
    std::string journal;
    std::uint64_t generation = 0;
    if (parse_manifest_name(name, journal, generation)) {
      out[journal].emplace_back(generation, name);
    }
  }
  for (auto &kv : out) {
    std::sort(kv.second.begin(), kv.second.end());
  }
  return out;
}

JournalGenerations Persistence::generations(const std::string &journal) const {
  JournalGenerations out;
  for (const std::string &name : journal_.names()) {
    std::string owner;
    std::uint64_t generation = 0;
    if (parse_manifest_name(name, owner, generation) && owner == journal) {
      out.emplace_back(generation, name);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

bool Persistence::latest(const JournalGenerations &generations, Manifest &out, std::string &why) const {
  why.clear();
  for (auto it = generations.rbegin(); it != generations.rend(); ++it) {
    std::string reason;
    try {
      if (read_manifest(journal_, it->second, out, reason)) {
        return true;
      }
    } catch (const std::bad_alloc &) {
      throw;
    } catch (const std::exception &e) {
      reason = std::string("the layout file ") + it->second + " cannot be read: " + e.what();
    }
    if (why.empty()) {
      why = reason;
    }
  }
  return false;
}

void Persistence::collect(const std::string &journal, const JournalGenerations &generations, const Manifest &latest) {
  std::set<std::string> live;
  for (const std::string &name : latest.files()) {
    live.insert(name);
  }
  std::set<std::string> retained(latest.retained.begin(), latest.retained.end());
  std::vector<std::string> older;
  std::set<std::string> doomed;
  for (const auto &g : generations) {
    if (g.first >= latest.generation) {
      continue;
    }
    Manifest m;
    std::string why;
    try {
      if (!read_manifest(journal_, g.second, m, why)) {
        continue;
      }
    } catch (const std::bad_alloc &) {
      throw;
    } catch (const std::exception &) {
      continue;
    }
    older.push_back(g.second);
    retained.insert(m.retained.begin(), m.retained.end());
    for (const std::string &name : m.files()) {
      if (live.count(name) == 0) {
        doomed.insert(name);
      }
    }
  }
  std::vector<std::string> unlink;
  for (const std::string &name : doomed) {
    if (retained.count(name) == 0) {
      unlink.push_back(name);
    }
  }
  std::vector<std::string> failed = journal_.unlink_names(unlink);
  if (!unlink.empty() && !journal_.sync_dir()) {
    failed.push_back(journal_.directory());
  }
  if (failed.empty() && !older.empty()) {
    failed = journal_.unlink_names(older);
    (void)journal_.sync_dir();
  }
  if (!unlink.empty() || !older.empty()) {
    std::fprintf(stderr, "[editor-worker] journal %s: removed %zu superseded file(s) and %zu older layout file(s)%s\n",
                 journal.c_str(), unlink.size(), older.size(), failed.empty() ? "" : "; some could not be removed");
  }
}

void Persistence::migrate(JournalLayouts &layouts, const std::set<std::string> &retiring) {
  // Every older-format file a layout or an unfinished retirement names is out of reach: a retirement may already
  // have removed the layout that named it, and adopting its leftovers would bring a discarded document back.
  std::set<std::string> referenced(retiring.begin(), retiring.end());
  for (const auto &kv : layouts) {
    for (const auto &g : kv.second) {
      Manifest m;
      std::string why;
      bool ok = false;
      try {
        ok = read_manifest(journal_, g.second, m, why);
      } catch (const std::bad_alloc &) {
        throw;
      } catch (const std::exception &) {
      }
      if (!ok) {
        std::fprintf(stderr,
                     "[editor-worker] older journals were not adopted: the layout file %s cannot be read, so it may "
                     "already refer to them\n",
                     g.second.c_str());
        return;
      }
      for (const std::string &name : m.files()) {
        referenced.insert(name);
      }
      referenced.insert(m.retained.begin(), m.retained.end());
      if (!m.adopted.empty()) {
        referenced.insert(m.adopted + ".wal");
      }
    }
  }
  std::vector<std::string> ids;
  for (const std::string &name : journal_.names()) {
    if (journal_file_kind(name) == JournalFileKind::Legacy && name.size() > 4 &&
        name.compare(name.size() - 4, 4, ".wal") == 0 && referenced.count(name) == 0) {
      ids.push_back(name.substr(0, name.size() - 4));
    }
  }
  std::sort(ids.begin(), ids.end());

  // Inventory first, write nothing: each older journal becomes a planned layout, and only then is it known whether
  // two of them lay claim to the same file.
  struct Planned {
    std::string id;
    Manifest m;
    std::size_t logs = 0;
    std::string skip;
  };
  std::vector<Planned> plans;
  std::map<std::string, std::size_t> claims;
  for (const std::string &id : ids) {
    LegacyChain c;
    try {
      c = read_legacy_chain(journal_, id);
    } catch (const std::bad_alloc &) {
      throw;
    } catch (const std::exception &e) {
      std::fprintf(stderr, "[editor-worker] older journal %s was not adopted: %s\n", id.c_str(), e.what());
      continue;
    }
    for (const std::string &s : c.r.ids) {
      note_id(s);
    }
    if (c.r.records == 0 && !c.corrupt) {
      continue;
    }
    Planned p;
    p.id = id;
    Manifest &m = p.m;
    m.generation = 1;
    m.adopted = id;
    for (std::size_t k = 0; k < c.logs.size(); ++k) {
      LogEntry e;
      e.name = c.logs[k];
      e.base_revision = k < c.bases.size() ? c.bases[k] : 0;
      e.sealed = true;
      e.end = k < c.ends.size() ? c.ends[k] : 0;
      e.legacy = true;
      if (referenced.count(e.name) != 0) {
        p.skip = "one of its files already belongs to a newer journal";
      }
      m.logs.push_back(std::move(e));
    }
    p.logs = m.logs.size();
    std::set<std::string> packs;
    std::vector<std::string> owners{id};
    for (const auto &a : c.r.aliases) {
      if (a.first != id && !journal_.exists(a.first + ".wal")) {
        owners.push_back(a.first);
      }
    }
    std::size_t holding = 0;
    for (const std::string &owner : owners) {
      if (journal_.exists(owner + ".pack") && referenced.count(owner + ".pack") == 0) {
        packs.insert(owner + ".pack");
        holding += journal_.file_bytes(owner + ".pack") > 0 ? 1 : 0;
      }
    }
    if (holding > 1) {
      // A rename moves one pack; tiles under both the new and an earlier name mean one of them may belong to some
      // other document that once had that name, so neither is taken.
      p.skip = "tile files under more than one of its names hold data";
    }
    std::vector<std::string> stems = c.packs;
    for (const std::string &log : c.logs) {
      if (log.size() > 4 && log.compare(log.size() - 4, 4, ".seg") == 0) {
        stems.push_back(log.substr(0, log.size() - 4));
      }
    }
    for (const std::string &stem : stems) {
      if (journal_.exists(stem + ".segpack") && referenced.count(stem + ".segpack") == 0) {
        packs.insert(stem + ".segpack");
      }
    }
    m.packs.assign(packs.begin(), packs.end());
    if (!c.missing.empty()) {
      m.stop = JournalStop{c.missing + ".seg", 0, c.r.revision, "the next segment " + c.missing + ".seg is missing"};
    } else if (c.corrupt) {
      m.stop = JournalStop{c.corrupt_file, c.bad_at, c.r.revision,
                           c.reason.empty() ? "later segments could not be placed in order" : c.reason};
      for (const std::string &s : c.unplaced) {
        for (const char *ext : {".seg", ".segpack"}) {
          if (journal_.exists(s + ext)) {
            m.retained.push_back(s + ext);
          }
        }
      }
    }
    for (const std::string &name : m.files()) {
      ++claims[name];
    }
    for (const std::string &name : m.retained) {
      ++claims[name];
    }
    plans.push_back(std::move(p));
  }
  for (Planned &p : plans) {
    if (p.skip.empty()) {
      for (const std::string &name : p.m.files()) {
        if (claims[name] > 1) {
          p.skip = "another older journal claims " + name + " as well";
          break;
        }
      }
      for (const std::string &name : p.m.retained) {
        if (p.skip.empty() && claims[name] > 1) {
          p.skip = "another older journal claims " + name + " as well";
        }
      }
    }
    if (!p.skip.empty()) {
      std::fprintf(stderr, "[editor-worker] older journal %s was not adopted: %s; its files were kept\n", p.id.c_str(),
                   p.skip.c_str());
      continue;
    }
    Manifest &m = p.m;
    m.journal = new_journal_uuid();
    m.time_ms = now_ms();
    try {
      ensure_epoch();
      publish(m);
    } catch (const JournalFailure &e) {
      if (!e.settled()) {
        // The layout may be on disk under this name; register it so later passes treat its files as owned.
        layouts[m.journal].emplace_back(m.generation, manifest_name(m.journal, m.generation));
      }
      std::fprintf(stderr, "[editor-worker] older journal %s was not adopted: %s\n", p.id.c_str(), e.what());
      continue;
    } catch (const std::bad_alloc &) {
      throw;
    } catch (const std::exception &e) {
      std::fprintf(stderr, "[editor-worker] older journal %s was not adopted: %s\n", p.id.c_str(), e.what());
      continue;
    }
    layouts[m.journal].emplace_back(m.generation, manifest_name(m.journal, m.generation));
    health_.adopted.push_back(p.id);
    std::fprintf(stderr, "[editor-worker] adopted older journal %s (%zu log file(s))%s\n", p.id.c_str(), p.logs,
                 m.stop.empty() ? "" : "; it stops early and its later files were kept");
  }
}

std::vector<std::string> Persistence::remove_journal(const std::string &journal, const std::vector<std::string> &also,
                                                     const std::vector<std::string> &keep) {
  std::vector<std::string> manifests;
  std::vector<std::string> data;
  std::set<std::string> seen(keep.begin(), keep.end());
  for (const std::string &name : journal_.names()) {
    if (owner_of(name) != journal) {
      continue;
    }
    std::string owner;
    std::uint64_t generation = 0;
    if (parse_manifest_name(name, owner, generation)) {
      manifests.push_back(name);
      Manifest m;
      std::string why;
      try {
        if (read_manifest(journal_, name, m, why)) {
          for (const std::string &legacy : legacy_names(m)) {
            if (seen.insert(legacy).second) {
              data.push_back(legacy);
            }
          }
        }
      } catch (const std::bad_alloc &) {
        throw;
      } catch (const std::exception &) {
      }
    } else if (seen.insert(name).second) {
      data.push_back(name);
    }
  }
  for (const std::string &name : also) {
    if (journal_file_kind(name) == JournalFileKind::Legacy && seen.insert(name).second) {
      data.push_back(name);
    }
  }
  std::vector<std::string> failed = journal_.unlink_names(manifests);
  if (!manifests.empty() && !journal_.sync_dir()) {
    failed.push_back(journal_.directory());
  }
  if (!failed.empty()) {
    // A layout that may still be on disk must not point at removed files: keep the data until the layouts are gone.
    return failed;
  }
  const std::vector<std::string> rest = journal_.unlink_names(data);
  failed.insert(failed.end(), rest.begin(), rest.end());
  if (!data.empty() && !journal_.sync_dir()) {
    failed.push_back(journal_.directory());
  }
  return failed;
}

void Persistence::retire(const std::string &journal, const std::vector<std::string> &ids,
                         const std::vector<std::string> &files, const char *reason, const ReceiptRecord *receipt,
                         const std::vector<std::string> &keep) {
  Json record{{"kind", "retire"}, {"journal", journal}, {"ids", ids},
              {"files", files},   {"reason", reason},   {"time_ms", now_ms()}};
  if (!keep.empty()) {
    record["keep"] = keep;
  }
  if (receipt) {
    record["receipt"] = receipt_json(*receipt);
  }
  ensure_epoch();
  // The journal is fenced before its retirement can be on disk: from here on no recover may reopen it in this
  // process. Only a failure that is known to have left nothing in the log lifts the fence again.
  retiring_.insert(journal);
  try {
    journal_.append_request(dump_line(record), true,
                            std::strcmp(reason, "discard") == 0 ? "discard.recorded" : "retire.recorded");
  } catch (const JournalFailure &e) {
    if (e.settled()) {
      retiring_.erase(journal);
    }
    throw;
  }
  for (const std::string &id : ids) {
    note_id(id);
  }
}

void Persistence::load_receipts() {
  health_ = JournalHealth{};
  catalog_.clear();
  retiring_.clear();
  if (!journal_.present()) {
    return;
  }
  if (!journal_.sync_dir()) {
    std::fprintf(stderr, "[editor-worker] the journal directory could not be synced at startup: %s\n",
                 std::strerror(errno));
  }
  std::vector<std::string> lines;
  read_requests(lines);
  struct Retirement {
    std::string journal;
    std::vector<std::string> ids;
    std::vector<std::string> files;
    std::vector<std::string> keep;
    std::size_t line = 0;
  };
  std::vector<Retirement> retirements;
  std::vector<std::pair<std::size_t, ReceiptRecord>> logged;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const Json j = Json::parse(lines[i], nullptr, false);
    if (!j.is_object()) {
      continue;
    }
    const std::string kind = j.contains("kind") && j["kind"].is_string() ? j["kind"].get<std::string>() : "";
    if (kind == "epoch") {
      epoch_ = true;
      continue;
    }
    if (kind == "floor") {
      logged_high_ = std::max(logged_high_, whole_or(j, "highest_document"));
      continue;
    }
    if (kind == "retire") {
      Retirement r;
      r.line = i;
      if (!j.contains("journal") || !j["journal"].is_string() || !valid_journal_uuid(j["journal"].get<std::string>())) {
        continue;
      }
      r.journal = j["journal"].get<std::string>();
      for (const char *field : {"ids", "files", "keep"}) {
        std::vector<std::string> &into = std::strcmp(field, "ids") == 0 ? r.ids : std::strcmp(field, "files") == 0 ? r.files : r.keep;
        if (j.contains(field) && j[field].is_array()) {
          for (const Json &v : j[field]) {
            if (v.is_string()) {
              into.push_back(v.get<std::string>());
            }
          }
        }
      }
      for (const std::string &id : r.ids) {
        note_id(id);
      }
      ReceiptRecord receipt;
      if (j.contains("receipt") && receipt_from_json(j["receipt"], receipt)) {
        logged.emplace_back(i, std::move(receipt));
      }
      retirements.push_back(std::move(r));
      continue;
    }
    if (!kind.empty()) {
      continue;
    }
    ReceiptRecord r;
    if (!receipt_from_json(j, r)) {
      continue;
    }
    note_id(r.from);
    note_id(r.document);
    logged.emplace_back(i, std::move(r));
  }
  for (const std::string &name : journal_.names()) {
    note_id(name);
  }

  JournalLayouts all = layouts();
  std::set<std::string> retiring_files;
  for (const Retirement &r : retirements) {
    retiring_files.insert(r.files.begin(), r.files.end());
    retiring_files.insert(r.keep.begin(), r.keep.end());
  }
  migrate(all, retiring_files);

  std::map<std::string, std::vector<std::string>> owners;
  for (const std::string &name : journal_.names()) {
    const std::string owner = owner_of(name);
    if (!owner.empty()) {
      owners[owner].push_back(name);
    }
  }
  std::set<std::size_t> pending;
  for (const Retirement &r : retirements) {
    // Files the retirement keeps (set aside after damage) stay where they are and do not count as left over.
    bool left = false;
    auto own = owners.find(r.journal);
    if (own != owners.end()) {
      for (const std::string &name : own->second) {
        left = left || std::find(r.keep.begin(), r.keep.end(), name) == r.keep.end();
      }
    }
    for (const std::string &f : r.files) {
      left = left || (journal_file_kind(f) == JournalFileKind::Legacy && journal_.exists(f));
    }
    if (!left) {
      continue;
    }
    const std::vector<std::string> failed = remove_journal(r.journal, r.files, r.keep);
    all.erase(r.journal);
    owners.erase(r.journal);
    if (failed.empty()) {
      std::fprintf(stderr, "[editor-worker] finished removing journal %s\n",
                   r.ids.empty() ? r.journal.c_str() : r.ids.front().c_str());
      continue;
    }
    pending.insert(r.line);
    retiring_.insert(r.journal);
    health_.remove_failed.push_back(r.ids.empty() ? r.journal : r.ids.front());
    std::fprintf(stderr, "[editor-worker] journal %s is only partly removed: %s could not be removed\n",
                 r.journal.c_str(), failed.front().c_str());
  }

  std::map<std::string, std::vector<std::string>> artifacts;
  for (const std::string &name : journal_.names()) {
    const JournalFileKind kind = journal_file_kind(name);
    const std::string owner = owner_of(name);
    if ((kind == JournalFileKind::Log || kind == JournalFileKind::Pack) && retiring_.count(owner) == 0) {
      artifacts[owner].push_back(name);
    }
  }
  auto sweep = [&](const std::vector<std::string> &names) {
    bool empty = !names.empty();
    for (const std::string &name : names) {
      try {
        empty = empty && (journal_file_kind(name) == JournalFileKind::Pack ? journal_.file_bytes(name) == 0
                                                                           : header_only(journal_, name));
      } catch (const std::bad_alloc &) {
        throw;
      } catch (const std::exception &) {
        empty = false;
      }
    }
    if (empty && journal_.unlink_names(names).empty()) {
      (void)journal_.sync_dir();
      std::fprintf(stderr, "[editor-worker] removed %zu empty file(s) that no layout ever named\n", names.size());
    }
  };
  for (const auto &kv : artifacts) {
    if (all.count(kv.first) == 0) {
      sweep(kv.second);
    }
  }

  for (const auto &kv : all) {
    const std::string &uuid = kv.first;
    Manifest m;
    std::string why;
    try {
      if (!latest(kv.second, m, why)) {
        health_.unreadable.push_back(uuid);
        std::fprintf(stderr, "[editor-worker] journal %s has no readable layout file: %s\n", uuid.c_str(), why.c_str());
        continue;
      }
      const PackSet packs = index_packs(journal_, pack_names(m), false, nullptr);
      const JournalRead jr = read_journal(journal_, m, &packs);
      // Older generations and unnamed artifacts go only once the current layout has been read whole: every log
      // complete and valid, every pack present and indexed. Otherwise the older files may be all that is left.
      bool verified = why.empty() && jr.damage.empty() && packs.damaged.empty();
      for (const std::string &name : pack_names(m)) {
        verified = verified && journal_.exists(name);
      }
      if (verified) {
        collect(uuid, kv.second, m);
        auto own = artifacts.find(uuid);
        if (own != artifacts.end()) {
          const std::vector<std::string> named = m.files();
          std::vector<std::string> unnamed;
          for (const std::string &name : own->second) {
            std::string owner;
            std::uint64_t file = 0;
            if (parse_artifact_name(name, owner, file) && file >= m.next_file &&
                std::find(named.begin(), named.end(), name) == named.end()) {
              unnamed.push_back(name);
            }
          }
          if (!unnamed.empty()) {
            sweep(unnamed);
          }
        }
      }
      if (why.empty() && jr.damage.empty() && jr.r.records == 0) {
        const std::vector<std::string> failed = remove_journal(uuid, {});
        std::fprintf(stderr, "[editor-worker] removed journal %s: nothing in it was ever committed%s\n", uuid.c_str(),
                     failed.empty() ? "" : " (some files could not be removed)");
        continue;
      }
      note_id(m.document);
      const bool whole = jr.damage.empty() && why.empty();
      std::string id = whole && !jr.r.public_id.empty() ? jr.r.public_id
                       : !m.document.empty()            ? m.document
                       : !jr.r.public_id.empty()        ? jr.r.public_id
                       : !m.adopted.empty()             ? m.adopted
                                                        : uuid;
      if (catalog_.count(id) != 0) {
        std::fprintf(stderr, "[editor-worker] journals %s and %s both name document %s; the second is listed as %s\n",
                     catalog_[id].journal.c_str(), uuid.c_str(), id.c_str(), uuid.c_str());
        id = uuid;
      }
      JournalCatalogEntry entry;
      entry.journal = uuid;
      entry.ids.assign(jr.r.ids.begin(), jr.r.ids.end());
      for (const std::string &s : entry.ids) {
        note_id(s);
      }
      for (const ReceiptRecord &r : jr.r.receipts) {
        receipts_.add(id, r);
      }
      for (const auto &a : whole ? jr.r.aliases : merged_aliases(jr.r.aliases, m.aliases)) {
        note_id(a.first);
        note_id(a.second);
        receipts_.rename(a.first, a.second);
      }
      catalog_[id] = std::move(entry);
    } catch (const std::bad_alloc &) {
      throw;
    } catch (const std::exception &e) {
      health_.unreadable.push_back(uuid);
      std::fprintf(stderr, "[editor-worker] journal %s not indexed: %s\n", uuid.c_str(), e.what());
    }
  }

  const std::size_t keep_from = logged.size() > kReceiptWindow ? logged.size() - kReceiptWindow : 0;
  std::set<std::size_t> kept_lines(pending.begin(), pending.end());
  for (std::size_t i = keep_from; i < logged.size(); ++i) {
    kept_lines.insert(logged[i].first);
    ReceiptRecord &r = logged[i].second;
    if (pending.count(logged[i].first) != 0) {
      continue;
    }
    if (r.outcome == ReceiptOutcome::Discarded && r.journal.empty() && !r.from.empty() && catalog_.count(r.from) != 0) {
      bool same = false;
      try {
        same = !r.fingerprint.empty() && journal_.exists(r.from + ".wal") &&
               file_sha(journal_, r.from + ".wal") == r.fingerprint;
      } catch (const std::bad_alloc &) {
        throw;
      } catch (const std::exception &) {
      }
      if (same) {
        health_.undiscarded.push_back(r.from);
      }
      std::fprintf(stderr,
                   "[editor-worker] an older discard names %s; it is never carried out at startup, so journal %s was "
                   "kept%s\n",
                   r.from.c_str(), r.from.c_str(), same ? " (it is the journal that was discarded)" : " (it is another document)");
    }
    receipts_.log(std::move(r));
  }
  if (lines.size() > 2 * kReceiptWindow && health_.request_log == "ok") {
    std::vector<std::string> keep;
    keep.push_back(dump_line(Json{{"kind", "epoch"}, {"format", kJournalFormat}, {"key_epoch", kKeyEpoch}}));
    keep.push_back(dump_line(Json{{"kind", "floor"}, {"highest_document", logged_high_}}));
    for (const std::size_t i : kept_lines) {
      keep.push_back(lines[i]);
    }
    try {
      journal_.rewrite_requests(keep);
      epoch_ = true;
    } catch (const std::exception &e) {
      std::fprintf(stderr, "[editor-worker] request log not compacted: %s\n", e.what());
    }
  }
}

void Persistence::log_request(const ReceiptRecord &record, bool sync, const char *point) {
  ensure_epoch();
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
    r.key_epoch = kKeyEpoch;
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

std::vector<KeptFile> Persistence::kept_files(DocumentTable &documents) const {
  std::set<std::string> live;
  std::set<std::string> retained;
  std::set<std::string> open;
  documents.for_each([&](Document &d) {
    if (!d.chain.open()) {
      return;
    }
    open.insert(d.chain.journal);
    for (const LogEntry &l : d.chain.logs) {
      live.insert(l.name);
      live.insert(l.pack);
    }
    live.insert(d.chain.packs.begin(), d.chain.packs.end());
    retained.insert(d.chain.retained.begin(), d.chain.retained.end());
  });
  const JournalLayouts all = layouts();
  std::set<std::string> known;
  std::set<std::string> current;
  for (const auto &kv : catalog_) {
    const std::string &uuid = kv.second.journal;
    known.insert(uuid);
    auto at = all.find(uuid);
    if (open.count(uuid) != 0 || retiring_.count(uuid) != 0 || at == all.end()) {
      continue;
    }
    Manifest m;
    std::string why;
    try {
      if (!latest(at->second, m, why)) {
        continue;
      }
    } catch (const std::bad_alloc &) {
      throw;
    } catch (const std::exception &) {
      continue;
    }
    current.insert(manifest_name(m.journal, m.generation));
    for (const std::string &name : m.files()) {
      live.insert(name);
    }
    retained.insert(m.retained.begin(), m.retained.end());
  }
  std::vector<KeptFile> out;
  for (const std::string &name : journal_.names()) {
    const JournalFileKind kind = journal_file_kind(name);
    const std::string owner = owner_of(name);
    if (kind == JournalFileKind::Requests || live.count(name) != 0) {
      continue;
    }
    std::string reason;
    if (retained.count(name) != 0) {
      reason = "quarantined";
    } else if (open.count(owner) != 0) {
      continue;
    } else if (retiring_.count(owner) != 0) {
      reason = "discarded";
    } else if (kind == JournalFileKind::Manifest) {
      if (current.count(name) != 0) {
        continue;
      }
      reason = known.count(owner) != 0 ? "older layout" : "damaged layout";
    } else if (kind == JournalFileKind::Log || kind == JournalFileKind::Pack) {
      reason = "unreferenced";
    } else if (kind == JournalFileKind::Temporary) {
      reason = "temporary";
    } else if (kind == JournalFileKind::Cut) {
      reason = "cut copy";
    } else if (kind == JournalFileKind::Legacy) {
      reason = "older format";
    } else {
      continue;
    }
    out.push_back(KeptFile{name, journal_.file_bytes(name), reason});
  }
  std::sort(out.begin(), out.end(), [](const KeptFile &a, const KeptFile &b) { return a.name < b.name; });
  return out;
}

JournalHealth Persistence::health(DocumentTable &documents) {
  JournalHealth out = health_;
  out.read_only = journal_.broken_ids();
  out.kept = kept_files(documents);
  return out;
}

JournalCleanup Persistence::cleanup(DocumentTable &documents, const std::vector<std::string> &names) {
  documents.for_each([&](Document &d) {
    try {
      settle(d);
    } catch (const std::exception &e) {
      std::fprintf(stderr, "[editor-worker] checkpoint of %s failed: %s\n", d.id.c_str(), e.what());
    }
  });
  std::map<std::string, KeptFile> kept;
  for (KeptFile &f : kept_files(documents)) {
    std::string name = f.name;
    kept.emplace(std::move(name), std::move(f));
  }
  JournalCleanup out;
  std::vector<std::string> doomed;
  for (const std::string &name : names) {
    if (kept.count(name) == 0 || std::find(doomed.begin(), doomed.end(), name) != doomed.end()) {
      out.refused.push_back(name);
    } else {
      doomed.push_back(name);
    }
  }
  if (doomed.empty()) {
    return out;
  }
  std::uint64_t high = std::max(logged_high_, documents.issued());
  for (const std::string &name : journal_.names()) {
    high = std::max(high, leading_id(name));
  }
  ensure_epoch();
  journal_.append_request(dump_line(Json{{"kind", "floor"}, {"highest_document", high}}), true, "cleanup.recorded");
  logged_high_ = high;
  const std::vector<std::string> failed = journal_.unlink_names(doomed);
  const bool synced = journal_.sync_dir();
  for (const std::string &name : doomed) {
    if (std::find(failed.begin(), failed.end(), name) != failed.end() || !synced) {
      out.failed.push_back(name);
    } else {
      out.removed.push_back(kept[name]);
    }
  }
  documents.for_each([&](Document &d) {
    std::vector<std::string> &r = d.chain.retained;
    r.erase(std::remove_if(r.begin(), r.end(),
                           [&](const std::string &n) {
                             return std::find(out.failed.begin(), out.failed.end(), n) == out.failed.end() &&
                                    std::find(doomed.begin(), doomed.end(), n) != doomed.end();
                           }),
            r.end());
  });
  std::set<std::string> owners;
  for (const std::string &name : journal_.names()) {
    owners.insert(owner_of(name));
  }
  health_.unreadable.erase(std::remove_if(health_.unreadable.begin(), health_.unreadable.end(),
                                          [&](const std::string &u) { return owners.count(u) == 0; }),
                           health_.unreadable.end());
  for (auto it = retiring_.begin(); it != retiring_.end();) {
    it = owners.count(*it) == 0 ? retiring_.erase(it) : std::next(it);
  }
  return out;
}

std::vector<JournalSummary> Persistence::journals(const DocumentTable &documents) {
  std::vector<JournalSummary> out;
  for (const auto &kv : catalog_) {
    if (documents.contains(kv.first) || retiring_.count(kv.second.journal) != 0) {
      continue;
    }
    JournalSummary s;
    s.journal_id = kv.first;
    const JournalGenerations gens = generations(kv.second.journal);
    Manifest m;
    std::string why;
    if (!latest(gens, m, why)) {
      s.damaged_file = gens.empty() ? kv.second.journal : gens.back().second;
      s.damaged_reason = why.empty() ? "the layout file is missing" : why;
      out.push_back(std::move(s));
      continue;
    }
    const PackSet packs = index_packs(journal_, pack_names(m), false, nullptr);
    JournalRead jr = read_journal(journal_, m, &packs);
    if (!why.empty() && jr.damage.empty()) {
      jr.damage = Damage{gens.back().second, 0, why, m.logs.size()};
    }
    const Replay &r = jr.r;
    s.name = r.name;
    s.revision = r.revision;
    s.width = r.width;
    s.height = r.height;
    s.time_ms = r.time_ms;
    s.records = r.records;
    std::uint64_t bytes = jr.bytes;
    for (const std::string &p : pack_names(m)) {
      bytes += journal_.file_bytes(p);
    }
    s.bytes = static_cast<std::size_t>(bytes);
    s.recoverable = r.started && r.records > 0;
    s.adopted = !m.adopted.empty();
    if (!jr.damage.empty()) {
      s.damaged_file = jr.damage.file;
      s.damaged_at = jr.damage.offset;
      s.damaged_revision = r.revision;
      s.damaged_reason = jr.damage.reason;
      for (std::string &later : later_segments(m)) {
        if (journal_.exists(later + ".seg")) {
          s.unplaced.push_back(std::move(later));
        }
      }
    }
    out.push_back(std::move(s));
  }
  return out;
}

void Persistence::discard(const DocumentTable &documents, const std::string &id, const RequestStamp &request) {
  if (documents.contains(id)) {
    fail(StatusCode::InvalidArgument, "journal " + id + " belongs to an open document");
  }
  auto it = catalog_.find(id);
  if (it == catalog_.end()) {
    fail(StatusCode::NotFound, "journal " + id + " not found");
  }
  const JournalCatalogEntry entry = it->second;
  std::vector<std::string> ids = entry.ids;
  if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
    ids.push_back(id);
  }
  std::vector<std::string> legacy;
  for (const auto &g : generations(entry.journal)) {
    Manifest m;
    std::string why;
    if (read_manifest(journal_, g.second, m, why)) {
      for (const std::string &name : legacy_names(m)) {
        if (std::find(legacy.begin(), legacy.end(), name) == legacy.end()) {
          legacy.push_back(name);
        }
      }
    }
  }
  ReceiptRecord r;
  if (!request.empty()) {
    r.key = request.key;
    r.method = request.method;
    r.digest = request.digest;
    r.outcome = ReceiptOutcome::Discarded;
    r.from = id;
    r.journal = entry.journal;
    r.key_epoch = kKeyEpoch;
    r.time_ms = now_ms();
  }
  retire(entry.journal, ids, legacy, "discard", request.empty() ? nullptr : &r);
  const std::vector<std::string> failed = remove_journal(entry.journal, legacy);
  if (failed.empty()) {
    catalog_.erase(id);
    retiring_.erase(entry.journal);
    health_.remove_failed.erase(std::remove(health_.remove_failed.begin(), health_.remove_failed.end(), id),
                                health_.remove_failed.end());
    receipts_.drop(id);
    if (!request.empty()) {
      receipts_.log(std::move(r));
    }
    return;
  }
  retiring_.insert(entry.journal);
  health_.remove_failed.push_back(id);
  throw JournalFailure("journal: the discard of " + id + " was recorded, but " + failed.front() +
                           " could not be removed; a retry or the next start removes the files that are left",
                       false);
}

std::string Persistence::resolve(const std::string &journal_id) const {
  if (catalog_.count(journal_id) != 0) {
    return journal_id;
  }
  return receipts_.alias(journal_id);
}

Recovery Persistence::recover(DocumentTable &documents, const std::string &asked, bool truncate_corrupt,
                              const RequestStamp &request) {
  if (documents.contains(asked)) {
    fail(StatusCode::InvalidArgument, "journal " + asked + " belongs to an open document");
  }
  auto it = catalog_.find(asked);
  if (it != catalog_.end() && retiring_.count(it->second.journal) != 0) {
    fail(StatusCode::NotFound, "journal " + asked + " was discarded");
  }
  if (it != catalog_.end()) {
    return open_journal(documents, it->second.journal, asked, "", truncate_corrupt, request);
  }
  const std::string target = receipts_.alias(asked);
  if (target != asked) {
    if (documents.contains(target)) {
      fail(StatusCode::InvalidArgument, "journal " + asked + " was recovered as " + target + ", which is open");
    }
    auto t = catalog_.find(target);
    if (t != catalog_.end()) {
      return open_journal(documents, t->second.journal, asked, target, truncate_corrupt, request);
    }
  }
  fail(StatusCode::NotFound, "journal " + asked + " not found");
}

Recovery Persistence::open_journal(DocumentTable &documents, const std::string &uuid, const std::string &asked,
                                   const std::string &target, bool truncate_corrupt, const RequestStamp &request) {
  const bool attach = !target.empty();
  const std::string listed = attach ? target : asked;
  if (retiring_.count(uuid) != 0) {
    fail(StatusCode::NotFound, "journal " + asked + " was closed or discarded");
  }
  const JournalGenerations gens = generations(uuid);
  Manifest m;
  std::string why;
  if (!latest(gens, m, why)) {
    throw JournalCorrupt("journal " + listed + " has no readable layout file: " + why +
                             "; the original recovery files were kept",
                         gens.empty() ? uuid : gens.back().second, 0, 0);
  }
  PackSet packs = index_packs(journal_, pack_names(m), true, &pool_);
  JournalRead jr = read_journal(journal_, m, &packs);
  if (!why.empty() && jr.damage.empty()) {
    jr.damage = Damage{gens.back().second, 0, why, m.logs.size()};
  }
  if (!jr.damage.empty() && !truncate_corrupt) {
    throw JournalCorrupt("journal " + listed + " stopped at revision " + std::to_string(jr.r.revision) + ": " +
                             jr.damage.reason +
                             ". Later edits may still exist; original recovery files were kept. Recover with "
                             "truncate_corrupt to open the revisions before it",
                         jr.damage.file, jr.damage.offset, jr.r.revision);
  }
  Restored rs = restore_state(listed, jr.r, packs, pool_);
  auto doc = std::make_unique<Document>();
  doc->id = attach ? target : "D" + std::to_string(documents.reserve_number());
  doc->name = rs.name;
  doc->revision = rs.revision;
  doc->generation_clock = rs.clock;
  doc->state = std::move(rs.state);
  doc->base_precision = std::move(rs.precision);
  JournalChain &chain = doc->chain;
  chain.journal = uuid;
  chain.generation = gens.empty() ? m.generation : std::max(m.generation, gens.back().first);
  chain.next_file = m.next_file;
  chain.packs = m.packs;
  for (const std::string &name : m.retained) {
    if (journal_.exists(name)) {
      chain.retained.push_back(name);
    }
  }
  std::uint64_t discarded = 0;
  auto retain = [&](const std::string &name) {
    if (!name.empty() && std::find(chain.retained.begin(), chain.retained.end(), name) == chain.retained.end()) {
      chain.retained.push_back(name);
    }
  };
  const bool damaged = !jr.damage.empty();
  for (std::size_t i = 0; i < m.logs.size(); ++i) {
    const LogEntry &e = m.logs[i];
    const LogRead lr = i < jr.logs.size() ? jr.logs[i] : LogRead{};
    const bool in_damage = damaged && i == jr.damage.log;
    const bool after = damaged && i > jr.damage.log;
    if (after || (in_damage && lr.valid == 0) || (!in_damage && !after && lr.valid == 0 && !e.legacy)) {
      retain(e.name);
      retain(e.pack);
      if (!e.pack.empty() && std::find(chain.packs.begin(), chain.packs.end(), e.pack) == chain.packs.end()) {
        chain.packs.push_back(e.pack);
      }
      discarded += lr.read ? lr.size : journal_.file_bytes(e.name);
      continue;
    }
    LogEntry kept = e;
    kept.sealed = true;
    kept.end = lr.valid;
    discarded += lr.size > lr.valid ? lr.size - lr.valid : 0;
    // A damaged log is set aside whole with its pack, so that no compaction or close removes what follows the
    // damage. A torn last write is not: it was never acknowledged (the reply follows the sync of the whole
    // record), and the log stays in the chain until a checkpoint supersedes it.
    if (in_damage) {
      retain(e.name);
      retain(e.pack);
    }
    chain.logs.push_back(std::move(kept));
  }
  if (damaged && !m.stop.empty() && journal_.exists(m.stop.file)) {
    retain(m.stop.file);
  }
  chain.aliases = damaged || !why.empty() ? merged_aliases(jr.r.aliases, m.aliases) : jr.r.aliases;
  if (!attach) {
    chain.aliases.emplace_back(asked, doc->id);
  }
  chain.where = std::unordered_map<std::string, std::string>(rs.where.begin(), rs.where.end());
  for (const std::string &sha : rs.packed) {
    doc->packed.insert(sha);
  }
  for (const Layer &l : doc->state.layers) {
    documents.raise_layer_counter(numeric_id(l.id, 'L'));
  }
  open_tail(*doc, rs.revision);
  const LogEntry tail = chain.logs.back();
  auto drop = [&](bool unlink) {
    journal_.close(tail.name);
    journal_.close(tail.pack);
    journal_.forget_broken(doc->id);
    if (unlink) {
      (void)journal_.unlink_names({tail.name, tail.pack});
      (void)journal_.sync_dir();
    }
  };
  try {
    publish(layout_of(*doc, ++chain.generation));
  } catch (const JournalFailure &e) {
    drop(e.settled());
    throw;
  } catch (...) {
    drop(true);
    throw;
  }
  if (!attach) {
    Json record{{"kind", "recover"},   {"document_id", asked},       {"from", asked},
                {"to", doc->id},       {"revision", rs.revision},    {"journal_id", journal_id(rs.revision)},
                {"time_ms", now_ms()}};
    if (!request.empty()) {
      record["request"] = request_json(request);
    }
    try {
      journal_.append(doc->id, tail.name, dump_line(record));
    } catch (const JournalFailure &e) {
      // The tail's files go only when the layout naming them is gone for certain.
      const bool unlisted =
          e.settled() && journal_.unlink_names({manifest_name(uuid, chain.generation)}).empty() && journal_.sync_dir();
      drop(unlisted);
      throw;
    } catch (...) {
      drop(false);
      throw;
    }
  }
  if (why.empty()) {
    forget_older_layouts(uuid, chain.generation);
  }
  if (!attach) {
    receipts_.rename(asked, doc->id);
    if (!request.empty()) {
      ReceiptRecord r;
      r.key = request.key;
      r.method = request.method;
      r.digest = request.digest;
      r.revision = rs.revision;
      r.from = asked;
      r.key_epoch = kKeyEpoch;
      r.time_ms = now_ms();
      receipts_.add(doc->id, std::move(r));
    }
  }
  Document &ref = documents.install(std::move(doc));
  // Listed until the document is open, so a failure on the way leaves it where Recover Documents can find it.
  catalog_.erase(listed);
  Recovery out;
  out.doc = &ref;
  out.journal_id = asked;
  out.revision = rs.revision;
  out.records = rs.records;
  out.discarded_bytes = discarded;
  out.tiles = rs.restored;
  out.attached = attach;
  out.damaged = damaged;
  return out;
}

}
