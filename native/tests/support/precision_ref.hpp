#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace precision_ref {

using Samples16 = std::vector<std::uint16_t>;
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint16_t kBoundaries[] = {0, 1, 254, 255, 256, 32767, 32768, 65279, 65280, 65534, 65535};

struct Stats {
  double tolerance = 0.0;
  double max = 0.0;
  double sum = 0.0;
  double signed_sum = 0.0;
  double sum2 = 0.0;
  std::size_t n = 0;
  std::size_t over = 0;

  void add(double got, double want) {
    const double d = got - want;
    const double e = std::fabs(d);
    max = std::max(max, e);
    sum += e;
    signed_sum += d;
    sum2 += d * d;
    over += e > tolerance ? 1 : 0;
    ++n;
  }
  double mean() const { return n ? sum / static_cast<double>(n) : 0.0; }
  double bias() const { return n ? signed_sum / static_cast<double>(n) : 0.0; }
  double rms() const { return n ? std::sqrt(sum2 / static_cast<double>(n)) : 0.0; }
  void print(const char *what, const char *unit) const {
    std::printf("    %s: %zu samples, max %.3f %s, mean %.4f, bias %+.4f, rms %.4f, %zu above %.2f\n", what, n, max, unit,
                mean(), bias(), rms(), over, tolerance);
  }
};

inline std::uint32_t next_random(std::uint32_t &state) {
  state = state * 1664525u + 1013904223u;
  return state >> 8;
}

inline std::uint16_t split_differs(std::uint32_t v) {
  std::uint16_t s = static_cast<std::uint16_t>(v & 0xFFFFu);
  if ((s >> 8) == (s & 255u)) {
    s = static_cast<std::uint16_t>(s ^ 1u);
  }
  return s;
}

inline Samples16 noise(int w, int h, std::uint32_t seed, bool alpha) {
  Samples16 out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  std::uint32_t state = seed;
  for (std::size_t i = 0; i < out.size(); ++i) {
    const bool is_alpha = i % 4 == 3;
    if (is_alpha && !alpha) {
      out[i] = 0xFFFF;
      continue;
    }
    std::uint16_t v = split_differs(next_random(state));
    if (is_alpha) {
      v = static_cast<std::uint16_t>(0x4000u + v % 0xBF00u);
      v = split_differs(v);
    }
    out[i] = v;
  }
  for (std::size_t k = 0; k < sizeof(kBoundaries) / sizeof(kBoundaries[0]) && k * 4 + 2 < out.size(); ++k) {
    out[k * 4] = kBoundaries[k];
  }
  return out;
}

inline Samples16 ramp(int w, int h, std::uint16_t first) {
  Samples16 out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t p = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4;
      const std::uint16_t v = static_cast<std::uint16_t>(first + x);
      out[p] = v;
      out[p + 1] = v;
      out[p + 2] = v;
      out[p + 3] = 0xFFFF;
    }
  }
  return out;
}

inline Bytes pam16(int w, int h, const Samples16 &s) {
  const std::string head = "P7\nWIDTH " + std::to_string(w) + "\nHEIGHT " + std::to_string(h) +
                           "\nDEPTH 4\nMAXVAL 65535\nTUPLTYPE RGB_ALPHA\nENDHDR\n";
  Bytes out(head.begin(), head.end());
  out.reserve(out.size() + s.size() * 2);
  for (std::uint16_t v : s) {
    out.push_back(static_cast<std::uint8_t>(v >> 8));
    out.push_back(static_cast<std::uint8_t>(v & 255u));
  }
  return out;
}

inline Bytes planes(const Samples16 &s) {
  Bytes out(s.size() * 2);
  for (std::size_t i = 0; i < s.size(); ++i) {
    out[i] = static_cast<std::uint8_t>(s[i] >> 8);
    out[s.size() + i] = static_cast<std::uint8_t>(s[i] & 255u);
  }
  return out;
}

inline Samples16 from_planes(const std::uint8_t *bytes, std::size_t samples) {
  Samples16 out(samples);
  for (std::size_t i = 0; i < samples; ++i) {
    out[i] = static_cast<std::uint16_t>((bytes[i] << 8) | bytes[samples + i]);
  }
  return out;
}

inline double unit(std::uint16_t v) { return v / 65535.0; }

inline double blend(const std::string &mode, double cb, double cs) {
  if (mode == "multiply") {
    return cb * cs;
  }
  if (mode == "screen") {
    return cb + cs - cb * cs;
  }
  if (mode == "darken") {
    return std::min(cb, cs);
  }
  if (mode == "lighten") {
    return std::max(cb, cs);
  }
  if (mode == "difference") {
    return std::fabs(cb - cs);
  }
  return cs;
}

inline std::array<double, 4> over(const std::string &mode, const std::array<double, 4> &b, const std::array<double, 4> &s,
                                  double opacity) {
  const double as = s[3] * opacity;
  const double ab = b[3];
  const double ao = as + ab * (1.0 - as);
  std::array<double, 4> out{0.0, 0.0, 0.0, ao};
  for (int c = 0; c < 3; ++c) {
    const double mixed = (1.0 - ab) * s[static_cast<std::size_t>(c)] +
                         ab * blend(mode, b[static_cast<std::size_t>(c)], s[static_cast<std::size_t>(c)]);
    out[static_cast<std::size_t>(c)] =
        ao > 0.0 ? (as * mixed + ab * b[static_cast<std::size_t>(c)] * (1.0 - as)) / ao : 0.0;
  }
  return out;
}

inline std::array<double, 4> pixel(const Samples16 &s, std::size_t p) {
  return {unit(s[p * 4]), unit(s[p * 4 + 1]), unit(s[p * 4 + 2]), unit(s[p * 4 + 3])};
}

inline std::size_t distinct(const std::vector<long> &values) {
  std::vector<long> v = values;
  std::sort(v.begin(), v.end());
  return static_cast<std::size_t>(std::unique(v.begin(), v.end()) - v.begin());
}

}
