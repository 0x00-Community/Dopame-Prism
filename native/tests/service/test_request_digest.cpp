// The canonical request digest, version 2 (M458, docs/native.md §6.120).

#include "harness.hpp"

#include "editor/base/json_types.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/worker/request_digest.hpp"

#include <map>
#include <string>
#include <vector>

using namespace editor;

namespace {

const std::map<std::string, AssetIdentity> g_none;

std::string digest_of(const std::string &request, const std::string &method = "edit.commit",
                      const std::map<std::string, AssetIdentity> &assets = g_none) {
  const AssetLookup lookup = [&](const std::string &lease, AssetIdentity &id) {
    auto it = assets.find(lease);
    if (it == assets.end()) {
      return false;
    }
    id = it->second;
    return true;
  };
  const CanonicalRequest c = canonical_request(request, method, lookup);
  if (!c.ok()) {
    return "error: " + c.error;
  }
  return request_digest(method, c.payload, 0, "");
}

std::string wrap(const std::string &payload) {
  return R"({"protocol_version":"1.0","request_id":"r1","method":"edit.commit","idempotency_key":"k","payload":)" +
         payload + "}";
}

std::string sha(char c) { return std::string(64, c); }

}

TEST(request_digest_ignores_name_order_and_number_spelling) {
  const std::string a = digest_of(wrap(R"({"a":1,"b":{"x":[1,2],"y":"s"}})"));
  CHECK_EQ(digest_of(wrap(R"({"b":{"y":"s","x":[1,2]},"a":1})")), a);
  CHECK_EQ(digest_of(wrap(R"({"a":1.0,"b":{"x":[1e0,20e-1],"y":"s"}})")), a);
  CHECK_EQ(digest_of(wrap(R"({"a":10E-1,"b":{"x":[0.1e1,2.000],"y":"s"}})")), a);
  CHECK(digest_of(wrap(R"({"a":1,"b":{"x":[2,1],"y":"s"}})")) != a);
  CHECK(digest_of(wrap(R"({"a":"1","b":{"x":[1,2],"y":"s"}})")) != a);
  CHECK(digest_of(wrap(R"({"a":true,"b":{"x":[1,2],"y":"s"}})")) != a);
  CHECK(digest_of(wrap(R"({"a":1,"b":{"x":[1,2],"y":"s"},"c":null})")) != a);
  // The envelope outside payload and the target fields are not part of it.
  CHECK_EQ(digest_of(R"({"request_id":"other","payload":{"a":1,"b":{"x":[1,2],"y":"s"}},"trace_id":"t"})"), a);
  CHECK_EQ(digest_of(wrap(R"({"document_id":"D7","a":1,"b":{"x":[1,2],"y":"s"}})")), a);
}

TEST(request_digest_keeps_large_integers_exact_and_zero_signless) {
  CHECK(digest_of(wrap(R"({"n":9007199254740993})")) != digest_of(wrap(R"({"n":9007199254740992})")));
  CHECK(digest_of(wrap(R"({"n":18446744073709551616})")) != digest_of(wrap(R"({"n":18446744073709551617})")));
  CHECK_EQ(digest_of(wrap(R"({"n":123456789012345678901234567890})")),
           digest_of(wrap(R"({"n":1.23456789012345678901234567890e29})")));
  CHECK_EQ(digest_of(wrap(R"({"n":0})")), digest_of(wrap(R"({"n":-0.0})")));
  CHECK(digest_of(wrap(R"({"n":0.1})")) != digest_of(wrap(R"({"n":0.10000000000000001})")));
  std::string out;
  CHECK(canonical_number("-12.500e+3", out) && out == "-125e2");
  CHECK(canonical_number("0.0001", out) && out == "1e-4");
  CHECK(!canonical_number("1e9999999999", out));
  CHECK(!canonical_number("01", out));
}

