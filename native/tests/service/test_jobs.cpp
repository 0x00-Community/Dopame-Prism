#include "harness.hpp"
#include "service_env.hpp"

#include "editor/scheduler/interrupt.hpp"
#include "editor/worker/methods.hpp"

#include <atomic>
#include <set>
#include <thread>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

struct Jobs {
  Env env;
  ThreadPool read_pool{2};
  std::vector<Json> replies;
  Dispatcher dispatcher{env.service, &read_pool,
                        [this](OutFrame &&out) { replies.push_back(Json::parse(out.json)); }, nullptr};
  int counter = 0;

  std::string submit(const std::string &method, const Json &payload, const std::string &key = "") {
    const std::string id = "q" + std::to_string(++counter);
    Json req{{"protocol_version", "1.0"}, {"request_id", id}, {"method", method}, {"payload", payload}};
    if (!key.empty()) {
      req["idempotency_key"] = key;
    }
    InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    dispatcher.submit(std::move(in));
    return id;
  }

  std::string commit(const std::string &doc, std::uint64_t rev, const std::string &tx_id, const Json &ops,
                     const std::string &key = "") {
    Json tx{{"schema_version", "1.0"},
            {"transaction_id", tx_id},
            {"document_id", doc},
            {"expected_revision", rev},
            {"origin", "human"},
            {"label", tx_id},
            {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
            {"operations", ops}};
    return submit("edit.commit", {{"document_id", doc}, {"transaction", tx}}, key);
  }

  const Json *reply(const std::string &id) const {
    for (const Json &r : replies) {
      if (r["request_id"] == id) {
        return &r;
      }
    }
    return nullptr;
  }

  std::size_t position(const std::string &id) const {
    for (std::size_t i = 0; i < replies.size(); ++i) {
      if (replies[i]["request_id"] == id) {
        return i;
      }
    }
    return replies.size();
  }
};

Json noise(const std::string &layer) {
  return Json::array({{{"op", "filter.apply"},
                       {"target_id", layer},
                       {"args", {{"kind", "add_noise"}, {"amount", 0.4}, {"distribution", "uniform"}, {"seed", 7}}}}});
}

Json radial(const std::string &layer) {
  return Json::array(
      {{{"op", "filter.apply"},
        {"target_id", layer},
        {"args", {{"kind", "radial_blur"}, {"amount", 100}, {"method", "zoom"}, {"quality", "best"}}}}});
}

std::string noisy_document(Jobs &j, int w, int h, std::string &layer) {
  Json snap = j.env.create(w, h);
  const std::string doc = snap["document_id"];
  layer = snap["nodes"][0]["id"];
  CHECK(j.env.commit(doc, 0, noise(layer)).ok());
  return doc;
}

}

TEST(jobs_serve_a_read_while_a_commit_runs_and_install_it_with_the_next_revision) {
  Jobs j;
  std::string layer;
  const std::string doc = noisy_document(j, 1024, 768, layer);
  const std::vector<std::uint8_t> before = j.env.read_layer(doc, layer);
  const std::string long_id = j.commit(doc, 1, "tx-long", radial(layer));
  CHECK(j.dispatcher.running());
  const std::string read_id =
      j.submit("layer.read", {{"document_id", doc},
                              {"layer_id", layer},
                              {"rect", {{"x", 0}, {"y", 0}, {"w", 256}, {"h", 256}}}});
  const std::string snap_id = j.submit("document.snapshot", {{"document_id", doc}});
  REQUIRE(j.reply(read_id) != nullptr);
  CHECK(j.reply(long_id) == nullptr);
  CHECK((*j.reply(read_id))["ok"].get<bool>());
  CHECK_EQ((*j.reply(snap_id))["result"]["revision"].get<int>(), 1);
  j.dispatcher.drain();
  const Json *done = j.reply(long_id);
  REQUIRE(done != nullptr);
  CHECK((*done)["ok"].get<bool>());
  CHECK_EQ((*done)["result"]["revision"].get<int>(), 2);
  CHECK_EQ((*done)["result"]["snapshot"]["revision"].get<int>(), 2);
  CHECK(j.position(read_id) < j.position(long_id));
  CHECK_EQ(j.env.snapshot(doc)["revision"].get<int>(), 2);
  CHECK(j.env.read_layer(doc, layer) != before);
  CHECK_EQ(j.env.journal_lines(doc), std::size_t{3});
}

