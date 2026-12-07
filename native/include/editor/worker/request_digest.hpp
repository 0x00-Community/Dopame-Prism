#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

// Version 2 of payload_sha256 (docs/native.md §6.120). Records written with it carry key_epoch 2.
constexpr int kDigestVersion = 2;

struct AssetIdentity {
  std::string sha256;
  std::uint64_t size = 0;
};

// Resolves an asset lease to the content it holds; false when the lease is unknown or still being uploaded.
using AssetLookup = std::function<bool(const std::string &lease, AssetIdentity &out)>;

struct CanonicalRequest {
  std::string payload;
  std::string error;
  bool missing_asset = false;
  bool ok() const { return error.empty(); }
};

// The canonical bytes of `payload` in a whole request text. Every object in the request must have unique names
// (strict UTF-8 is the parser's). Inside `payload`, names are sorted, numbers are exact decimals (1, 1.0 and 10e-1
// are one number; integers of any size stay exact), and payload.document_id and payload.transaction.document_id
// are left out: they are the target, compared on their own. A lease at a declared asset path of `method` becomes
// the SHA-256 and size of its content.
CanonicalRequest canonical_request(const std::string &request_json, const std::string &method, const AssetLookup &assets);

// The exact decimal form of a JSON number literal ("-"? digits "e" exponent, digits without leading or trailing
// zeros; zero is "0"). False when the text is not a JSON number or its exponent is out of range.
bool canonical_number(const std::string &literal, std::string &out);

// SHA-256 over the 1 MiB chunk digests of the binary part, hashed in parallel; empty for no binary.
std::string binary_identity(ThreadPool &pool, const std::vector<std::uint8_t> &binary);

// Domain-separated, length-prefixed digest of (method, canonical payload, binary size, binary identity), hex.
std::string request_digest(const std::string &method, const std::string &canonical_payload, std::uint64_t binary_size,
                           const std::string &binary_identity);

}
