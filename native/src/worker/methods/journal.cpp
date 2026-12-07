#include "editor/worker/methods.hpp"

#include "editor/document/args/args.hpp"

namespace editor {
namespace methods {

namespace {

Json kept_json(const KeptFile &f) { return Json{{"name", f.name}, {"bytes", f.bytes}, {"reason", f.reason}}; }

}

Reply journal_list(Kernel &k, const Json &, const InFrame &) {
  Json out = Json::array();
  for (const JournalSummary &j : k.persistence().journals(k.documents())) {
    out.push_back(Json{{"journal_id", j.journal_id},
                       {"name", j.name},
                       {"revision", j.revision},
                       {"width", j.width},
                       {"height", j.height},
                       {"time_ms", j.time_ms},
                       {"records", j.records},
                       {"bytes", j.bytes},
                       {"recoverable", j.recoverable}});
    if (j.adopted) {
      out.back()["adopted"] = true;
    }
    if (!j.damaged_file.empty()) {
      out.back()["damaged"] = Json{{"file", j.damaged_file},
                                   {"offset", j.damaged_at},
                                   {"last_good_revision", j.damaged_revision},
                                   {"reason", j.damaged_reason}};
      if (!j.unplaced.empty()) {
        out.back()["damaged"]["later_segments"] = j.unplaced;
      }
    }
  }
  const JournalHealth health = k.persistence().health(k.documents());
  Json kept = Json::array();
  std::uint64_t kept_bytes = 0;
  for (const KeptFile &f : health.kept) {
    kept.push_back(kept_json(f));
    kept_bytes += f.bytes;
  }
  const bool degraded = !health.kept.empty() || !health.undiscarded.empty() || !health.remove_failed.empty() ||
                        !health.read_only.empty() || !health.unreadable.empty() || health.request_log != "ok" ||
                        !health.directory.empty();
  Json state{{"status", degraded ? "degraded" : "ok"},
             {"kept_files", std::move(kept)},
             {"kept_bytes", kept_bytes},
             {"undiscarded", health.undiscarded},
             {"remove_failed", health.remove_failed},
             {"read_only", health.read_only},
             {"adopted", health.adopted},
             {"unreadable", health.unreadable},
             {"request_log", health.request_log}};
  if (!health.directory.empty()) {
    state["directory"] = health.directory;
  }
  return {Json{{"journals", std::move(out)}, {"health", std::move(state)}}, {}};
}

Reply journal_discard(Kernel &k, const Json &p, const InFrame &) {
  const DiscardResult done = k.persistence().discard(k.documents(), get_string(p, "journal_id"), k.request());
  return {Json{{"removed", done.removed}}, {}};
}

Reply journal_cleanup(Kernel &k, const Json &p, const InFrame &) {
  const Json &files = require_field(p, "files");
  if (!files.is_array()) {
    fail(StatusCode::InvalidArgument, "files must be an array of file names");
  }
  std::vector<std::string> names;
  for (const Json &f : files) {
    if (!f.is_string()) {
      fail(StatusCode::InvalidArgument, "files must be an array of file names");
    }
    names.push_back(f.get<std::string>());
  }
  const JournalCleanup done = k.persistence().cleanup(k.documents(), names);
  Json removed = Json::array();
  std::uint64_t bytes = 0;
  for (const KeptFile &f : done.removed) {
    removed.push_back(kept_json(f));
    bytes += f.bytes;
  }
  return {Json{{"removed", std::move(removed)},
               {"removed_bytes", bytes},
               {"refused", done.refused},
               {"failed", done.failed}},
          {}};
}

Reply document_recover(Kernel &k, const Json &p, const InFrame &) {
  const std::string asked = get_string(p, "journal_id");
  const std::string id = k.persistence().resolve(asked);
  if (id != asked && k.documents().contains(id)) {
    const Document &open = k.documents().find(id);
    k.persistence().stamp_attach(k.request(), open.chain.journal, id, open.revision);
    Json result = snapshot_json(open);
    result["recovery"] = Json{{"journal_id", asked}, {"restored_revision", open.revision}, {"records", 0},
                              {"discarded_bytes", 0}, {"tiles", 0},  {"history", "not restored"},
                              {"already_open", true}, {"renamed_to", id}};
    return {std::move(result), {}};
  }
  const Recovery rs = k.persistence().recover(k.documents(), asked, get_bool_or(p, "truncate_corrupt", false), k.request());
  Json result = snapshot_json(*rs.doc);
  result["recovery"] = Json{{"journal_id", asked},          {"restored_revision", rs.revision},
                            {"records", rs.records},        {"discarded_bytes", rs.discarded_bytes},
                            {"tiles", rs.tiles},            {"history", "not restored"}};
  if (rs.attached) {
    result["recovery"]["renamed_to"] = rs.doc->id;
    result["recovery"]["attached"] = true;
  }
  if (rs.damaged) {
    result["recovery"]["stopped_early"] = true;
  }
  return {std::move(result), {}};
}

}
}