TEST(jobs_keep_two_commits_in_order_behind_the_running_one) {
  Jobs j;
  std::string layer;
  const std::string doc = noisy_document(j, 1024, 768, layer);
  const std::string a = j.commit(doc, 1, "tx-a", radial(layer));
  const std::string b = j.commit(doc, 2, "tx-b", noise(layer));
  const std::string undo = j.submit("edit.undo", {{"document_id", doc}, {"expected_revision", 3}});
  CHECK_EQ(j.dispatcher.waiting(), std::size_t{2});
  const std::string read_id = j.submit("history.list", {{"document_id", doc}});
  CHECK_EQ((*j.reply(read_id))["result"]["entries"].size(), std::size_t{1});
  j.dispatcher.drain();
  REQUIRE(j.reply(a) && j.reply(b) && j.reply(undo));
  CHECK_EQ((*j.reply(a))["result"]["revision"].get<int>(), 2);
  CHECK_EQ((*j.reply(b))["result"]["revision"].get<int>(), 3);
  CHECK_EQ((*j.reply(undo))["result"]["revision"].get<int>(), 4);
  CHECK(j.position(a) < j.position(b));
  CHECK(j.position(b) < j.position(undo));
  Json history = j.env.call("history.list", {{"document_id", doc}}).result();
  REQUIRE(history["entries"].size() == 3);
  CHECK_EQ(history["entries"][1]["transaction_id"].get<std::string>(), std::string("tx-a"));
  CHECK_EQ(history["entries"][2]["transaction_id"].get<std::string>(), std::string("tx-b"));
  CHECK_EQ(history["cursor"].get<int>(), 2);
}

TEST(jobs_cancel_a_running_commit_and_leave_state_and_journal_alone) {
  Jobs j;
  std::string layer;
  const std::string doc = noisy_document(j, 2048, 1536, layer);
  const std::vector<std::uint8_t> before = j.env.read_layer(doc, layer);
  const std::size_t lines = j.env.journal_lines(doc);
  const auto t0 = std::chrono::steady_clock::now();
  const std::string long_id = j.commit(doc, 1, "tx-cancel", radial(layer));
  const std::string cancel_id = j.submit("job.cancel", {{"transaction_id", "tx-cancel"}});
  REQUIRE(j.reply(cancel_id) != nullptr);
  CHECK((*j.reply(cancel_id))["result"]["cancelled"].get<bool>());
  CHECK_EQ((*j.reply(cancel_id))["result"]["state"].get<std::string>(), std::string("running"));
  j.dispatcher.drain();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  const Json *done = j.reply(long_id);
  REQUIRE(done != nullptr);
  CHECK(!(*done)["ok"].get<bool>());
  CHECK_EQ((*done)["error"]["code"].get<std::string>(), std::string("CANCELLED"));
  CHECK(!(*done)["error"]["retryable"].get<bool>());
  CHECK(ms < 1000.0);
  CHECK_EQ(j.env.snapshot(doc)["revision"].get<int>(), 1);
  CHECK(j.env.read_layer(doc, layer) == before);
  CHECK_EQ(j.env.journal_lines(doc), lines);
  CHECK_EQ(j.env.call("history.list", {{"document_id", doc}}).result()["entries"].size(), std::size_t{1});
  Call again = j.env.commit(doc, 1, noise(layer));
  CHECK(again.ok());
  CHECK_EQ(again.result()["revision"].get<int>(), 2);
}

TEST(jobs_cancel_a_waiting_commit_before_it_starts) {
  Jobs j;
  std::string layer;
  const std::string doc = noisy_document(j, 1024, 768, layer);
  const std::string a = j.commit(doc, 1, "tx-a", radial(layer));
  const std::string b = j.commit(doc, 2, "tx-b", noise(layer));
  const std::string cancel_id = j.submit("job.cancel", {{"job_id", b}});
  REQUIRE(j.reply(b) != nullptr);
  CHECK_EQ((*j.reply(b))["error"]["code"].get<std::string>(), std::string("CANCELLED"));
  CHECK_EQ((*j.reply(cancel_id))["result"]["state"].get<std::string>(), std::string("waiting"));
  CHECK_EQ(j.dispatcher.waiting(), std::size_t{0});
  j.dispatcher.drain();
  CHECK((*j.reply(a))["ok"].get<bool>());
  CHECK_EQ(j.env.snapshot(doc)["revision"].get<int>(), 2);
  const std::string none = j.submit("job.cancel", {{"transaction_id", "tx-missing"}});
  CHECK(!(*j.reply(none))["result"]["cancelled"].get<bool>());
  const std::string bad = j.submit("job.cancel", Json::object());
  CHECK_EQ((*j.reply(bad))["error"]["code"].get<std::string>(), std::string("INVALID_ARGUMENT"));
}

