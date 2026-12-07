#include "editor/worker/request_digest.hpp"

#include "editor/base/hex.hpp"
#include "editor/base/json_types.hpp"
#include "editor/base/sha256.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

namespace editor {

namespace {

constexpr std::size_t kDigestChunk = std::size_t{1} << 20;
constexpr char kDomain[] = "dopame.request-digest.v2";
constexpr std::int64_t kMaxExponent = 1000000000;

void put_u64(std::string &out, std::uint64_t v) {
  for (int i = 0; i < 8; ++i) {
    out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
  }
}

void put_text(std::string &out, char tag, const std::string &text) {
  out.push_back(tag);
  put_u64(out, text.size());
  out += text;
}

// The paths, below `payload`, whose string value is an asset lease. "*" matches any array index.
using Path = std::vector<std::string>;

const std::vector<Path> &asset_paths(const std::string &method) {
  static const std::vector<Path> kOpen{{"asset_id"}};
  static const std::vector<Path> kCommit{{"transaction", "operations", "*", "args", "asset_id"}};
  static const std::vector<Path> kNone;
  if (method == "document.open") {
    return kOpen;
  }
  if (method == "edit.commit") {
    return kCommit;
  }
  return kNone;
}

bool same_path(const Path &have, std::size_t from, const Path &want) {
  if (have.size() - from != want.size()) {
    return false;
  }
  for (std::size_t i = 0; i < want.size(); ++i) {
    if (want[i] != "*" && want[i] != have[from + i]) {
      return false;
    }
  }
  return true;
}

class Canonicalizer final : public nlohmann::json_sax<Json> {
public:
  Canonicalizer(const std::string &method, const AssetLookup &assets) : assets_(assets), asset_paths_(asset_paths(method)) {}

  bool null() override { return scalar('n'); }
  bool boolean(bool v) override { return scalar(v ? 't' : 'f'); }
  bool number_integer(number_integer_t v) override { return number(std::to_string(v)); }
  bool number_unsigned(number_unsigned_t v) override { return number(std::to_string(v)); }
  bool number_float(number_float_t, const string_t &raw) override { return number(raw); }
  bool binary(binary_t &) override { return refuse("binary values are not JSON"); }

  bool string(string_t &v) override {
    const bool rec = child_recording();
    std::string enc;
    if (rec && !asset_paths_.empty() && is_asset(child_path())) {
      AssetIdentity id;
      if (!assets_ || !assets_(v, id)) {
        missing_asset_ = true;
        return refuse("asset " + v + " is not available; upload it again or name it by its content");
      }
      const std::vector<std::uint8_t> raw = hex_decode(id.sha256);
      if (raw.size() != 32) {
        return refuse("asset " + v + " has no content digest");
      }
      enc.push_back('h');
      enc.append(reinterpret_cast<const char *>(raw.data()), raw.size());
      put_u64(enc, id.size);
    } else if (rec) {
      put_text(enc, 's', v);
    }
    return deliver(std::move(enc), rec);
  }

  bool start_object(std::size_t) override { return open(true); }

  bool key(string_t &k) override {
    stack_.back().key = k;
    stack_.back().names.push_back(k);
    return true;
  }

