#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace editor {

class FlowGraph {
public:
  explicit FlowGraph(std::size_t nodes, std::size_t edges_hint = 0);

  std::size_t nodes() const { return tr_cap_.size(); }
  void add_terminal(std::uint32_t node, float source, float sink);
  void add_edge(std::uint32_t a, std::uint32_t b, float cap, float rev_cap);
  enum class Solver : std::uint8_t { Auto, BoykovKolmogorov, PushRelabel };
  double solve(Solver solver = Solver::Auto);
  bool source_side(std::uint32_t node) const { return parent_[node] != kNone && !sink_[node]; }
  void set_cancel(std::function<bool()> cancel) { cancel_ = std::move(cancel); }
  bool cancelled() const { return cancelled_; }

private:
  static constexpr std::uint32_t kNone = 0xffffffffu;
  static constexpr std::uint32_t kTerminal = 0xfffffffeu;
  static constexpr std::uint32_t kOrphan = 0xfffffffdu;

  struct Pending {
    std::uint32_t a;
    std::uint32_t b;
    float cap;
    float rev;
  };

  void build();
  double solve_bk();
  double solve_push_relabel();
  void global_relabel(std::uint32_t source_height, const std::vector<float> &back);
  void augment(std::uint32_t arc);
  void adopt(std::uint32_t node);
  void activate(std::uint32_t node);

  std::vector<Pending> pending_;
  std::vector<std::uint32_t> first_;
  std::vector<std::uint32_t> head_;
  std::vector<std::uint32_t> sister_;
  std::vector<float> rcap_;
  std::vector<float> tr_cap_;
  std::vector<std::uint32_t> parent_;
  std::vector<std::uint8_t> sink_;
  std::vector<std::uint8_t> active_;
  std::vector<std::uint32_t> ts_;
  std::vector<std::uint32_t> dist_;
  std::vector<std::uint32_t> queue_;
  std::size_t queue_head_ = 0;
  std::vector<std::uint32_t> orphans_;
  std::uint32_t time_ = 0;
  std::function<bool()> cancel_;
  bool cancelled_ = false;
  std::uint32_t steps_ = 0;
  bool stop();
  double flow_ = 0.0;
};

}
