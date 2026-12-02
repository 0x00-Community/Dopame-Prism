#include "service_env.hpp"

#include "editor/document/kernel/transaction.hpp"

#include <algorithm>
#include <set>

using namespace service_env;

namespace {

constexpr std::size_t kIncompleteCeiling = 0;

std::string message_of(const Call &c) {
  return c.response.contains("error") ? c.response["error"].value("message", std::string()) : std::string();
}

}

TEST(unknown_argument_keys_are_rejected_by_name) {
  Env env;
  const Json snap = env.create(16, 16);
  const std::string doc = snap["document_id"];
  const std::uint64_t rev = snap["revision"];
  const std::string layer = snap["nodes"][0]["id"];

  Call typo = env.commit(doc, rev,
                         {{{"op", "layer.opacity.set"},
                           {"target_id", layer},
                           {"args", {{"opacity", 0.5}, {"opacitty", 0.4}}}}});
  CHECK_EQ(typo.code(), std::string("INVALID_ARGUMENT"));
  CHECK(message_of(typo).find("args.opacitty: unknown key") != std::string::npos);
  CHECK(message_of(typo).find("expected one of opacity") != std::string::npos);
  CHECK_EQ(env.snapshot(doc)["revision"].get<std::uint64_t>(), rev);

  Call none = env.commit(doc, rev, {{{"op", "selection.clear"}, {"target_id", ""}, {"args", {{"all", true}}}}});
  CHECK_EQ(none.code(), std::string("INVALID_ARGUMENT"));
  CHECK(message_of(none).find("this takes no keys") != std::string::npos);

  Call outer = env.commit(
      doc, rev,
      {{{"op", "layer.opacity.set"}, {"target_id", layer}, {"target", layer}, {"args", {{"opacity", 0.5}}}}});
  CHECK_EQ(outer.code(), std::string("INVALID_ARGUMENT"));
  CHECK(message_of(outer).find("operation.target: unknown key") != std::string::npos);

  Call checked = env.validate(doc, rev, {{{"op", "filter.apply"},
                                          {"target_id", layer},
                                          {"args", {{"kind", "gaussian_blur"}, {"radiu", 2}}}}});
  CHECK_EQ(checked.code(), std::string("INVALID_ARGUMENT"));
  CHECK(message_of(checked).find("args.radiu: unknown key") != std::string::npos);
  CHECK_EQ(env.snapshot(doc)["revision"].get<std::uint64_t>(), rev);

  Call fine = env.commit(doc, rev,
                         {{{"op", "layer.opacity.set"}, {"target_id", layer}, {"args", {{"opacity", 0.5}}}}});
  CHECK(fine.ok());
}

TEST(every_op_declares_its_argument_keys) {
  const std::vector<std::string> &ops = supported_ops();
  const std::set<std::string> registered(ops.begin(), ops.end());
  const std::vector<std::string> &incomplete = incomplete_arg_ops();
  const std::set<std::string> open(incomplete.begin(), incomplete.end());
  for (const std::string &name : ops) {
    const bool listed = op_arg_keys(name) != nullptr;
    if (listed == (open.count(name) != 0)) {
      std::fprintf(stderr, "  op %s must have a key list or be on the incomplete list, not both\n", name.c_str());
    }
    CHECK(listed != (open.count(name) != 0));
  }
  for (const std::string &name : incomplete) {
    if (!registered.count(name) || op_arg_keys(name)) {
      std::fprintf(stderr, "  incomplete entry %s is no longer needed\n", name.c_str());
    }
    CHECK(registered.count(name) != 0);
    CHECK(op_arg_keys(name) == nullptr);
  }
  CHECK_EQ(open.size(), incomplete.size());
  CHECK(incomplete.size() <= kIncompleteCeiling);
}