TEST(job_progress_reports_the_running_commit_and_idle_afterwards) {
  Jobs j;
  std::string layer;
  const std::string doc = noisy_document(j, 2048, 1536, layer);
  const std::string idle = j.submit("job.progress", Json::object());
  CHECK(!(*j.reply(idle))["result"]["running"].get<bool>());
  const std::string long_id = j.commit(doc, 1, "tx-progress", radial(layer));
  const std::string poll = j.submit("job.progress", Json::object());
  REQUIRE(j.reply(poll) != nullptr);
  const Json &r = (*j.reply(poll))["result"];
  CHECK(r["running"].get<bool>());
  CHECK_EQ(r["job_id"].get<std::string>(), long_id);
  CHECK_EQ(r["transaction_id"].get<std::string>(), std::string("tx-progress"));
  CHECK(r["progress"].get<double>() >= 0.0 && r["progress"].get<double>() <= 1.0);
  CHECK(r["stage"].is_string());
  j.dispatcher.drain();
  CHECK((*j.reply(long_id))["ok"].get<bool>());
  const std::string after = j.submit("job.progress", Json::object());
  CHECK(!(*j.reply(after))["result"]["running"].get<bool>());
}

TEST(interrupt_progress_reaches_the_scoped_interrupt_only) {
  Interrupt::progress(0.5, "nobody");
  Interrupt interrupt;
  CHECK(interrupt.stage() == nullptr);
  {
    InterruptScope scope(&interrupt);
    Interrupt::progress(0.25, "matching");
    CHECK_EQ(interrupt.fraction(), 0.25);
    CHECK(std::string(interrupt.stage()) == "matching");
    Interrupt::progress(1.7, nullptr);
    CHECK_EQ(interrupt.fraction(), 1.0);
    CHECK(std::string(interrupt.stage()) == "matching");
  }
  Interrupt::progress(0.0, "after");
  CHECK_EQ(interrupt.fraction(), 1.0);
}

