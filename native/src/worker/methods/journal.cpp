#include "editor/worker/methods.hpp"

#include "editor/document/args/args.hpp"

#include <sys/stat.h>

namespace editor {
namespace methods {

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
    if (!j.damaged_file.empty()) {
      out.back()["damaged"] = Json{{"file", j.damaged_file}, {"offset", j.damaged_at}};
    }
  }
  return {Json{{"journals", std::move(out)}}, {}};
}

Reply journal_discard(Kernel &k, const Json &p, const InFrame &) {
  k.persistence().discard(k.documents(), get_string(p, "journal_id"), k.request());
  return {Json::object(), {}};
}

Reply document_recover(Kernel &k, const Json &p, const InFrame &) {
  const std::string asked = get_string(p, "journal_id");
  std::string id = asked;
  struct stat st{};
  if (::stat(k.persistence().journal_path(asked).c_str(), &st) != 0) {
    id = k.persistence().receipts().alias(asked);
  }
  if (id != asked && k.documents().contains(id)) {
    const Document &open = k.documents().find(id);
    Json result = snapshot_json(open);
    result["recovery"] = Json{{"journal_id", asked}, {"restored_revision", open.revision}, {"records", 0},
                              {"discarded_bytes", 0}, {"tiles", 0},  {"history", "not restored"},
                              {"already_open", true}};
    return {std::move(result), {}};
  }
  const Recovery rs = k.persistence().recover(k.documents(), id, get_bool_or(p, "truncate_corrupt", false), k.request());
  Json result = snapshot_json(*rs.doc);
  result["recovery"] = Json{{"journal_id", asked},          {"restored_revision", rs.revision},
                            {"records", rs.records},        {"discarded_bytes", rs.discarded_bytes},
                            {"tiles", rs.tiles},            {"history", "not restored"}};
  if (id != asked) {
    result["recovery"]["renamed_to"] = id;
  }
  return {std::move(result), {}};
}

}
}
