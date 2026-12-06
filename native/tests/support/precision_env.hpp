#pragma once

#include "precision_ref.hpp"
#include "service_env.hpp"

#include "editor/document/document.hpp"
#include "editor/operators/composite/raster_ops.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <cstdint>
#include <string>
#include <utility>

namespace precision_env {

using editor::Json;
using precision_ref::Samples16;

struct Planes {
  editor::Raster hi;
  editor::Raster lo;
};

inline Planes rasters_of(const Samples16 &s, int w, int h, editor::ThreadPool &pool) {
  const precision_ref::Bytes p = precision_ref::planes(s);
  Planes out{editor::Raster(w, h), editor::Raster(w, h)};
  editor::write_pixels(out.hi, 0, 0, p.data(), w, h, static_cast<std::size_t>(w) * 4, pool);
  editor::write_plane(out.lo, 0, 0, p.data() + s.size(), w, h, static_cast<std::size_t>(w) * 4, pool);
  return out;
}

inline Samples16 layer_samples(const editor::Layer &l) {
  const int w = l.raster.width();
  const int h = l.raster.height();
  Samples16 out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
  const bool deep = l.low.width() == w && l.low.height() == h;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::uint8_t *hp = l.raster.pixel(x, y);
      const std::uint8_t *lp = deep ? l.low.pixel(x, y) : nullptr;
      for (int c = 0; c < 4; ++c) {
        const unsigned hi = hp ? hp[c] : 0u;
        const unsigned lo = lp ? lp[c] : hi;
        out[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4 +
            static_cast<std::size_t>(c)] = static_cast<std::uint16_t>((hi << 8) | lo);
      }
    }
  }
  return out;
}

struct Opened {
  std::string id;
  std::string layer;
  std::uint64_t rev = 0;
};

inline Opened open_samples(service_env::Env &env, int w, int h, const Samples16 &s) {
  service_env::Call c = env.call("document.open", {{"asset_id", env.upload(precision_ref::pam16(w, h, s))}});
  Opened o;
  if (c.ok()) {
    o.id = c.result()["document_id"];
    o.layer = c.result()["nodes"][0]["id"];
    o.rev = c.result()["revision"];
  }
  return o;
}

inline bool commit(service_env::Env &env, Opened &o, Json ops, const precision_ref::Bytes &bin = {}) {
  service_env::Call c = env.commit(o.id, o.rev, std::move(ops), Json::object(), bin);
  if (c.ok()) {
    o.rev = c.result()["revision"];
  }
  return c.ok();
}

inline Json op(const char *name, const std::string &target, Json args) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

}
