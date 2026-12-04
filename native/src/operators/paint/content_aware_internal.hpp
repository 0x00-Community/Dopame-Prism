#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;

namespace content_aware_internal {

constexpr int kBand = 8;
constexpr int kChannels = 6;
constexpr int kFeatures = 8;
constexpr float kGradientWeight = 1.5f;
constexpr int kTextureRadius = 2;
constexpr float kTextureWeight = 2.0f;

struct Level {
  int w = 0;
  int h = 0;
  std::vector<float> img;
  std::vector<float> feat;
  float texture = 0;
  std::vector<std::uint8_t> hole;
  std::vector<std::uint8_t> allow;
  std::vector<std::uint8_t> center_ok;
  std::vector<int> centers;
  std::vector<std::uint8_t> target;
  std::vector<int> targets;
  std::vector<std::size_t> band_start;
  std::vector<int> holes;

  std::size_t at(int x, int y) const { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + x; }
};

void features(Level &l, bool all);

struct Adaptation {
  float rotation = 0.0f;
  float scale = 1.0f;
  bool mirror = false;
  float gain = 1.0f;
  float bias = 0.0f;
  bool anchored = false;
  float anchor_x = 0.0f;
  float anchor_y = 0.0f;
  float reach = 0.0f;
};

struct Placement {
  float x = 0.0f;
  float y = 0.0f;
  float angle = 0.0f;
  float scale = 1.0f;
  bool flip = false;
  bool exact = true;
  float m[4] = {1.0f, 0.0f, 0.0f, 1.0f};
};

struct Tone {
  float gain[3] = {1.0f, 1.0f, 1.0f};
  float bias[3] = {0.0f, 0.0f, 0.0f};
};

struct Winner {
  bool ok = false;
  Placement at;
  float gain[3] = {1.0f, 1.0f, 1.0f};
};

void place(Placement &p);
bool source_step(const Level &l, const Winner &w, int ox, int oy, float out[4]);

class TransformMatcher {
public:
  TransformMatcher(Level &l, int r, std::uint32_t seed, const Adaptation &a, ThreadPool &pool);

  void set_known(std::vector<std::uint8_t> *known) { known_ = known; }
  void set_winners(std::vector<Winner> *winners);
  void carry(const TransformMatcher &coarse);
  void randomize(std::uint32_t round);
  void search(int pass);
  void vote(bool winner = false);

private:
  template <typename F> void each_target(const F &fn);
  int need(const Placement &c) const;
  bool valid(int p, const Placement &c) const;
  float distance(int p, const Placement &c, float bound, Tone &tone) const;
  template <bool Exact, bool Toned> float distance_as(int p, const Placement &c, float bound, Tone &tone) const;
  void sample(const Placement &c, int dx, int dy, float *out) const;
  Tone tone_of(std::size_t t) const { return toned_ ? tone_[t] : Tone{}; }
  void try_candidate(int p, std::size_t t, const Placement &c, const Tone &prior);
  void improve(int p, std::size_t t, int nx, int ny, int y0, int y1, int ox, int oy);
  void random_search(int p, std::size_t t, std::uint32_t pass);
  Placement random_placement(int p, std::uint32_t h) const;
  float wrap(float angle) const;
  float sigma2() const;

  Level &l_;
  int r_;
  std::uint32_t seed_;
  Adaptation a_;
  ThreadPool &pool_;
  bool toned_ = false;
  bool moves_ = false;
  std::vector<int> tid_;
  std::vector<std::uint8_t> clear_;
  std::vector<Placement> match_;
  std::vector<Tone> tone_;
  std::vector<float> dist_;
  std::vector<std::uint8_t> set_;
  std::vector<float> weight_;
  std::vector<std::uint8_t> *known_ = nullptr;
  std::vector<Winner> *winners_ = nullptr;
};

}
}
