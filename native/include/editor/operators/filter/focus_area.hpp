#pragma once

#include <cstdint>
#include <vector>

namespace editor {

class ThreadPool;

struct FocusAreaSpec {
  double range = -1.0;
  double noise = 0.0;
  bool soften = true;
};

std::vector<std::uint8_t> focus_area_mask(const std::uint8_t *rgba, int width, int height, const FocusAreaSpec &spec,
                                          ThreadPool &pool);

}
