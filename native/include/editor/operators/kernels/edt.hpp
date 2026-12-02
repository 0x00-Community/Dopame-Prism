#pragma once

#include <algorithm>

namespace editor {

template <bool Capped, class In, class Out>
void edt_1d(const In *f, Out *d, int n, int *v, double *z, double inf) {
  int k = 0;
  v[0] = 0;
  z[0] = -inf;
  z[1] = inf;
  auto meet = [&](int q, int p) {
    return ((static_cast<double>(f[q]) + static_cast<double>(q) * q) -
            (static_cast<double>(f[p]) + static_cast<double>(p) * p)) /
           (2.0 * (q - p));
  };
  for (int q = 1; q < n; ++q) {
    double s = meet(q, v[k]);
    while (k > 0 && s <= z[k]) {
      --k;
      s = meet(q, v[k]);
    }
    ++k;
    v[k] = q;
    z[k] = s;
    z[k + 1] = inf;
  }
  k = 0;
  for (int q = 0; q < n; ++q) {
    while (z[k + 1] < q) {
      ++k;
    }
    const double dq = static_cast<double>(q - v[k]);
    const double r = dq * dq + static_cast<double>(f[v[k]]);
    if constexpr (Capped) {
      d[q] = static_cast<Out>(std::min(1e20, r));
    } else {
      d[q] = static_cast<Out>(r);
    }
  }
}

}
