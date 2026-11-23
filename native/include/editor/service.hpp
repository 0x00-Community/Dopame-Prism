#pragma once

#include "editor/blob.hpp"
#include "editor/frame.hpp"
#include "editor/kernel.hpp"

#include <deque>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>

namespace editor {

struct OutFrame {
  std::string json;
  Blob binary;
};

constexpr std::size_t kIdempotencyCapacity = 256;

class Service {
public:
  explicit Service(Kernel &kernel, bool verbose = false);
  Service(const Service &) = delete;
  Service &operator=(const Service &) = delete;

  OutFrame handle(const InFrame &in, ReadStatus status = ReadStatus::Ok) noexcept;
  std::size_t cached_keys() const { return cache_.size(); }

private:
  struct Cached {
    bool ok = false;
    Json body;
    Blob binary;
  };
  using Handler = std::function<Reply(const Json &, const InFrame &)>;

  OutFrame respond(const InFrame &in, ReadStatus status);
  Reply handshake(const Json &payload);
  Reply capabilities();
  void remember(const std::string &key, const Cached &entry);

  Kernel &kernel_;
  bool verbose_ = false;
  std::map<std::string, Handler> handlers_;
  std::unordered_map<std::string, Cached> cache_;
  std::deque<std::string> cache_order_;
  std::string spare_fallback_;
};

extern const char kFallbackFrame[];

bool side_effecting_method(const std::string &method);

}
