#pragma once

#include <algorithm>
#include <cstddef>
#include <type_traits>

namespace editor {

struct BoxClamp {};
struct BoxZero {};
struct BoxShrink {};

struct BoxScale {};
struct BoxDivide {};

template <class Norm, class Acc> float box_norm(Acc sum, [[maybe_unused]] int count, [[maybe_unused]] float inv) {
  if constexpr (std::is_same_v<Norm, BoxScale>) {
    return static_cast<float>(sum) * inv;
  } else {
    return static_cast<float>(sum / static_cast<Acc>(count));
  }
}

template <class Edge, class Norm, class Acc, int Lanes = 0>
void box_line(const float *in, std::size_t in_pitch, float *out, std::size_t out_pitch, int n, int left, int right,
              Acc *scratch, int lanes = Lanes) {
  const int m = Lanes > 0 ? Lanes : lanes;
  Acc local[Lanes > 0 ? Lanes : 1];
  Acc *const sum = Lanes > 0 ? local : scratch;
  const int count = left + right + 1;
  const float inv = 1.0f / static_cast<float>(count);
  auto at = [&](int i) { return in + static_cast<std::size_t>(i) * in_pitch; };
  auto put = [&](int i, Acc *s, int c) {
    float *o = out + static_cast<std::size_t>(i) * out_pitch;
    for (int k = 0; k < m; ++k) {
      o[k] = box_norm<Norm>(s[k], c, inv);
    }
  };
  for (int k = 0; k < m; ++k) {
    sum[k] = 0;
  }
  if constexpr (std::is_same_v<Edge, BoxClamp>) {
    for (int j = -left; j <= right; ++j) {
      const float *p = at(std::min(std::max(j, 0), n - 1));
      for (int k = 0; k < m; ++k) {
        sum[k] += p[k];
      }
    }
    auto step = [&](int i, const float *add, const float *sub) {
      if constexpr (Lanes > 0) {
        put(i, sum, count);
        for (int k = 0; k < m; ++k) {
          sum[k] += add[k] - sub[k];
        }
      } else {
        float *o = out + static_cast<std::size_t>(i) * out_pitch;
        for (int k = 0; k < m; ++k) {
          o[k] = box_norm<Norm>(sum[k], count, inv);
          sum[k] += add[k] - sub[k];
        }
      }
    };
    auto clamped = [&](int i) { step(i, at(std::min(i + right + 1, n - 1)), at(std::max(i - left, 0))); };
    const int head = std::min(left, n);
    const int tail = std::max(head, n - right - 1);
    int i = 0;
    for (; i < head; ++i) {
      clamped(i);
    }
    for (; i < tail; ++i) {
      step(i, at(i + right + 1), at(i - left));
    }
    for (; i < n; ++i) {
      clamped(i);
    }
  } else if constexpr (std::is_same_v<Edge, BoxZero>) {
    for (int j = std::max(-left, 0); j <= std::min(right, n - 1); ++j) {
      const float *p = at(j);
      for (int k = 0; k < m; ++k) {
        sum[k] += p[k];
      }
    }
    auto edge = [&](int i) {
      put(i, sum, count);
      const int add = i + right + 1;
      const int sub = i - left;
      if (add < n) {
        const float *p = at(add);
        for (int k = 0; k < m; ++k) {
          sum[k] += p[k];
        }
      }
      if (sub >= 0) {
        const float *p = at(sub);
        for (int k = 0; k < m; ++k) {
          sum[k] -= p[k];
        }
      }
    };
    const int head = std::min(left, n);
    const int tail = std::max(head, n - right - 1);
    int i = 0;
    for (; i < head; ++i) {
      edge(i);
    }
    for (; i < tail; ++i) {
      put(i, sum, count);
      const float *a = at(i + right + 1);
      const float *s = at(i - left);
      for (int k = 0; k < m; ++k) {
        sum[k] += a[k];
        sum[k] -= s[k];
      }
    }
    for (; i < n; ++i) {
      edge(i);
    }
  } else {
    int lo = 0;
    int hi = -1;
    for (int i = 0; i < n; ++i) {
      const int want_hi = std::min(n - 1, i + right);
      const int want_lo = std::max(0, i - left);
      while (hi < want_hi) {
        const float *p = at(++hi);
        for (int k = 0; k < m; ++k) {
          sum[k] += p[k];
        }
      }
      while (lo < want_lo) {
        const float *p = at(lo++);
        for (int k = 0; k < m; ++k) {
          sum[k] -= p[k];
        }
      }
      put(i, sum, hi - lo + 1);
    }
  }
}

}
