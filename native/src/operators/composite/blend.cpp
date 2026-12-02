#include "editor/operators/composite/blend.hpp"

namespace editor {

float blend_channel(BlendMode mode, float cb, float cs) {
  return dispatch_blend(mode, [&](auto m) { return blend_channel_t<decltype(m)::value>(cb, cs); });
}

void blend_pixel(BlendMode mode, const float *cb, const float *cs, float *out) {
  dispatch_blend(mode, [&](auto m) { blend_pixel_t<decltype(m)::value>(cb, cs, out); });
}

void composite_pixel(BlendMode mode, float *dst_rgb, float &dst_a, const float *src_rgb, float src_a, float fill, int x,
                     int y) {
  dispatch_blend(mode,
                 [&](auto m) { composite_pixel_t<decltype(m)::value>(dst_rgb, dst_a, src_rgb, src_a, fill, x, y); });
}

}
