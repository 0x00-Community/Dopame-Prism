#include "editor/document/args/blend_if_args.hpp"

#include "editor/document/args/args.hpp"

#include <string>

namespace editor {

namespace {

const char *const kChannels[4] = {"gray", "red", "green", "blue"};
const char *const kSides[2] = {"this", "under"};

BlendRange parse_range(const Json &v, const std::string &key) {
  if (!v.is_array() || v.size() != 4) {
    fail(StatusCode::InvalidArgument, key + " must be [black_lo, black_hi, white_lo, white_hi]");
  }
  int q[4];
  for (std::size_t i = 0; i < 4; ++i) {
    const std::int64_t n = as_int(v[i], key.c_str());
    if (n < 0 || n > 255) {
      fail(StatusCode::InvalidArgument, key + " values must be 0..255");
    }
    q[i] = static_cast<int>(n);
  }
  if (q[0] > q[1] || q[2] > q[3]) {
    fail(StatusCode::InvalidArgument, key + " must have black_lo <= black_hi and white_lo <= white_hi");
  }
  return BlendRange{static_cast<std::uint8_t>(q[0]), static_cast<std::uint8_t>(q[1]), static_cast<std::uint8_t>(q[2]),
                    static_cast<std::uint8_t>(q[3])};
}

}

BlendIf parse_blend_if(const Json &spec) {
  BlendIf out;
  if (spec.is_null()) {
    return out;
  }
  if (!spec.is_object()) {
    fail(StatusCode::InvalidArgument, "blend_if must be an object or null");
  }
  expect_only(spec, {"gray", "red", "green", "blue"}, "blend_if");
  for (int c = 0; c < 4; ++c) {
    if (!has_field(spec, kChannels[c])) {
      continue;
    }
    const Json &pair = spec.at(kChannels[c]);
    if (!pair.is_object()) {
      fail(StatusCode::InvalidArgument, std::string("blend_if.") + kChannels[c] + " must be an object");
    }
    expect_only(pair, {"this", "under"}, "blend_if channel");
    for (int s = 0; s < 2; ++s) {
      if (has_field(pair, kSides[s])) {
        out.ranges[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)] =
            parse_range(pair.at(kSides[s]), std::string("blend_if.") + kChannels[c] + "." + kSides[s]);
      }
    }
  }
  return out;
}

Json blend_if_json(const BlendIf &bi) {
  Json out = Json::object();
  for (int c = 0; c < 4; ++c) {
    Json pair = Json::object();
    for (int s = 0; s < 2; ++s) {
      const BlendRange &r = bi.ranges[static_cast<std::size_t>(c)][static_cast<std::size_t>(s)];
      pair[kSides[s]] = Json::array({r.black_lo, r.black_hi, r.white_lo, r.white_hi});
    }
    out[kChannels[c]] = pair;
  }
  return out;
}

BlendIf blend_if_from_psd(const std::uint8_t *data, std::size_t size) {
  BlendIf out;
  for (std::size_t c = 0; c < 4 && (c + 1) * 8 <= size; ++c) {
    for (std::size_t s = 0; s < 2; ++s) {
      const std::uint8_t *p = data + c * 8 + s * 4;
      BlendRange r{p[0], p[1], p[2], p[3]};
      if (r.black_lo <= r.black_hi && r.white_lo <= r.white_hi) {
        out.ranges[c][s] = r;
      }
    }
  }
  return out;
}

void blend_if_to_psd(const BlendIf &bi, std::uint8_t *out40) {
  for (std::size_t c = 0; c < 5; ++c) {
    for (std::size_t s = 0; s < 2; ++s) {
      const BlendRange r = c < 4 ? bi.ranges[c][s] : BlendRange{};
      std::uint8_t *p = out40 + c * 8 + s * 4;
      p[0] = r.black_lo;
      p[1] = r.black_hi;
      p[2] = r.white_lo;
      p[3] = r.white_hi;
    }
  }
}

}