TEST(request_digest_has_no_structural_collisions) {
  // Delimiters inside names or values cannot make two different requests encode alike.
  CHECK(digest_of(wrap(R"({"a":"b\nc"})")) != digest_of(wrap(R"({"a\nb":"c"})")));
  CHECK(digest_of(wrap(R"({"a":["b","c"]})")) != digest_of(wrap(R"({"a":["bc"]})")));
  CHECK(digest_of(wrap(R"({"a":{"b":"c"}})")) != digest_of(wrap(R"({"a":"{\"b\":\"c\"}"})")));
  CHECK(digest_of(wrap(R"({"transaction":{"x":1,"y":2}})")) != digest_of(wrap(R"({"transaction":{"x":12}})")));
  CHECK(digest_of(wrap(R"({"a":[]})")) != digest_of(wrap(R"({"a":{}})")));
  CHECK(digest_of(wrap(R"({})"), "document.create") != digest_of(wrap(R"({})"), "document.open"));
  CHECK(digest_of(wrap(R"({"transaction":{"document_id":"D1","a":1}})")) == digest_of(wrap(R"({"transaction":{"a":1}})")));
  // A document_id deeper down is content, not the target.
  CHECK(digest_of(wrap(R"({"x":{"document_id":"D1"}})")) != digest_of(wrap(R"({"x":{"document_id":"D2"}})")));
}

TEST(request_digest_refuses_duplicate_names_and_bad_text) {
  CHECK(digest_of(wrap(R"({"a":1,"a":1})")).rfind("error:", 0) == 0);
  CHECK(digest_of(wrap(R"({"x":{"b":1,"b":2}})")).rfind("error:", 0) == 0);
  CHECK(digest_of(R"({"payload":{"a":1},"payload":{"a":2}})").rfind("error:", 0) == 0);
  CHECK(digest_of(R"({"request_id":"a","request_id":"b","payload":{}})").rfind("error:", 0) == 0);
  CHECK(digest_of(wrap("{\"a\":\"\xff\xfe\"}")).rfind("error:", 0) == 0);
  CHECK(digest_of(wrap("{\"a\":\"\xc0\xaf\"}")).rfind("error:", 0) == 0);
  CHECK(digest_of(R"({"payload":[1]})").rfind("error:", 0) == 0);
  CHECK(digest_of(R"([1])").rfind("error:", 0) == 0);
  CHECK(digest_of(wrap(R"({"a":1})") + " x").rfind("error:", 0) == 0);
  // A request without payload is an empty object.
  CHECK_EQ(digest_of(R"({"request_id":"r"})"), digest_of(wrap("{}")));
}

TEST(request_digest_names_assets_by_content_at_every_declared_path) {
  std::map<std::string, AssetIdentity> assets{{"A1", {sha('a'), 100}}, {"A2", {sha('a'), 100}}, {"A3", {sha('b'), 100}},
                                              {"A4", {sha('a'), 101}}};
  auto place = [](const std::string &lease) {
    return wrap(R"({"transaction":{"operations":[{"op":"layer.create","args":{"name":"x"}},{"op":"image.place","args":{"asset_id":")" +
                lease + R"(","name":"p"}}]}})");
  };
  // Two leases on the same bytes are one request; a lease reused for other bytes is another.
  CHECK_EQ(digest_of(place("A1"), "edit.commit", assets), digest_of(place("A2"), "edit.commit", assets));
  CHECK(digest_of(place("A1"), "edit.commit", assets) != digest_of(place("A3"), "edit.commit", assets));
  CHECK(digest_of(place("A1"), "edit.commit", assets) != digest_of(place("A4"), "edit.commit", assets));
  // A released lease cannot be compared, so the request is refused rather than digested by its name.
  CHECK(digest_of(place("A9"), "edit.commit", assets).rfind("error:", 0) == 0);
  // Top-level for open; elsewhere asset_id is plain content.
  const std::string open1 = R"({"payload":{"asset_id":"A1","name":"n"}})";
  const std::string open2 = R"({"payload":{"asset_id":"A2","name":"n"}})";
  CHECK_EQ(digest_of(open1, "document.open", assets), digest_of(open2, "document.open", assets));
  CHECK(digest_of(open1, "asset.profile", assets) != digest_of(open2, "asset.profile", assets));
  // The lease form and the content form are kept apart.
  const std::string by_content = R"({"payload":{"asset_sha256":")" + sha('a') + R"(","asset_size":100,"name":"n"}})";
  CHECK(digest_of(by_content, "document.open", assets) != digest_of(open1, "document.open", assets));
}

TEST(request_digest_binary_identity_crosses_the_chunk_boundary) {
  ThreadPool pool(2);
  const std::size_t chunk = std::size_t{1} << 20;
  std::vector<std::uint8_t> exact(chunk, 3);
  std::vector<std::uint8_t> longer(chunk + 1, 3);
  std::vector<std::uint8_t> changed = longer;
  changed.back() = 4;
  const std::string a = binary_identity(pool, exact);
  const std::string b = binary_identity(pool, longer);
  const std::string c = binary_identity(pool, changed);
  CHECK(a.size() == 32 && b.size() == 32 && c.size() == 32);
  CHECK(a != b && b != c);
  CHECK(binary_identity(pool, {}).empty());
  CHECK_EQ(binary_identity(pool, longer), b);
  const std::string payload = "o" + std::string(8, '\0');
  CHECK(request_digest("m", payload, exact.size(), a) != request_digest("m", payload, longer.size(), a));
  CHECK(request_digest("m", payload, 0, "") != request_digest("m", payload, 0, std::string(32, '\0')));
}
