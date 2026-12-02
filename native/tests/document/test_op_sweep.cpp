#include "service_env.hpp"

#include "editor/document/kernel/transaction.hpp"

#include <chrono>
#include <algorithm>
#include <cmath>
#include <set>

using namespace service_env;

namespace {

struct Sandbox {
  std::string doc;
  std::string layer;
  std::uint64_t rev = 0;
};

bool sandbox(Env &env, Sandbox &s) {
  const Json snap = env.create(64, 48);
  s.doc = snap["document_id"];
  s.rev = snap["revision"];
  Call made = env.commit(s.doc, s.rev,
                         Json::array({{{"op", "layer.create"}, {"args", {{"name", "Top"}, {"fill", {200, 40, 40, 255}}}}},
                                      {{"op", "selection.set"},
                                       {"args",
                                        {{"mode", "replace"},
                                         {"shape", {{"kind", "rect"}, {"x", 8}, {"y", 8}, {"w", 30}, {"h", 20}}},
                                         {"antialias", false},
                                         {"feather", 0}}}}}));
  if (!made.ok()) {
    return false;
  }
  s.rev = made.result()["revision"];
  const Json nodes = env.snapshot(s.doc)["nodes"];
  s.layer = nodes[nodes.size() - 1]["id"];
  return true;
}

Json fill_keys(const std::vector<const char *> &keys, const Json &value) {
  Json args = Json::object();
  for (const char *k : keys) {
    args[k] = value;
  }
  return args;
}

std::vector<std::pair<std::string, Json>> adversarial(const std::vector<const char *> &keys) {
  Json huge = Json::array();
  for (int i = 0; i < 70000; ++i) {
    huge.push_back(i % 7);
  }
  return {
      {"missing", Json::object()},
      {"wrong type", fill_keys(keys, Json::object({{"x", true}}))},
      {"negative", fill_keys(keys, -1)},
      {"1e9", fill_keys(keys, 1e9)},
      {"-1e9", fill_keys(keys, -1e9)},
      {"huge array", fill_keys(keys, huge)},
      {"empty string", fill_keys(keys, "")},
      {"true", fill_keys(keys, true)},
  };
}

std::vector<std::string> enum_names(const std::string &message, const char *key) {
  const std::string marker = std::string(key) + " must be ";
  const std::size_t at = message.find(marker);
  std::vector<std::string> out;
  if (at == std::string::npos) {
    return out;
  }
  std::string list = message.substr(at + marker.size());
  for (char &ch : list) {
    if (ch == '"' || ch == ',') {
      ch = ' ';
    }
  }
  std::size_t pos = 0;
  while (pos < list.size()) {
    const std::size_t end = std::min(list.find(' ', pos), list.size());
    const std::string word = list.substr(pos, end - pos);
    pos = end + 1;
    if (word.empty() || word == "or") {
      continue;
    }
    if (word.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos) {
      return {};
    }
    out.push_back(word);
  }
  return out;
}

const std::set<std::string> kCodes = {"INVALID_ARGUMENT", "NOT_FOUND", "REVISION_CONFLICT", "PERMISSION_DENIED",
                                      "OUT_OF_BUDGET",    "UNSUPPORTED", "INTERRUPTED",     "DEADLINE_EXCEEDED"};

}

TEST(every_op_survives_adversarial_arguments) {
  const std::vector<std::uint8_t> bin(4096, 7);
  double slowest = 0;
  std::string slowest_case;
  int calls = 0;
  for (const std::string &name : supported_ops()) {
    const std::vector<const char *> *declared = op_arg_keys(name);
    const std::vector<const char *> keys = declared ? *declared : std::vector<const char *>{};
    Env env;
    Sandbox s;
    REQUIRE(sandbox(env, s));
    for (const auto &[label, args] : adversarial(keys)) {
      const Json op{{"op", name}, {"target_id", s.layer}, {"args", args}};
      const auto t0 = std::chrono::steady_clock::now();
      Call c = env.commit(s.doc, s.rev, Json::array({op}), Json::object(),
                          is_binary_op(name) ? bin : std::vector<std::uint8_t>{});
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      ++calls;
      if (ms > slowest) {
        slowest = ms;
        slowest_case = name + " / " + label;
      }
      const std::string where = name + " / " + label;
      const bool answered = c.response.contains("ok") && c.response["ok"].is_boolean();
      if (!answered) {
        std::fprintf(stderr, "  %s: no status\n", where.c_str());
      }
      CHECK(answered);
      if (c.ok()) {
        s.rev = c.result()["revision"];
        continue;
      }
      if (!kCodes.count(c.code())) {
        std::fprintf(stderr, "  %s: %s %s\n", where.c_str(), c.code().c_str(), c.response.dump().substr(0, 300).c_str());
      }
      CHECK(kCodes.count(c.code()) != 0);
      const std::uint64_t now = env.snapshot(s.doc)["revision"];
      if (now != s.rev) {
        std::fprintf(stderr, "  %s: failed but moved the revision\n", where.c_str());
      }
      CHECK_EQ(now, s.rev);
    }
    const Document *doc = env.kernel.documents().get(s.doc);
    REQUIRE(doc != nullptr);
    std::vector<BinarySlice> slices{BinarySlice{bin.data(), bin.size()}};
    auto direct = [&](const Json &args, const std::string &label) {
      std::uint64_t next_id = 1000;
      const Json ops = Json::array({{{"op", name}, {"target_id", s.layer}, {"args", args}}});
      ++calls;
      try {
        (void)apply_operations(*doc, ops, slices, next_id, env.pool, env.kernel.typeset());
        return std::string();
      } catch (const Error &e) {
        if (e.code() == StatusCode::InternalError) {
          std::fprintf(stderr, "  %s / %s: internal error %s\n", name.c_str(), label.c_str(), e.what());
        }
        CHECK(e.code() != StatusCode::InternalError);
        return std::string(e.what());
      }
    };
    for (const Json &bad : {Json(std::nan("")), Json(HUGE_VAL), Json(-HUGE_VAL)}) {
      direct(fill_keys(keys, bad), std::to_string(bad.get<double>()));
    }
    for (const char *key : keys) {
      for (const std::string &choice : enum_names(direct(Json{{key, "\x01"}}, key), key)) {
        for (const Json &bad : {Json(std::nan("")), Json(1e9), Json(-1), Json(""), Json(true)}) {
          Json args = fill_keys(keys, bad);
          args[key] = choice;
          direct(args, std::string(key) + "=" + choice + " / " + bad.dump());
        }
      }
    }
  }
  std::fprintf(stderr, "  %d calls over %zu ops, slowest %.0f ms (%s)\n", calls, supported_ops().size(), slowest,
               slowest_case.c_str());
  CHECK(slowest < 10000.0);
}
