#include "editor/operators/geometry/resample_rows.hpp"

#include "editor/base/status.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>

namespace editor {

namespace {

constexpr int kBandRows = 64;

void premultiply16(const std::uint16_t *px, int n, float *out) {
  constexpr float kScale = 1.0f / 65535.0f;
  for (int i = 0; i < n; ++i) {
    const float a = static_cast<float>(px[i * 4 + 3]) * kScale;
    out[i * 4] = static_cast<float>(px[i * 4]) * kScale * a;
    out[i * 4 + 1] = static_cast<float>(px[i * 4 + 1]) * kScale * a;
    out[i * 4 + 2] = static_cast<float>(px[i * 4 + 2]) * kScale * a;
    out[i * 4 + 3] = a;
  }
}

void filter_row(const ResampleAxis &ax, const float *prow, int n, float *out) {
  for (int x = 0; x < n; ++x) {
    const std::size_t xi = static_cast<std::size_t>(x);
    const float *w = ax.weight.data() + ax.offset[xi];
    const float *p = prow + static_cast<std::size_t>(ax.first[xi]) * 4;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
    for (int k = 0; k < ax.count[xi]; ++k) {
      r += w[k] * p[k * 4];
      g += w[k] * p[k * 4 + 1];
      b += w[k] * p[k * 4 + 2];
      a += w[k] * p[k * 4 + 3];
    }
    out[x * 4] = r;
    out[x * 4 + 1] = g;
    out[x * 4 + 2] = b;
    out[x * 4 + 3] = a;
  }
}

inline float unit(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

void unpremultiply(const float *acc, int n, float *px) {
  for (int i = 0; i < n; ++i) {
    const float a = acc[i * 4 + 3];
    if (!(a * 65535.0f >= 0.5f)) {
      px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = px[i * 4 + 3] = 0.0f;
      continue;
    }
    px[i * 4] = unit(acc[i * 4] / a);
    px[i * 4 + 1] = unit(acc[i * 4 + 1] / a);
    px[i * 4 + 2] = unit(acc[i * 4 + 2] / a);
    px[i * 4 + 3] = unit(a);
  }
}

}

RowResamplerF32::RowResamplerF32(int src_w, int src_h, int dst_w, int dst_h, Resample mode, Source source,
                               ThreadPool &pool)
    : src_w_(src_w), src_h_(src_h), dst_w_(dst_w), dst_h_(dst_h), ax_(resample_axis(src_w, dst_w, mode)),
      ay_(resample_axis(src_h, dst_h, mode)), source_(std::move(source)), pool_(pool) {}

void RowResamplerF32::fill_to(int last) {
  const std::size_t src_line = static_cast<std::size_t>(src_w_) * 4;
  const std::size_t dst_line = static_cast<std::size_t>(dst_w_) * 4;
  while (next_ <= last && next_ < src_h_) {
    const int rows = std::min(kBandRows, src_h_ - next_);
    band_.resize(src_line * static_cast<std::size_t>(rows));
    source_(next_, rows, band_.data());
    const std::size_t at = rows_.size();
    rows_.resize(at + static_cast<std::size_t>(rows));
    pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
      std::vector<float> prow(src_line);
      premultiply16(band_.data() + r * src_line, src_w_, prow.data());
      std::vector<float> &out = rows_[at + r];
      out.resize(dst_line);
      filter_row(ax_, prow.data(), dst_w_, out.data());
    });
    next_ += rows;
  }
}

void RowResamplerF32::read(int y, int rows, float *rgba) {
  if (y <= last_read_ || y < 0 || rows < 1 || y + rows > dst_h_) {
    fail(StatusCode::InternalError, "Float32 resampler rows must be read once, in order");
  }
  last_read_ = y + rows - 1;
  int keep = src_h_;
  int need = 0;
  for (int oy = y; oy <= last_read_; ++oy) {
    const std::size_t i = static_cast<std::size_t>(oy);
    keep = std::min(keep, ay_.first[i]);
    need = std::max(need, ay_.first[i] + ay_.count[i] - 1);
  }
  if (keep < first_) {
    fail(StatusCode::InternalError, "Float32 resampler rows went backwards");
  }
  fill_to(need);
  while (first_ < keep && !rows_.empty()) {
    rows_.pop_front();
    ++first_;
  }
  std::size_t held = band_.capacity() * sizeof(std::uint16_t);
  for (const std::vector<float> &r : rows_) {
    held += r.capacity() * sizeof(float);
  }
  peak_ = std::max(peak_, held);
  const std::size_t dst_line = static_cast<std::size_t>(dst_w_) * 4;
  pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
    const std::size_t oy = static_cast<std::size_t>(y) + r;
    std::vector<float> acc(dst_line, 0.0f);
    const float *w = ay_.weight.data() + ay_.offset[oy];
    for (int k = 0; k < ay_.count[oy]; ++k) {
      const float *h = rows_[static_cast<std::size_t>(ay_.first[oy] + k - first_)].data();
      const float wk = w[k];
      for (std::size_t i = 0; i < dst_line; ++i) {
        acc[i] += wk * h[i];
      }
    }
    unpremultiply(acc.data(), dst_w_, rgba + r * dst_line);
  });
}

}
