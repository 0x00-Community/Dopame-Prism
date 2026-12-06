#include "editor/worker/methods.hpp"

#include "editor/document/args/args.hpp"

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
  k.persistence().discard(k.documents(), get_string(p, "journal_id"));
  return {Json::object(), {}};
}

Reply document_recover(Kernel &k, const Json &p, const InFrame &) {
  const Recovery rs =
      k.persistence().recover(k.documents(), get_string(p, "journal_id"), get_bool_or(p, "truncate_corrupt", false));
  Json result = snapshot_json(*rs.doc);
  result["recovery"] = Json{{"journal_id", rs.journal_id},  {"restored_revision", rs.revision},
                            {"records", rs.records},        {"discarded_bytes", rs.discarded_bytes},
                            {"tiles", rs.tiles},            {"history", "not restored"}};
  return {std::move(result), {}};
}

}
}
