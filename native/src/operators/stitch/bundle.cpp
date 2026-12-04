#include "editor/operators/stitch/registration.hpp"

#include "editor/scheduler/interrupt.hpp"
#include "stitch_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <numeric>
#include <queue>
#include <vector>

namespace editor {

namespace {

using stitch::Mat3;

struct Match {
  int i = 0;
  int j = 0;
  double ix = 0.0;
  double iy = 0.0;
  double jx = 0.0;
  double jy = 0.0;
};

struct Entry {
  Mat3 fwd{};
  Mat3 inv{};
};

struct Tree {
  std::vector<int> parent;
  std::vector<int> pair;
  std::vector<int> order;
};

Tree spanning_tree(int count, const std::vector<PanoPair> &pairs, const std::vector<bool> &placed, int root) {
  Tree t;
  t.parent.assign(static_cast<std::size_t>(count), -1);
  t.pair.assign(static_cast<std::size_t>(count), -1);
  std::vector<std::size_t> edges(pairs.size());
  std::iota(edges.begin(), edges.end(), 0);
  std::stable_sort(edges.begin(), edges.end(),
                   [&](std::size_t a, std::size_t b) { return pairs[a].confidence > pairs[b].confidence; });
  std::vector<int> group(static_cast<std::size_t>(count));
  std::iota(group.begin(), group.end(), 0);
  std::function<int(int)> find = [&](int v) {
    while (group[static_cast<std::size_t>(v)] != v) {
      group[static_cast<std::size_t>(v)] = group[static_cast<std::size_t>(group[static_cast<std::size_t>(v)])];
      v = group[static_cast<std::size_t>(v)];
    }
    return v;
  };
  std::vector<std::vector<std::pair<int, int>>> adj(static_cast<std::size_t>(count));
  for (std::size_t e : edges) {
    const PanoPair &p = pairs[e];
    if (!placed[static_cast<std::size_t>(p.i)] || !placed[static_cast<std::size_t>(p.j)]) {
      continue;
    }
    const int a = find(p.i);
    const int b = find(p.j);
    if (a == b) {
      continue;
    }
    group[static_cast<std::size_t>(a)] = b;
    adj[static_cast<std::size_t>(p.i)].push_back({p.j, static_cast<int>(e)});
    adj[static_cast<std::size_t>(p.j)].push_back({p.i, static_cast<int>(e)});
  }
  std::vector<bool> seen(static_cast<std::size_t>(count), false);
  std::queue<int> q;
  q.push(root);
  seen[static_cast<std::size_t>(root)] = true;
  while (!q.empty()) {
    const int v = q.front();
    q.pop();
    t.order.push_back(v);
    for (const auto &[w, e] : adj[static_cast<std::size_t>(v)]) {
      if (!seen[static_cast<std::size_t>(w)]) {
        seen[static_cast<std::size_t>(w)] = true;
        t.parent[static_cast<std::size_t>(w)] = v;
        t.pair[static_cast<std::size_t>(w)] = e;
        q.push(w);
      }
    }
  }
  return t;
}

int tree_center(int count, const std::vector<PanoPair> &pairs, const std::vector<bool> &placed) {
  int first = -1;
  for (int k = 0; k < count; ++k) {
    if (placed[static_cast<std::size_t>(k)]) {
      first = k;
      break;
    }
  }
  if (first < 0) {
    return 0;
  }
  const Tree t = spanning_tree(count, pairs, placed, first);
  std::vector<std::vector<int>> adj(static_cast<std::size_t>(count));
  for (int v : t.order) {
    const int p = t.parent[static_cast<std::size_t>(v)];
    if (p >= 0) {
      adj[static_cast<std::size_t>(v)].push_back(p);
      adj[static_cast<std::size_t>(p)].push_back(v);
    }
  }
  std::vector<double> weight(static_cast<std::size_t>(count), 0.0);
  for (const PanoPair &p : pairs) {
    weight[static_cast<std::size_t>(p.i)] += p.confidence;
    weight[static_cast<std::size_t>(p.j)] += p.confidence;
  }
  int best = first;
  int best_ecc = 1 << 30;
  for (int s : t.order) {
    std::vector<int> dist(static_cast<std::size_t>(count), -1);
    std::queue<int> q;
    q.push(s);
    dist[static_cast<std::size_t>(s)] = 0;
    int ecc = 0;
    while (!q.empty()) {
      const int v = q.front();
      q.pop();
      ecc = std::max(ecc, dist[static_cast<std::size_t>(v)]);
      for (int w : adj[static_cast<std::size_t>(v)]) {
        if (dist[static_cast<std::size_t>(w)] < 0) {
          dist[static_cast<std::size_t>(w)] = dist[static_cast<std::size_t>(v)] + 1;
          q.push(w);
        }
      }
    }
    if (ecc < best_ecc || (ecc == best_ecc && weight[static_cast<std::size_t>(s)] > weight[static_cast<std::size_t>(best)])) {
      best_ecc = ecc;
      best = s;
    }
  }
  return best;
}

struct Model {
  int block = 0;
  int globals = 0;
  std::function<Entry(int image, const double *xb, const double *xg)> make;
  std::function<void(const Entry &ei, const Entry &ej, const double *xg, const Match &m, double r[4])> residual;
};

struct Solution {
  std::vector<double> x;
  double rms = 0.0;
  double max_error = 0.0;
  int residuals = 0;
  int iterations = 0;
};

double huber(double e, double delta) { return e <= delta ? e * e : 2.0 * delta * e - delta * delta; }

Solution solve_lm(const Model &model, int count, int reference, const std::vector<bool> &placed,
                  const std::vector<Match> &matches, std::vector<double> x, double delta) {
  const int nb = model.block;
  const int ng = model.globals;
  const int nparams = count * nb + ng;
  const double *xg_ptr = nullptr;
  std::vector<Entry> entries(static_cast<std::size_t>(count));
  auto rebuild = [&](const std::vector<double> &xv) {
    xg_ptr = xv.data() + count * nb;
    for (int k = 0; k < count; ++k) {
      if (placed[static_cast<std::size_t>(k)]) {
        entries[static_cast<std::size_t>(k)] = model.make(k, xv.data() + k * nb, xg_ptr);
      }
    }
  };
  auto total_cost = [&](const std::vector<double> &xv) {
    rebuild(xv);
    double c = 0.0;
    for (const Match &m : matches) {
      double r[4];
      model.residual(entries[static_cast<std::size_t>(m.i)], entries[static_cast<std::size_t>(m.j)], xg_ptr, m, r);
      c += huber(std::hypot(r[0], r[1]), delta) + huber(std::hypot(r[2], r[3]), delta);
    }
    return c;
  };
  auto active = [&](int p) {
    if (p >= count * nb) {
      return true;
    }
    const int k = p / nb;
    return k != reference && placed[static_cast<std::size_t>(k)];
  };
  double cost = total_cost(x);
  double lambda = 1e-3;
  Solution s;
  const double eps = 1e-6;
  for (int iter = 0; iter < 100; ++iter) {
    Interrupt::check();
    s.iterations = iter + 1;
    rebuild(x);
    const std::vector<Entry> base = entries;
    std::vector<double> jtj(static_cast<std::size_t>(nparams) * static_cast<std::size_t>(nparams), 0.0);
    std::vector<double> jtr(static_cast<std::size_t>(nparams), 0.0);
    std::vector<std::vector<Entry>> plus(static_cast<std::size_t>(count));
    for (int k = 0; k < count; ++k) {
      if (!placed[static_cast<std::size_t>(k)] || k == reference) {
        continue;
      }
      auto &list = plus[static_cast<std::size_t>(k)];
      list.resize(static_cast<std::size_t>(nb));
      for (int d = 0; d < nb; ++d) {
        std::vector<double> xb(x.begin() + k * nb, x.begin() + (k + 1) * nb);
        xb[static_cast<std::size_t>(d)] += eps;
        list[static_cast<std::size_t>(d)] = model.make(k, xb.data(), xg_ptr);
      }
    }
    std::vector<std::vector<Entry>> gplus(static_cast<std::size_t>(ng));
    std::vector<std::vector<double>> gx(static_cast<std::size_t>(ng));
    for (int g = 0; g < ng; ++g) {
      gx[static_cast<std::size_t>(g)].assign(x.begin() + count * nb, x.end());
      gx[static_cast<std::size_t>(g)][static_cast<std::size_t>(g)] += eps;
      auto &list = gplus[static_cast<std::size_t>(g)];
      list.resize(static_cast<std::size_t>(count));
      for (int k = 0; k < count; ++k) {
        if (placed[static_cast<std::size_t>(k)]) {
          list[static_cast<std::size_t>(k)] = model.make(k, x.data() + k * nb, gx[static_cast<std::size_t>(g)].data());
        }
      }
    }
    std::vector<int> cols;
    std::vector<double> jac;
    for (const Match &m : matches) {
      const Entry &ei = base[static_cast<std::size_t>(m.i)];
      const Entry &ej = base[static_cast<std::size_t>(m.j)];
      double r[4];
      model.residual(ei, ej, xg_ptr, m, r);
      const double e1 = std::hypot(r[0], r[1]);
      const double e2 = std::hypot(r[2], r[3]);
      const double w1 = e1 <= delta ? 1.0 : delta / e1;
      const double w2 = e2 <= delta ? 1.0 : delta / e2;
      const double w[4] = {w1, w1, w2, w2};
      cols.clear();
      jac.clear();
      auto column = [&](int p, const double rp[4]) {
        cols.push_back(p);
        for (int c = 0; c < 4; ++c) {
          jac.push_back((rp[c] - r[c]) / eps);
        }
      };
      for (int side = 0; side < 2; ++side) {
        const int k = side == 0 ? m.i : m.j;
        if (k == reference) {
          continue;
        }
        for (int d = 0; d < nb; ++d) {
          const Entry &pe = plus[static_cast<std::size_t>(k)][static_cast<std::size_t>(d)];
          double rp[4];
          model.residual(side == 0 ? pe : ei, side == 0 ? ej : pe, xg_ptr, m, rp);
          column(k * nb + d, rp);
        }
      }
      for (int g = 0; g < ng; ++g) {
        const auto &list = gplus[static_cast<std::size_t>(g)];
        double rp[4];
        model.residual(list[static_cast<std::size_t>(m.i)], list[static_cast<std::size_t>(m.j)],
                       gx[static_cast<std::size_t>(g)].data(), m, rp);
        column(count * nb + g, rp);
      }
      for (std::size_t a = 0; a < cols.size(); ++a) {
        for (int c = 0; c < 4; ++c) {
          jtr[static_cast<std::size_t>(cols[a])] += w[c] * jac[a * 4 + static_cast<std::size_t>(c)] * r[c];
        }
        for (std::size_t b = 0; b < cols.size(); ++b) {
          double sum = 0.0;
          for (int c = 0; c < 4; ++c) {
            sum += w[c] * jac[a * 4 + static_cast<std::size_t>(c)] * jac[b * 4 + static_cast<std::size_t>(c)];
          }
          jtj[static_cast<std::size_t>(cols[a]) * static_cast<std::size_t>(nparams) + static_cast<std::size_t>(cols[b])] +=
              sum;
        }
      }
    }
    for (int p = 0; p < nparams; ++p) {
      if (!active(p)) {
        for (int q = 0; q < nparams; ++q) {
          jtj[static_cast<std::size_t>(p) * static_cast<std::size_t>(nparams) + static_cast<std::size_t>(q)] = 0.0;
          jtj[static_cast<std::size_t>(q) * static_cast<std::size_t>(nparams) + static_cast<std::size_t>(p)] = 0.0;
        }
        jtj[static_cast<std::size_t>(p) * static_cast<std::size_t>(nparams) + static_cast<std::size_t>(p)] = 1.0;
        jtr[static_cast<std::size_t>(p)] = 0.0;
      }
    }
    bool improved = false;
    double new_cost = cost;
    for (int tries = 0; tries < 12; ++tries) {
      std::vector<double> a = jtj;
      std::vector<double> b(static_cast<std::size_t>(nparams));
      for (int p = 0; p < nparams; ++p) {
        const std::size_t d = static_cast<std::size_t>(p) * static_cast<std::size_t>(nparams) + static_cast<std::size_t>(p);
        a[d] += lambda * (jtj[d] + 1e-9);
        b[static_cast<std::size_t>(p)] = -jtr[static_cast<std::size_t>(p)];
      }
      std::vector<double> dx;
      if (!stitch::solve_dense(a, b, nparams, dx)) {
        lambda *= 10.0;
        continue;
      }
      std::vector<double> xn = x;
      for (int p = 0; p < nparams; ++p) {
        if (active(p)) {
          xn[static_cast<std::size_t>(p)] += dx[static_cast<std::size_t>(p)];
        }
      }
      new_cost = total_cost(xn);
      if (std::isfinite(new_cost) && new_cost < cost) {
        x = std::move(xn);
        lambda = std::max(lambda * 0.3, 1e-12);
        improved = true;
        break;
      }
      lambda *= 10.0;
    }
    if (!improved) {
      break;
    }
    const double drop = cost - new_cost;
    cost = new_cost;
    if (drop < 1e-10 * std::max(cost, 1e-12)) {
      break;
    }
  }
  rebuild(x);
  double sum = 0.0;
  for (const Match &m : matches) {
    double r[4];
    model.residual(entries[static_cast<std::size_t>(m.i)], entries[static_cast<std::size_t>(m.j)], xg_ptr, m, r);
    const double e1 = std::hypot(r[0], r[1]);
    const double e2 = std::hypot(r[2], r[3]);
    sum += e1 * e1 + e2 * e2;
    s.max_error = std::max({s.max_error, e1, e2});
    s.residuals += 2;
  }
  s.rms = s.residuals > 0 ? std::sqrt(sum / s.residuals) : 0.0;
  s.x = std::move(x);
  return s;
}

std::vector<Match> collect(const std::vector<PanoPair> &pairs, const std::vector<bool> &placed, double scale) {
  std::vector<Match> out;
  for (const PanoPair &p : pairs) {
    if (!placed[static_cast<std::size_t>(p.i)] || !placed[static_cast<std::size_t>(p.j)]) {
      continue;
    }
    for (const PointPair &q : p.points) {
      out.push_back({p.i, p.j, q.ax * scale, q.ay * scale, q.bx * scale, q.by * scale});
    }
  }
  return out;
}

Mat3 planar_matrix(MotionModel motion, const double *xb) {
  switch (motion) {
  case MotionModel::Translation:
    return {1, 0, xb[0], 0, 1, xb[1], 0, 0, 1};
  case MotionModel::Similarity:
    return {xb[0], -xb[1], xb[2], xb[1], xb[0], xb[3], 0, 0, 1};
  case MotionModel::Homography:
    break;
  }
  return {xb[0], xb[1], xb[2], xb[3], xb[4], xb[5], xb[6], xb[7], 1};
}

void planar_params(MotionModel motion, const Mat3 &m, double *xb) {
  const Mat3 h = stitch::normalize_h(m);
  switch (motion) {
  case MotionModel::Translation:
    xb[0] = h[2];
    xb[1] = h[5];
    return;
  case MotionModel::Similarity:
    xb[0] = 0.5 * (h[0] + h[4]);
    xb[1] = 0.5 * (h[3] - h[1]);
    xb[2] = h[2];
    xb[3] = h[5];
    return;
  case MotionModel::Homography:
    break;
  }
  for (int k = 0; k < 8; ++k) {
    xb[k] = h[static_cast<std::size_t>(k)];
  }
}

int block_size(MotionModel motion) {
  return motion == MotionModel::Translation ? 2 : (motion == MotionModel::Similarity ? 4 : 8);
}

std::vector<Mat3> chain(int count, const Tree &tree,
                        const std::function<Mat3(const Mat3 &, int child, int parent, int pair)> &step) {
  std::vector<Mat3> out(static_cast<std::size_t>(count), stitch::identity3());
  for (int v : tree.order) {
    const int p = tree.parent[static_cast<std::size_t>(v)];
    if (p < 0) {
      continue;
    }
    out[static_cast<std::size_t>(v)] = step(out[static_cast<std::size_t>(p)], v, p, tree.pair[static_cast<std::size_t>(v)]);
  }
  return out;
}

double view_diagonal(const PanoView &v) { return std::hypot(static_cast<double>(v.width), static_cast<double>(v.height)); }

double focal_error(const std::vector<PanoPair> &pairs, const std::vector<bool> &placed, const std::vector<double> &scale,
                   double f) {
  double total = 0.0;
  double weight = 0.0;
  for (const PanoPair &p : pairs) {
    if (!placed[static_cast<std::size_t>(p.i)] || !placed[static_cast<std::size_t>(p.j)]) {
      continue;
    }
    const double fi = f * scale[static_cast<std::size_t>(p.i)];
    const double fj = f * scale[static_cast<std::size_t>(p.j)];
    const Mat3 ki{fi, 0, 0, 0, fi, 0, 0, 0, 1};
    const Mat3 kj_inv{1 / fj, 0, 0, 0, 1 / fj, 0, 0, 0, 1};
    Mat3 m = stitch::mul3(stitch::mul3(kj_inv, p.h), ki);
    const double d = stitch::det3(m);
    if (!(d > 0)) {
      total += 10.0 * p.confidence;
      weight += p.confidence;
      continue;
    }
    m = stitch::scaled3(m, 1.0 / std::cbrt(d));
    const Mat3 mtm = stitch::mul3(stitch::transpose3(m), m);
    const Mat3 id = stitch::identity3();
    double e = 0.0;
    for (std::size_t k = 0; k < 9; ++k) {
      e += (mtm[k] - id[k]) * (mtm[k] - id[k]);
    }
    total += p.confidence * e;
    weight += p.confidence;
  }
  return weight > 0 ? total / weight : 0.0;
}

}

bool undistort_point(double k1, double radius, double x, double y, double &ox, double &oy) {
  if (k1 == 0.0) {
    ox = x;
    oy = y;
    return true;
  }
  double ux = x;
  double uy = y;
  const double inv = 1.0 / (radius * radius);
  for (int it = 0; it < 8; ++it) {
    const double f = 1.0 + k1 * (ux * ux + uy * uy) * inv;
    if (!(f > 0.05)) {
      return false;
    }
    ux = x / f;
    uy = y / f;
  }
  ox = ux;
  oy = uy;
  return true;
}

void distort_point(double k1, double radius, double x, double y, double &ox, double &oy) {
  const double f = 1.0 + k1 * (x * x + y * y) / (radius * radius);
  ox = x * f;
  oy = y * f;
}

std::vector<bool> largest_component(int count, const std::vector<PanoPair> &pairs, int &reference) {
  std::vector<int> group(static_cast<std::size_t>(count));
  std::iota(group.begin(), group.end(), 0);
  std::function<int(int)> find = [&](int v) {
    while (group[static_cast<std::size_t>(v)] != v) {
      v = group[static_cast<std::size_t>(v)] = group[static_cast<std::size_t>(group[static_cast<std::size_t>(v)])];
    }
    return v;
  };
  for (const PanoPair &p : pairs) {
    const int a = find(p.i);
    const int b = find(p.j);
    if (a != b) {
      group[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
    }
  }
  std::vector<int> size(static_cast<std::size_t>(count), 0);
  for (int k = 0; k < count; ++k) {
    ++size[static_cast<std::size_t>(find(k))];
  }
  int best = 0;
  for (int k = 0; k < count; ++k) {
    if (size[static_cast<std::size_t>(k)] > size[static_cast<std::size_t>(best)]) {
      best = k;
    }
  }
  std::vector<bool> placed(static_cast<std::size_t>(count), false);
  for (int k = 0; k < count; ++k) {
    placed[static_cast<std::size_t>(k)] = find(k) == best;
  }
  reference = tree_center(count, pairs, placed);
  return placed;
}

PanoAlignment align_planar(const std::vector<PanoView> &views, const std::vector<PanoPair> &pairs, MotionModel motion,
                           double robust) {
  PanoAlignment out;
  out.kind = AlignKind::Planar;
  out.motion = motion;
  const int count = static_cast<int>(views.size());
  if (count == 0) {
    return out;
  }
  out.placed = largest_component(count, pairs, out.reference);
  const Tree tree = spanning_tree(count, pairs, out.placed, out.reference);
  const std::vector<Mat3> init = chain(count, tree, [&](const Mat3 &parent, int child, int, int e) {
    const PanoPair &p = pairs[static_cast<std::size_t>(e)];
    Mat3 h = p.h;
    if (p.i != child) {
      Mat3 inv;
      stitch::invert3(p.h, inv);
      h = inv;
    }
    return stitch::normalize_h(stitch::mul3(parent, h));
  });
  double s = 0.0;
  for (const PanoView &v : views) {
    s = std::max(s, view_diagonal(v));
  }
  const double unit = s > 0 ? 1.0 / s : 1.0;
  const Mat3 n{unit, 0, 0, 0, unit, 0, 0, 0, 1};
  const Mat3 n_inv{1 / unit, 0, 0, 0, 1 / unit, 0, 0, 0, 1};
  const int nb = block_size(motion);
  std::vector<double> x(static_cast<std::size_t>(count * nb), 0.0);
  for (int k = 0; k < count; ++k) {
    planar_params(motion, stitch::mul3(stitch::mul3(n, init[static_cast<std::size_t>(k)]), n_inv),
                  x.data() + k * nb);
  }
  Model model;
  model.block = nb;
  model.globals = 0;
  model.make = [&](int, const double *xb, const double *) {
    Entry e;
    e.fwd = planar_matrix(motion, xb);
    if (!stitch::invert3(e.fwd, e.inv)) {
      e.inv = stitch::identity3();
    }
    return e;
  };
  model.residual = [&](const Entry &ei, const Entry &ej, const double *, const Match &m, double r[4]) {
    const Mat3 ij = stitch::mul3(ej.inv, ei.fwd);
    const Mat3 ji = stitch::mul3(ei.inv, ej.fwd);
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    const bool a = stitch::apply_h(ij, m.ix, m.iy, x0, y0);
    const bool b = stitch::apply_h(ji, m.jx, m.jy, x1, y1);
    r[0] = a ? (x0 - m.jx) / unit : 1e6;
    r[1] = a ? (y0 - m.jy) / unit : 1e6;
    r[2] = b ? (x1 - m.ix) / unit : 1e6;
    r[3] = b ? (y1 - m.iy) / unit : 1e6;
  };
  const std::vector<Match> matches = collect(pairs, out.placed, unit);
  const Solution sol = solve_lm(model, count, out.reference, out.placed, matches, x, robust);
  out.planar.assign(static_cast<std::size_t>(count), stitch::identity3());
  for (int k = 0; k < count; ++k) {
    const Mat3 m = planar_matrix(motion, sol.x.data() + k * nb);
    out.planar[static_cast<std::size_t>(k)] = stitch::normalize_h(stitch::mul3(stitch::mul3(n_inv, m), n));
  }
  out.rms = sol.rms;
  out.max_error = sol.max_error;
  out.residuals = sol.residuals;
  out.iterations = sol.iterations;
  out.ok = true;
  return out;
}

PanoAlignment align_rotation(const std::vector<PanoView> &views, const std::vector<PanoPair> &pairs, bool distortion,
                             double robust) {
  PanoAlignment out;
  out.kind = AlignKind::Rotation;
  const int count = static_cast<int>(views.size());
  if (count == 0) {
    return out;
  }
  out.placed = largest_component(count, pairs, out.reference);
  const double ref_diag = view_diagonal(views[static_cast<std::size_t>(out.reference)]);
  std::vector<double> scale(static_cast<std::size_t>(count));
  std::vector<double> radius(static_cast<std::size_t>(count));
  for (int k = 0; k < count; ++k) {
    scale[static_cast<std::size_t>(k)] = view_diagonal(views[static_cast<std::size_t>(k)]) / ref_diag;
    radius[static_cast<std::size_t>(k)] = 0.5 * view_diagonal(views[static_cast<std::size_t>(k)]);
  }
  double best_f = ref_diag;
  double best_e = 1e300;
  const double lo = std::log(0.15 * ref_diag);
  const double hi = std::log(12.0 * ref_diag);
  for (int k = 0; k <= 400; ++k) {
    const double f = std::exp(lo + (hi - lo) * k / 400.0);
    const double e = focal_error(pairs, out.placed, scale, f);
    if (e < best_e) {
      best_e = e;
      best_f = f;
    }
  }
  const Tree tree = spanning_tree(count, pairs, out.placed, out.reference);
  const std::vector<Mat3> init = chain(count, tree, [&](const Mat3 &parent, int child, int, int e) {
    const PanoPair &p = pairs[static_cast<std::size_t>(e)];
    const double fi = best_f * scale[static_cast<std::size_t>(p.i)];
    const double fj = best_f * scale[static_cast<std::size_t>(p.j)];
    const Mat3 ki{fi, 0, 0, 0, fi, 0, 0, 0, 1};
    const Mat3 kj_inv{1 / fj, 0, 0, 0, 1 / fj, 0, 0, 0, 1};
    const Mat3 rel = stitch::nearest_rotation(stitch::mul3(stitch::mul3(kj_inv, p.h), ki));
    return p.i == child ? stitch::mul3(stitch::transpose3(rel), parent) : stitch::mul3(rel, parent);
  });
  const int nb = 3;
  const int ng = 2;
  std::vector<double> x(static_cast<std::size_t>(count * nb + ng), 0.0);
  x[static_cast<std::size_t>(count * nb)] = std::log(best_f / ref_diag);
  Model model;
  model.block = nb;
  model.globals = distortion ? 2 : 1;
  if (!distortion) {
    x.pop_back();
  }
  model.make = [&](int k, const double *xb, const double *) {
    Entry e;
    e.fwd = stitch::mul3(stitch::rotation_from_vector(xb[0], xb[1], xb[2]), init[static_cast<std::size_t>(k)]);
    e.inv = stitch::transpose3(e.fwd);
    return e;
  };
  model.residual = [&](const Entry &ei, const Entry &ej, const double *xg, const Match &m, double r[4]) {
    const double f = std::exp(xg[0]) * ref_diag;
    const double k1 = distortion ? xg[1] : 0.0;
    auto project = [&](const Entry &from, const Entry &to, int a, int b, double px, double py, double &ox, double &oy) {
      double ux = 0.0;
      double uy = 0.0;
      if (!undistort_point(k1, radius[static_cast<std::size_t>(a)], px, py, ux, uy)) {
        return false;
      }
      const double fa = f * scale[static_cast<std::size_t>(a)];
      const double fb = f * scale[static_cast<std::size_t>(b)];
      const double cam[3] = {ux / fa, uy / fa, 1.0};
      double world[3];
      for (int i = 0; i < 3; ++i) {
        world[i] = from.inv[static_cast<std::size_t>(i * 3)] * cam[0] + from.inv[static_cast<std::size_t>(i * 3 + 1)] * cam[1] +
                   from.inv[static_cast<std::size_t>(i * 3 + 2)] * cam[2];
      }
      double c[3];
      for (int i = 0; i < 3; ++i) {
        c[i] = to.fwd[static_cast<std::size_t>(i * 3)] * world[0] + to.fwd[static_cast<std::size_t>(i * 3 + 1)] * world[1] +
               to.fwd[static_cast<std::size_t>(i * 3 + 2)] * world[2];
      }
      if (!(c[2] > 1e-9)) {
        return false;
      }
      distort_point(k1, radius[static_cast<std::size_t>(b)], fb * c[0] / c[2], fb * c[1] / c[2], ox, oy);
      return true;
    };
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
    const bool a = project(ei, ej, m.i, m.j, m.ix, m.iy, x0, y0);
    const bool b = project(ej, ei, m.j, m.i, m.jx, m.jy, x1, y1);
    r[0] = a ? x0 - m.jx : 1e6;
    r[1] = a ? y0 - m.jy : 1e6;
    r[2] = b ? x1 - m.ix : 1e6;
    r[3] = b ? y1 - m.iy : 1e6;
  };
  const std::vector<Match> matches = collect(pairs, out.placed, 1.0);
  const Solution sol = solve_lm(model, count, out.reference, out.placed, matches, x, robust);
  out.rotation.assign(static_cast<std::size_t>(count), stitch::identity3());
  for (int k = 0; k < count; ++k) {
    const double *xb = sol.x.data() + k * nb;
    out.rotation[static_cast<std::size_t>(k)] =
        stitch::mul3(stitch::rotation_from_vector(xb[0], xb[1], xb[2]), init[static_cast<std::size_t>(k)]);
  }
  out.focal = std::exp(sol.x[static_cast<std::size_t>(count * nb)]) * ref_diag;
  out.k1 = distortion ? sol.x[static_cast<std::size_t>(count * nb + 1)] : 0.0;
  out.rms = sol.rms;
  out.max_error = sol.max_error;
  out.residuals = sol.residuals;
  out.iterations = sol.iterations;
  out.ok = std::isfinite(out.focal) && out.focal > 0;
  return out;
}

bool wave_correct(PanoAlignment &a) {
  if (a.kind != AlignKind::Rotation) {
    return false;
  }
  std::vector<double> cov(9, 0.0);
  double down[3] = {0, 0, 0};
  int n = 0;
  for (std::size_t k = 0; k < a.rotation.size(); ++k) {
    if (!a.placed[k]) {
      continue;
    }
    const Mat3 &r = a.rotation[k];
    for (int i = 0; i < 3; ++i) {
      for (int j = 0; j < 3; ++j) {
        cov[static_cast<std::size_t>(i * 3 + j)] += r[static_cast<std::size_t>(i)] * r[static_cast<std::size_t>(j)];
      }
      down[i] += r[static_cast<std::size_t>(3 + i)];
    }
    ++n;
  }
  if (n < 2) {
    return false;
  }
  std::vector<double> values;
  std::vector<double> vectors;
  stitch::jacobi_eigen(cov, 3, values, vectors);
  std::vector<int> order{0, 1, 2};
  std::sort(order.begin(), order.end(), [&](int x, int y) { return values[static_cast<std::size_t>(x)] < values[static_cast<std::size_t>(y)]; });
  const double largest = values[static_cast<std::size_t>(order[2])];
  const double middle = values[static_cast<std::size_t>(order[1])];
  if (!(largest > 0) || middle / largest < 0.02) {
    return false;
  }
  double y[3];
  for (int i = 0; i < 3; ++i) {
    y[i] = vectors[static_cast<std::size_t>(i * 3 + order[0])];
  }
  const double down_norm = std::sqrt(down[0] * down[0] + down[1] * down[1] + down[2] * down[2]);
  double agree = (y[0] * down[0] + y[1] * down[1] + y[2] * down[2]) / std::max(down_norm, 1e-12);
  if (agree < 0) {
    for (double &v : y) {
      v = -v;
    }
    agree = -agree;
  }
  if (agree < std::cos(45.0 * 3.141592653589793 / 180.0)) {
    return false;
  }
  const Mat3 &ref = a.rotation[static_cast<std::size_t>(a.reference)];
  double z[3] = {ref[6], ref[7], ref[8]};
  const double d = z[0] * y[0] + z[1] * y[1] + z[2] * y[2];
  for (int i = 0; i < 3; ++i) {
    z[i] -= d * y[i];
  }
  const double zn = std::sqrt(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
  if (!(zn > 1e-9)) {
    return false;
  }
  for (double &v : z) {
    v /= zn;
  }
  const double x[3] = {y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2], y[0] * z[1] - y[1] * z[0]};
  const Mat3 w{x[0], x[1], x[2], y[0], y[1], y[2], z[0], z[1], z[2]};
  const Mat3 wt = stitch::transpose3(w);
  for (std::size_t k = 0; k < a.rotation.size(); ++k) {
    a.rotation[k] = stitch::mul3(a.rotation[k], wt);
  }
  return true;
}

}
