#include "editor/worker/methods.hpp"

#include "editor/base/fault.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/scheduler/interrupt.hpp"

#include <memory>
#include <new>
#include <optional>

namespace editor {
namespace methods {

namespace {

Document &document_of(Kernel &k, const Json &payload) { return k.documents().find(get_string(payload, "document_id")); }

TxRequest transaction_of(const Document &doc, const Json &payload) {
  const Json &tx = require_object(payload, "transaction");
  TxRequest request;
  request.body = &tx;
  request.header = parse_transaction(tx, doc.id);
  check_policy(tx, request.header);
  request.channel = Parsed<int>::from([&tx] { return parse_tx_channel(tx); });
  request.preview = Parsed<bool>::from([&tx] { return get_bool_or(tx, "preview", false); });
  return request;
}

template <typename Build> Reply committed(Json &receipt, Build &&build) noexcept {
  try {
    if (EDITOR_FAULT("reply.build") == fault::Action::Fail) {
      throw std::bad_alloc();
    }
    return Reply{build(), {}};
  } catch (...) {
  }
  Reply minimal;
  minimal.result = std::move(receipt);
  return minimal;
}

Json step_json(const Document &doc, const StepReceipt &step) {
  return Json{{"transaction_id", step.transaction_id},
              {"revision", step.revision},
              {"journal_id", step.journal_id},
              {"affected", affected_json(step.affected)},
              {"snapshot", snapshot_json(doc)}};
}

Json source_json(const Document &doc) {
  if (!doc.source.set) {
    return nullptr;
  }
  return Json{{doc.source.snapshot ? "snapshot" : "step", doc.source.index}};
}

Json memory_json(const HistoryMemory &m) {
  return Json{{"history_bytes", m.history_bytes},   {"budget_bytes", m.budget_bytes},
              {"budget_from", m.budget_from},       {"snapshot_bytes", m.snapshot_bytes},
              {"document_bytes", m.document_bytes}, {"physical_bytes", m.physical_bytes}};
}

Json precision_json(const std::vector<PrecisionNote> &notes) {
  Json out = Json::array();
  for (const PrecisionNote &n : notes) {
    out.push_back(Json{{"op", n.op}, {"when", n.when}, {"loss", n.loss}});
  }
  return out;
}

Json entry_json(const HistoryEntry &e) {
  return Json{{"transaction_id", e.transaction_id},
              {"label", e.label},
              {"revision", e.revision},
              {"origin", e.origin},
              {"precision", precision_json(e.precision)}};
}

}

Reply edit_validate(Kernel &k, const Json &p, const InFrame &in) {
  Document &doc = document_of(k, p);
  const TxRequest tx = transaction_of(doc, p);
  return {Json{{"warnings", k.validate(doc, tx, in.binary)}}, {}};
}

JobWork edit_commit(Kernel &k, const Json &p, const InFrame &in) {
  Document &doc = document_of(k, p);
  const TxRequest tx = transaction_of(doc, p);
  auto job = std::make_shared<CommitJob>(k.begin_commit(doc, tx, in.binary));
  return {[&k, job](Interrupt *interrupt) { k.run_commit(*job, interrupt); },
          [&k, job] {
            const CommitReceipt receipt = k.finish_commit(*job);
            return committed(job->receipt, [&] {
              return Json{{"transaction_id", receipt.transaction_id},
                          {"amended", receipt.amended},
                          {"history_trimmed", receipt.trimmed},
                          {"revision", receipt.revision},
                          {"journal_id", receipt.journal_id},
                          {"affected", affected_json(job->affected)},
                          {"precision", precision_json(job->outcome.precision)},
                          {"snapshot", snapshot_json(*job->doc)}};
            });
          }};
}

Reply edit_undo(Kernel &k, const Json &p, const InFrame &) {
  Document &doc = document_of(k, p);
  StepReceipt step = k.undo(doc, get_int(p, "expected_revision"));
  return committed(step.receipt, [&] { return step_json(doc, step); });
}

Reply edit_redo(Kernel &k, const Json &p, const InFrame &) {
  Document &doc = document_of(k, p);
  StepReceipt step = k.redo(doc, get_int(p, "expected_revision"));
  return committed(step.receipt, [&] { return step_json(doc, step); });
}

Reply edit_preview_drop(Kernel &k, const Json &p, const InFrame &) {
  Document &doc = document_of(k, p);
  const std::string tx = get_string(p, "transaction_id");
  StepReceipt step =
      k.drop_preview(doc, tx, Parsed<std::int64_t>::from([&p] { return get_int(p, "expected_revision"); }));
  return committed(step.receipt, [&] { return step_json(doc, step); });
}

Reply edit_preview_keep(Kernel &k, const Json &p, const InFrame &) {
  Document &doc = document_of(k, p);
  const bool kept = k.keep_preview(doc, Parsed<std::string>::from([&p] { return get_string(p, "transaction_id"); }));
  return {Json{{"kept", kept}}, {}};
}

Reply history_list(Kernel &k, const Json &p, const InFrame &) {
  Document &doc = document_of(k, p);
  Json entries = Json::array();
  for (const HistoryEntry &e : doc.history) {
    entries.push_back(entry_json(e));
  }
  Json snapshots = Json::array();
  for (std::size_t i = 0; i < doc.snapshots.size(); ++i) {
    snapshots.push_back(Json{{"index", i}, {"name", doc.snapshots[i].first}});
  }
  Json out{{"entries", std::move(entries)}, {"cursor", doc.cursor}, {"snapshots", std::move(snapshots)}};
  if (!doc.preview_tx.empty() && doc.cursor > 0 && doc.history[doc.cursor - 1].transaction_id == doc.preview_tx) {
    Json parked = Json::array();
    for (const HistoryEntry &e : doc.preview_redo) {
      parked.push_back(entry_json(e));
    }
    out["preview"] = Json{{"transaction_id", doc.preview_tx}, {"parked", std::move(parked)}};
  }
  out["source"] = source_json(doc);
  out["memory"] = memory_json(k.history().memory(doc));
  return {std::move(out), {}};
}

Reply history_snapshot(Kernel &k, const Json &p, const InFrame &in) {
  Document &doc = document_of(k, p);
  k.history().take_snapshot(doc, Parsed<std::string>::from([&p] { return get_string_or(p, "name", ""); }));
  return history_list(k, p, in);
}

Reply history_configure(Kernel &k, const Json &p, const InFrame &) {
  const bool for_doc = has_field(p, "document_id");
  const bool limit = has_field(p, "limit");
  const bool budget = has_field(p, "budget_bytes");
  const bool step = has_field(p, "source_step");
  const bool snap = has_field(p, "source_snapshot");
  if (!limit && !budget && !step && !snap) {
    fail(StatusCode::InvalidArgument, "history.configure needs limit, budget_bytes, source_step or source_snapshot");
  }
  if ((step || snap) && !for_doc) {
    fail(StatusCode::InvalidArgument, "source_step and source_snapshot need document_id");
  }
  if (step && snap) {
    fail(StatusCode::InvalidArgument, "give either source_step or source_snapshot, not both");
  }
  if (limit && for_doc) {
    fail(StatusCode::InvalidArgument, "limit applies to every document; send it without document_id");
  }
  Document *target = for_doc ? &document_of(k, p) : nullptr;
  HistorySettings settings;
  if (limit) {
    settings.limit = static_cast<std::size_t>(get_int_in(p, "limit", 1, 1000));
  }
  if (budget) {
    settings.budget = static_cast<std::uint64_t>(get_int_in(p, "budget_bytes", 0, std::int64_t{1} << 50));
  }
  if (step) {
    const std::int64_t at = get_int_in(p, "source_step", 0, std::int64_t{1} << 30);
    if (static_cast<std::uint64_t>(at) > target->history.size()) {
      fail(StatusCode::InvalidArgument, "source_step " + std::to_string(at) + " is not a History step");
    }
    settings.source = HistorySource{true, false, static_cast<std::size_t>(at)};
  } else if (snap) {
    const std::int64_t at = get_int_in(p, "source_snapshot", 0, 63);
    if (static_cast<std::uint64_t>(at) >= target->snapshots.size()) {
      fail(StatusCode::InvalidArgument, "snapshot " + std::to_string(at) + " does not exist");
    }
    settings.source = HistorySource{true, true, static_cast<std::size_t>(at)};
  }
  const HistoryLimits limits = k.history().configure(k.documents(), target, settings);
  Json out{{"limit", limits.limit},
           {"budget_bytes", limits.budget_bytes},
           {"automatic_budget_bytes", limits.automatic_budget_bytes}};
  if (target) {
    out["source"] = source_json(*target);
    out["memory"] = memory_json(k.history().memory(*target));
  }
  return {std::move(out), {}};
}

Reply history_purge(Kernel &k, const Json &p, const InFrame &) {
  Document &doc = document_of(k, p);
  const HistoryPurge purge = k.purge_history(doc);
  return {Json{{"purged", purge.purged}, {"freed_bytes", purge.freed_bytes}, {"source", source_json(doc)}}, {}};
}

}
}
