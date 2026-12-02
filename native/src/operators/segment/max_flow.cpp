#include "editor/operators/segment/max_flow.hpp"

#include <algorithm>
#include <cmath>

namespace editor {

namespace {

constexpr float kEps = 1e-5f;

}

FlowGraph::FlowGraph(std::size_t nodes, std::size_t edges_hint)
    : tr_cap_(nodes, 0.0f), parent_(nodes, kNone), sink_(nodes, 0), active_(nodes, 0), ts_(nodes, 0),
      dist_(nodes, 0) {
  pending_.reserve(edges_hint);
}

void FlowGraph::add_terminal(std::uint32_t node, float source, float sink) {
  const float delta = tr_cap_[node];
  if (delta > 0.0f) {
    source += delta;
  } else {
    sink -= delta;
  }
  flow_ += std::min(source, sink);
  tr_cap_[node] = source - sink;
}

void FlowGraph::add_edge(std::uint32_t a, std::uint32_t b, float cap, float rev_cap) {
  pending_.push_back({a, b, cap, rev_cap});
}

void FlowGraph::build() {
  const std::size_t n = nodes();
  first_.assign(n + 1, 0);
  for (const Pending &e : pending_) {
    ++first_[e.a + 1];
    ++first_[e.b + 1];
  }
  for (std::size_t i = 0; i < n; ++i) {
    first_[i + 1] += first_[i];
  }
  const std::size_t arcs = pending_.size() * 2;
  head_.resize(arcs);
  sister_.resize(arcs);
  rcap_.resize(arcs);
  std::vector<std::uint32_t> fill(first_.begin(), first_.end() - 1);
  for (const Pending &e : pending_) {
    const std::uint32_t x = fill[e.a]++;
    const std::uint32_t y = fill[e.b]++;
    head_[x] = e.b;
    head_[y] = e.a;
    rcap_[x] = e.cap;
    rcap_[y] = e.rev;
    sister_[x] = y;
    sister_[y] = x;
  }
  std::vector<Pending>().swap(pending_);
}

bool FlowGraph::stop() {
  if (cancel_ && (++steps_ & 1023u) == 0 && cancel_()) {
    cancelled_ = true;
  }
  return cancelled_;
}

void FlowGraph::activate(std::uint32_t node) {
  if (!active_[node]) {
    active_[node] = 1;
    queue_.push_back(node);
  }
}

double FlowGraph::solve(Solver solver) {
  build();
  if (solver == Solver::Auto) {
    bool source = false;
    bool sink = false;
    for (float c : tr_cap_) {
      source = source || c > kEps;
      sink = sink || c < -kEps;
    }
    solver = nodes() >= 256 && source && sink ? Solver::PushRelabel : Solver::BoykovKolmogorov;
  }
  return solver == Solver::PushRelabel ? solve_push_relabel() : solve_bk();
}

double FlowGraph::solve_bk() {
  const std::uint32_t n = static_cast<std::uint32_t>(nodes());
  queue_.clear();
  queue_head_ = 0;
  for (std::uint32_t i = 0; i < n; ++i) {
    active_[i] = 0;
    ts_[i] = 0;
    if (std::abs(tr_cap_[i]) > kEps) {
      sink_[i] = tr_cap_[i] < 0.0f ? 1 : 0;
      parent_[i] = kTerminal;
      dist_[i] = 1;
      activate(i);
    } else {
      parent_[i] = kNone;
    }
  }
  time_ = 0;
  std::uint32_t current = kNone;
  for (;;) {
    if (stop()) {
      return flow_;
    }
    std::uint32_t i = current;
    if (i == kNone || parent_[i] == kNone) {
      current = kNone;
      i = kNone;
      while (queue_head_ < queue_.size()) {
        const std::uint32_t q = queue_[queue_head_++];
        active_[q] = 0;
        if (parent_[q] != kNone) {
          i = q;
          break;
        }
      }
      if (queue_head_ == queue_.size()) {
        queue_.clear();
        queue_head_ = 0;
      }
      if (i == kNone) {
        break;
      }
    }
    std::uint32_t contact = kNone;
    const bool in_sink = sink_[i] != 0;
    for (std::uint32_t a = first_[i]; a < first_[i + 1]; ++a) {
      const float cap = in_sink ? rcap_[sister_[a]] : rcap_[a];
      if (cap <= kEps) {
        continue;
      }
      const std::uint32_t j = head_[a];
      if (parent_[j] == kNone) {
        sink_[j] = in_sink ? 1 : 0;
        parent_[j] = sister_[a];
        ts_[j] = ts_[i];
        dist_[j] = dist_[i] + 1;
        activate(j);
      } else if ((sink_[j] != 0) != in_sink) {
        contact = in_sink ? sister_[a] : a;
        break;
      } else if (ts_[j] <= ts_[i] && dist_[j] > dist_[i]) {
        parent_[j] = sister_[a];
        ts_[j] = ts_[i];
        dist_[j] = dist_[i] + 1;
      }
    }
    if (contact == kNone) {
      current = kNone;
      continue;
    }
    current = i;
    ++time_;
    augment(contact);
    for (std::size_t k = 0; k < orphans_.size(); ++k) {
      adopt(orphans_[k]);
    }
    orphans_.clear();
  }
  return flow_;
}

void FlowGraph::augment(std::uint32_t m) {
  const std::uint32_t u = head_[sister_[m]];
  const std::uint32_t v = head_[m];
  float b = rcap_[m];
  std::uint32_t x = u;
  for (std::uint32_t a = parent_[x]; a != kTerminal; a = parent_[x]) {
    b = std::min(b, rcap_[sister_[a]]);
    x = head_[a];
  }
  b = std::min(b, tr_cap_[x]);
  x = v;
  for (std::uint32_t a = parent_[x]; a != kTerminal; a = parent_[x]) {
    b = std::min(b, rcap_[a]);
    x = head_[a];
  }
  b = std::min(b, -tr_cap_[x]);
  rcap_[sister_[m]] += b;
  rcap_[m] -= b;
  x = u;
  for (std::uint32_t a = parent_[x]; a != kTerminal; a = parent_[x]) {
    rcap_[a] += b;
    rcap_[sister_[a]] -= b;
    const std::uint32_t up = head_[a];
    if (rcap_[sister_[a]] <= kEps) {
      parent_[x] = kOrphan;
      orphans_.push_back(x);
    }
    x = up;
  }
  tr_cap_[x] -= b;
  if (tr_cap_[x] <= kEps) {
    parent_[x] = kOrphan;
    orphans_.push_back(x);
  }
  x = v;
  for (std::uint32_t a = parent_[x]; a != kTerminal; a = parent_[x]) {
    rcap_[sister_[a]] += b;
    rcap_[a] -= b;
    const std::uint32_t up = head_[a];
    if (rcap_[a] <= kEps) {
      parent_[x] = kOrphan;
      orphans_.push_back(x);
    }
    x = up;
  }
  tr_cap_[x] += b;
  if (tr_cap_[x] >= -kEps) {
    parent_[x] = kOrphan;
    orphans_.push_back(x);
  }
  flow_ += b;
}

void FlowGraph::adopt(std::uint32_t i) {
  const bool in_sink = sink_[i] != 0;
  std::uint32_t best = kNone;
  std::uint32_t d_min = 0xffffffffu;
  for (std::uint32_t a = first_[i]; a < first_[i + 1]; ++a) {
    const float cap = in_sink ? rcap_[a] : rcap_[sister_[a]];
    const std::uint32_t j = head_[a];
    if (cap <= kEps || (sink_[j] != 0) != in_sink || parent_[j] == kNone) {
      continue;
    }
    std::uint32_t d = 0;
    std::uint32_t k = j;
    bool rooted = true;
    for (;;) {
      if (ts_[k] == time_) {
        d += dist_[k];
        break;
      }
      const std::uint32_t pa = parent_[k];
      ++d;
      if (pa == kTerminal) {
        ts_[k] = time_;
        dist_[k] = 1;
        break;
      }
      if (pa == kOrphan) {
        rooted = false;
        break;
      }
      k = head_[pa];
    }
    if (!rooted) {
      continue;
    }
    if (d < d_min) {
      best = a;
      d_min = d;
    }
    std::uint32_t dd = d;
    for (k = j; ts_[k] != time_; k = head_[parent_[k]]) {
      ts_[k] = time_;
      dist_[k] = dd--;
    }
  }
  if (best != kNone) {
    parent_[i] = best;
    ts_[i] = time_;
    dist_[i] = d_min + 1;
    return;
  }
  parent_[i] = kNone;
  for (std::uint32_t a = first_[i]; a < first_[i + 1]; ++a) {
    const std::uint32_t j = head_[a];
    const std::uint32_t pj = parent_[j];
    if ((sink_[j] != 0) != in_sink || pj == kNone) {
      continue;
    }
    const float cap = in_sink ? rcap_[a] : rcap_[sister_[a]];
    if (cap > kEps) {
      activate(j);
    }
    if (pj != kTerminal && pj != kOrphan && head_[pj] == i) {
      parent_[j] = kOrphan;
      orphans_.push_back(j);
    }
  }
}

double FlowGraph::solve_push_relabel() {
  const std::uint32_t n = static_cast<std::uint32_t>(nodes());
  const std::uint32_t source_height = n + 2;
  const std::uint32_t kUnreached = 0xffffffffu;
  std::vector<float> back(n, 0.0f);
  std::vector<double> excess(n, 0.0);
  for (std::uint32_t i = 0; i < n; ++i) {
    active_[i] = 0;
    if (tr_cap_[i] > kEps) {
      back[i] = tr_cap_[i];
      excess[i] = tr_cap_[i];
      tr_cap_[i] = 0.0f;
    }
  }
  global_relabel(source_height, back);
  queue_.clear();
  queue_head_ = 0;
  for (std::uint32_t i = 0; i < n; ++i) {
    if (excess[i] > kEps) {
      activate(i);
    }
  }
  std::size_t work = 0;
  const std::size_t frequency = rcap_.size() * 2 + n;
  while (queue_head_ < queue_.size()) {
    if (stop()) {
      return flow_;
    }
    const std::uint32_t i = queue_[queue_head_++];
    if (queue_head_ == queue_.size()) {
      queue_.clear();
      queue_head_ = 0;
    }
    active_[i] = 0;
    while (excess[i] > kEps) {
      if (dist_[i] == 1 && tr_cap_[i] < -kEps) {
        const float delta = std::min(static_cast<float>(excess[i]), -tr_cap_[i]);
        tr_cap_[i] += delta;
        excess[i] -= delta;
        flow_ += delta;
        if (excess[i] <= kEps) {
          break;
        }
      }
      if (dist_[i] == source_height + 1 && back[i] > kEps) {
        const float delta = std::min(static_cast<float>(excess[i]), back[i]);
        back[i] -= delta;
        tr_cap_[i] += delta;
        excess[i] -= delta;
        if (excess[i] <= kEps) {
          break;
        }
      }
      for (std::uint32_t a = parent_[i]; a < first_[i + 1]; ++a) {
        const std::uint32_t j = head_[a];
        ++work;
        if (rcap_[a] > kEps && dist_[j] != kUnreached && dist_[j] + 1 == dist_[i]) {
          const float delta = std::min(static_cast<float>(excess[i]), rcap_[a]);
          rcap_[a] -= delta;
          rcap_[sister_[a]] += delta;
          excess[i] -= delta;
          excess[j] += delta;
          if (excess[j] > kEps) {
            activate(j);
          }
          if (excess[i] <= kEps) {
            break;
          }
        }
        parent_[i] = a + 1;
      }
      if (excess[i] <= kEps) {
        break;
      }
      std::uint32_t height = tr_cap_[i] < -kEps ? 0 : kUnreached;
      if (back[i] > kEps) {
        height = std::min(height, source_height);
      }
      for (std::uint32_t a = first_[i]; a < first_[i + 1]; ++a) {
        ++work;
        if (rcap_[a] > kEps) {
          height = std::min(height, dist_[head_[a]]);
        }
      }
      if (height == kUnreached) {
        break;
      }
      dist_[i] = height + 1;
      parent_[i] = first_[i];
    }
    if (work >= frequency) {
      global_relabel(source_height, back);
      work = 0;
    }
  }
  std::fill(parent_.begin(), parent_.end(), kNone);
  std::fill(sink_.begin(), sink_.end(), 1);
  queue_.clear();
  for (std::uint32_t i = 0; i < n; ++i) {
    if (tr_cap_[i] > kEps) {
      parent_[i] = kTerminal;
      sink_[i] = 0;
      queue_.push_back(i);
    }
  }
  for (std::size_t k = 0; k < queue_.size(); ++k) {
    const std::uint32_t i = queue_[k];
    for (std::uint32_t a = first_[i]; a < first_[i + 1]; ++a) {
      const std::uint32_t j = head_[a];
      if (rcap_[a] > kEps && parent_[j] == kNone) {
        parent_[j] = kTerminal;
        sink_[j] = 0;
        queue_.push_back(j);
      }
    }
  }
  queue_.clear();
  return flow_;
}

void FlowGraph::global_relabel(std::uint32_t source_height, const std::vector<float> &back) {
  const std::uint32_t n = static_cast<std::uint32_t>(nodes());
  const std::uint32_t kUnreached = 0xffffffffu;
  std::fill(dist_.begin(), dist_.end(), kUnreached);
  for (std::uint32_t i = 0; i < n; ++i) {
    parent_[i] = first_[i];
  }
  std::vector<std::uint32_t> bfs;
  bfs.reserve(n);
  for (std::uint32_t i = 0; i < n; ++i) {
    if (tr_cap_[i] < -kEps) {
      dist_[i] = 1;
      bfs.push_back(i);
    }
  }
  auto spread = [&](std::size_t from) {
    for (std::size_t k = from; k < bfs.size(); ++k) {
      const std::uint32_t i = bfs[k];
      for (std::uint32_t a = first_[i]; a < first_[i + 1]; ++a) {
        const std::uint32_t j = head_[a];
        if (rcap_[sister_[a]] > kEps && dist_[j] == kUnreached) {
          dist_[j] = dist_[i] + 1;
          bfs.push_back(j);
        }
      }
    }
  };
  spread(0);
  const std::size_t second = bfs.size();
  for (std::uint32_t i = 0; i < n; ++i) {
    if (back[i] > kEps && dist_[i] == kUnreached) {
      dist_[i] = source_height + 1;
      bfs.push_back(i);
    }
  }
  spread(second);
}

}