TEST(jobs_kernel_commit_with_a_raised_interrupt_changes_nothing) {
  Env env;
  Json snap = env.create(512, 512);
  const std::string doc = snap["document_id"];
  const std::string layer = snap["nodes"][0]["id"];
  const std::size_t lines = env.journal_lines(doc);
  Json tx{{"schema_version", "1.0"},
          {"transaction_id", "tx-k"},
          {"document_id", doc},
          {"expected_revision", 0},
          {"origin", "human"},
          {"label", "k"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations", noise(layer)}};
  const Json payload{{"document_id", doc}, {"transaction", tx}};
  const InFrame none;
  JobWork job = methods::edit_commit(env.kernel, payload, none);
  Interrupt interrupt;
  interrupt.request();
  bool cancelled = false;
  try {
    job.run(&interrupt);
  } catch (const Error &e) {
    cancelled = e.code() == StatusCode::Cancelled;
  }
  CHECK(cancelled);
  CHECK_EQ(env.snapshot(doc)["revision"].get<int>(), 0);
  CHECK_EQ(env.journal_lines(doc), lines);
}

TEST(thread_pool_stops_handing_out_items_once_interrupted) {
  ThreadPool pool(4);
  Interrupt interrupt;
  std::atomic<int> ran{0};
  bool cancelled = false;
  try {
    InterruptScope scope(&interrupt);
    pool.parallel_for(100000, [&](std::size_t i) {
      ++ran;
      if (i == 10) {
        interrupt.request();
      }
      CHECK(Interrupt::current() == &interrupt);
    });
  } catch (const Error &e) {
    cancelled = e.code() == StatusCode::Cancelled;
  }
  CHECK(cancelled);
  CHECK(ran.load() < 1000);
  CHECK(Interrupt::current() == nullptr);
  std::atomic<int> after{0};
  pool.parallel_for(100, [&](std::size_t) { ++after; });
  CHECK_EQ(after.load(), 100);
}

TEST(thread_pool_redirect_sends_work_to_the_other_pool_or_runs_it_serially) {
  ThreadPool pool(4);
  std::set<std::thread::id> seen;
  std::mutex mutex;
  {
    ThreadPool::Redirect redirect(nullptr);
    pool.parallel_for(64, [&](std::size_t) {
      std::lock_guard<std::mutex> lock(mutex);
      seen.insert(std::this_thread::get_id());
    });
  }
  CHECK_EQ(seen.size(), std::size_t{1});
  CHECK(seen.count(std::this_thread::get_id()) == 1);
  ThreadPool other(2);
  std::atomic<int> count{0};
  {
    ThreadPool::Redirect redirect(&other);
    pool.parallel_for(64, [&](std::size_t) { ++count; });
  }
  CHECK_EQ(count.load(), 64);
}

TEST(jobs_report_a_running_commit_in_progress_and_answer_its_duplicate_once) {
  Jobs j;
  std::string layer;
  const std::string doc = noisy_document(j, 1024, 768, layer);
  const std::string first = j.commit(doc, 1, "tx-long", radial(layer), "tx-long");
  CHECK(j.dispatcher.running());
  const std::string asked = j.submit("request.status", {{"idempotency_key", "tx-long"}});
  const std::string duplicate = j.commit(doc, 1, "tx-long", radial(layer), "tx-long");
  const std::string waiting = j.submit("request.status", {{"idempotency_key", "tx-long"}});
  const std::string other = j.submit("request.status", {{"idempotency_key", "tx-other"}});
  REQUIRE(j.reply(asked) && j.reply(waiting) && j.reply(other));
  CHECK_EQ((*j.reply(asked))["result"]["status"].get<std::string>(), std::string("in_progress"));
  CHECK_EQ((*j.reply(waiting))["result"]["status"].get<std::string>(), std::string("in_progress"));
  CHECK_EQ((*j.reply(other))["result"]["status"].get<std::string>(), std::string("unknown"));
  CHECK(j.reply(first) == nullptr);
  j.dispatcher.drain();
  REQUIRE(j.reply(first) && j.reply(duplicate));
  CHECK_EQ((*j.reply(first))["result"]["revision"].get<int>(), 2);
  CHECK((*j.reply(duplicate))["replayed"].get<bool>());
  CHECK_EQ((*j.reply(duplicate))["result"]["revision"].get<int>(), 2);
  CHECK_EQ(j.env.snapshot(doc)["revision"].get<int>(), 2);
  const std::string after = j.submit("request.status", {{"idempotency_key", "tx-long"}});
  REQUIRE(j.reply(after) != nullptr);
  const Json status = (*j.reply(after))["result"];
  CHECK_EQ(status["status"].get<std::string>(), std::string("committed"));
  CHECK_EQ(status["revision"].get<int>(), 2);
  CHECK_EQ(status["method"].get<std::string>(), std::string("edit.commit"));
}

TEST(jobs_cancel_waiting_keyed_requests_while_an_export_writes_its_asset) {
  // job.cancel answers on the main thread while the export job adds its output to the asset store: refusing a
  // waiting request reads only its envelope, never the store (run under -fsanitize=thread, docs/native.md §6.120).
  Jobs j;
  std::string layer;
  const std::string doc = noisy_document(j, 2048, 1536, layer);
  const std::vector<std::uint8_t> bytes(4096, 9);
  const std::string asset = j.env.assets.put("in.raw", "application/octet-stream", bytes.data(), bytes.size()).id;
  const std::string exporting = j.submit("document.export", {{"document_id", doc}, {"format", "psd"}});
  CHECK(j.dispatcher.running());
  std::vector<std::string> waiting;
  for (int i = 0; i < 32; ++i) {
    waiting.push_back(j.submit("document.open", {{"asset_id", asset}}, "open-" + std::to_string(i)));
    (void)j.submit("job.cancel", {{"job_id", waiting.back()}});
    (void)j.submit("request.status", {{"idempotency_key", "open-" + std::to_string(i)}});
  }
  j.dispatcher.drain();
  REQUIRE(j.reply(exporting) != nullptr);
  CHECK((*j.reply(exporting))["ok"].get<bool>());
  for (const std::string &id : waiting) {
    REQUIRE(j.reply(id) != nullptr);
    CHECK_EQ((*j.reply(id))["error"]["code"].get<std::string>(), std::string("CANCELLED"));
  }
  CHECK_EQ(j.env.service.open_slots(), static_cast<std::size_t>(0));
}