  bool end_object() override {
    Frame f = std::move(stack_.back());
    stack_.pop_back();
    std::sort(f.names.begin(), f.names.end());
    const auto twice = std::adjacent_find(f.names.begin(), f.names.end());
    if (twice != f.names.end()) {
      return refuse("an object has the name \"" + *twice + "\" twice");
    }
    std::string enc;
    if (f.rec) {
      std::sort(f.members.begin(), f.members.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
      enc.push_back('o');
      put_u64(enc, f.members.size());
      for (const auto &m : f.members) {
        put_u64(enc, m.first.size());
        enc += m.first;
        enc += m.second;
      }
    }
    if (stack_.empty()) {
      root_object_ = true;
      return true;
    }
    return deliver(std::move(enc), f.rec);
  }

  bool start_array(std::size_t) override { return open(false); }

  bool end_array() override {
    Frame f = std::move(stack_.back());
    stack_.pop_back();
    std::string enc;
    if (f.rec) {
      enc.push_back('a');
      put_u64(enc, f.items.size());
      for (const std::string &item : f.items) {
        enc += item;
      }
    }
    if (stack_.empty()) {
      return true;
    }
    return deliver(std::move(enc), f.rec);
  }

  bool parse_error(std::size_t at, const std::string &, const nlohmann::detail::exception &e) override {
    if (error_.empty()) {
      error_ = "the request is not valid JSON at byte " + std::to_string(at) + ": " + e.what();
    }
    return false;
  }

  CanonicalRequest result() {
    CanonicalRequest out;
    out.error = error_;
    out.missing_asset = missing_asset_;
    if (out.error.empty()) {
      if (!root_object_) {
        out.error = "the request is not a JSON object";
      } else if (!saw_payload_) {
        out.payload = "o" + std::string(8, '\0');
      } else if (!payload_object_) {
        out.error = "payload must be an object";
      } else {
        out.payload = std::move(payload_);
      }
    }
    return out;
  }

private:
  struct Frame {
    bool object = true;
    bool rec = false;
    Path path;
    std::string key;
    std::vector<std::string> names;
    std::vector<std::pair<std::string, std::string>> members;
    std::vector<std::string> items;
  };

  const std::string &segment() const {
    static const std::string kAny = "*";
    return stack_.back().object ? stack_.back().key : kAny;
  }

  // Whether the value about to be delivered is inside payload and is not one of the two target fields (nor below
  // them); decided from the open container without building the path.
  bool child_recording() const {
    if (stack_.empty()) {
      return false;
    }
    const Frame &f = stack_.back();
    if (f.path.empty()) {
      return f.object && f.key == "payload";
    }
    if (!f.rec) {
      return false;
    }
    if (f.object && f.key == "document_id" &&
        (f.path.size() == 1 || (f.path.size() == 2 && f.path[1] == "transaction"))) {
      return false;
    }
    return true;
  }

  bool child_is_payload() const { return stack_.size() == 1 && stack_.back().object && stack_.back().key == "payload"; }

  Path child_path() const {
    if (stack_.empty()) {
      return {};
    }
    Path p = stack_.back().path;
    p.push_back(segment());
    return p;
  }

  bool open(bool object) {
    Frame f;
    f.object = object;
    f.rec = child_recording();
    if (!stack_.empty()) {
      f.path = child_path();
    }
    stack_.push_back(std::move(f));
    return true;
  }

  bool is_asset(const Path &p) const {
    for (const Path &want : asset_paths_) {
      if (same_path(p, 1, want)) {
        return true;
      }
    }
    return false;
  }

  bool number(const std::string &literal) {
    const bool rec = child_recording();
    std::string enc;
    if (rec) {
      std::string text;
      if (!canonical_number(literal, text)) {
        return refuse("the number " + literal + " is out of range");
      }
      put_text(enc, 'd', text);
    }
    return deliver(std::move(enc), rec);
  }

  bool scalar(char tag) {
    const bool rec = child_recording();
    return deliver(rec ? std::string(1, tag) : std::string(), rec);
  }

  bool deliver(std::string enc, bool rec) {
    if (stack_.empty()) {
      return true;
    }
    if (child_is_payload()) {
      saw_payload_ = true;
      payload_object_ = !enc.empty() && enc[0] == 'o';
      payload_ = std::move(enc);
      return true;
    }
    if (rec) {
      Frame &parent = stack_.back();
      if (parent.object) {
        parent.members.emplace_back(parent.key, std::move(enc));
      } else {
        parent.items.push_back(std::move(enc));
      }
    }
    return true;
  }

  bool refuse(const std::string &why) {
    if (error_.empty()) {
      error_ = why;
    }
    return false;
  }

  const AssetLookup &assets_;
  const std::vector<Path> &asset_paths_;
  std::vector<Frame> stack_;
  std::string payload_;
  std::string error_;
  bool saw_payload_ = false;
  bool payload_object_ = false;
  bool root_object_ = false;
  bool missing_asset_ = false;
};

}

bool canonical_number(const std::string &literal, std::string &out) {
  std::size_t i = 0;
  const std::size_t n = literal.size();
  bool negative = false;
  if (i < n && literal[i] == '-') {
    negative = true;
    ++i;
  }
  std::string digits;
  const std::size_t int_start = i;
  while (i < n && literal[i] >= '0' && literal[i] <= '9') {
    digits.push_back(literal[i++]);
  }
  if (i == int_start || (i - int_start > 1 && literal[int_start] == '0')) {
    return false;
  }
  std::int64_t exponent = 0;
  if (i < n && literal[i] == '.') {
    ++i;
    const std::size_t frac_start = i;
    while (i < n && literal[i] >= '0' && literal[i] <= '9') {
      digits.push_back(literal[i++]);
    }
    if (i == frac_start) {
      return false;
    }
    exponent -= static_cast<std::int64_t>(i - frac_start);
  }
  if (i < n && (literal[i] == 'e' || literal[i] == 'E')) {
    ++i;
    bool minus = false;
    if (i < n && (literal[i] == '+' || literal[i] == '-')) {
      minus = literal[i] == '-';
      ++i;
    }
    const std::size_t exp_start = i;
    std::int64_t e = 0;
    while (i < n && literal[i] >= '0' && literal[i] <= '9') {
      e = e * 10 + (literal[i++] - '0');
      if (e > kMaxExponent) {
        return false;
      }
    }
    if (i == exp_start) {
      return false;
    }
    exponent += minus ? -e : e;
  }
  if (i != n) {
    return false;
  }
  const std::size_t first = digits.find_first_not_of('0');
  if (first == std::string::npos) {
    out = "0";
    return true;
  }
  digits.erase(0, first);
  std::size_t last = digits.find_last_not_of('0');
  exponent += static_cast<std::int64_t>(digits.size() - 1 - last);
  digits.resize(last + 1);
  if (exponent > kMaxExponent || exponent < -kMaxExponent) {
    return false;
  }
  out = (negative ? "-" : "") + digits + "e" + std::to_string(exponent);
  return true;
}

CanonicalRequest canonical_request(const std::string &request_json, const std::string &method, const AssetLookup &assets) {
  Canonicalizer sax(method, assets);
  (void)Json::sax_parse(request_json, &sax, Json::input_format_t::json, true, false);
  return sax.result();
}

std::string binary_identity(ThreadPool &pool, const std::vector<std::uint8_t> &binary) {
  if (binary.empty()) {
    return "";
  }
  const std::size_t chunks = (binary.size() + kDigestChunk - 1) / kDigestChunk;
  std::vector<Sha256Digest> parts(chunks);
  pool.parallel_for(chunks, [&](std::size_t i) {
    const std::size_t at = i * kDigestChunk;
    parts[i] = sha256(binary.data() + at, std::min(kDigestChunk, binary.size() - at));
  });
  Sha256 h;
  for (const Sha256Digest &d : parts) {
    h.update(d.data(), d.size());
  }
  const Sha256Digest d = h.finish();
  return std::string(reinterpret_cast<const char *>(d.data()), d.size());
}

std::string request_digest(const std::string &method, const std::string &canonical_payload, std::uint64_t binary_size,
                           const std::string &identity) {
  std::string head;
  head.append(kDomain, sizeof(kDomain));
  put_u64(head, method.size());
  head += method;
  put_u64(head, canonical_payload.size());
  Sha256 h;
  h.update(head.data(), head.size());
  h.update(canonical_payload.data(), canonical_payload.size());
  std::string tail;
  put_u64(tail, binary_size);
  put_u64(tail, identity.size());
  tail += identity;
  h.update(tail.data(), tail.size());
  return to_hex(h.finish());
}

}
