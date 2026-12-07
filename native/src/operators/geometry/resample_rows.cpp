#include "editor/operators/geometry/resample_rows.hpp"

#include "editor/base/status.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>

namespace editor {

namespace {

constexpr int kBandRows = 64;
constexpr int kScatterRows = 32;
constexpr std::size_t kBandBytes = std::size_t{16} << 20;
constexpr std::size_t kChunk = 4096;

void premultiply16(const std::uint16_t *px, int n, double *out) {
  constexpr double kScale = 1.0 / 65535.0;
  for (int i = 0; i < n; ++i) {
    const double a = static_cast<double>(px[i * 4 + 3]) * kScale;
    out[i * 4] = static_cast<double>(px[i * 4]) * kScale * a;
    out[i * 4 + 1] = static_cast<double>(px[i * 4 + 1]) * kScale * a;
    out[i * 4 + 2] = static_cast<double>(px[i * 4 + 2]) * kScale * a;
    out[i * 4 + 3] = a;
  }
}

void filter_row(const ResampleTaps &ax, const double *prow, int n, double *out) {
  for (int x = 0; x < n; ++x) {
    const std::size_t xi = static_cast<std::size_t>(x);
    const double *w = ax.weight.data() + ax.offset[xi];
    const double *p = prow + static_cast<std::size_t>(ax.first[xi]) * 4;
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    double a = 0.0;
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

inline double unit(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

void emit(const double *acc, int n, float *px, RowResamplerF32::Output output) {
  const bool straight = output == RowResamplerF32::Output::Straight;
  for (int i = 0; i < n; ++i) {
    const double a = acc[i * 4 + 3];
    if (!(a > 0.0) || (straight && !(a * 65535.0 >= 0.5))) {
      px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = px[i * 4 + 3] = 0.0f;
      continue;
    }
    const double cover = straight ? 1.0 : unit(a);
    for (int c = 0; c < 3; ++c) {
      px[i * 4 + c] = static_cast<float>(unit(acc[i * 4 + c] / a) * cover);
    }
    px[i * 4 + 3] = static_cast<float>(unit(a));
  }
}

}

RowResamplerF32::RowResamplerF32(int src_w, int src_h, int dst_w, int dst_h, Resample mode, Source source,
                                 ThreadPool &pool)
    : src_w_(src_w), src_h_(src_h), dst_w_(dst_w), dst_h_(dst_h), ax_(resample_taps(src_w, dst_w, mode)),
      ay_(resample_taps(src_h, dst_h, mode)), source_(std::move(source)), pool_(pool) {
  keep_from_.assign(static_cast<std::size_t>(dst_h_), src_h_);
  int low = src_h_;
  for (int oy = dst_h_ - 1; oy >= 0; --oy) {
    low = std::min(low, ay_.first[static_cast<std::size_t>(oy)]);
    keep_from_[static_cast<std::size_t>(oy)] = low;
  }
  scatter_ = src_h_ > 2 * dst_h_;
  std::size_t rows = kBandBytes / (static_cast<std::size_t>(src_w_) * 8);
  if (scatter_) {
    rows = std::min(rows, kBandBytes / (static_cast<std::size_t>(dst_w_) * 32));
  }
  band_rows_ = static_cast<int>(std::clamp<std::size_t>(rows, 1, scatter_ ? kScatterRows : kBandRows));
}

int RowResamplerF32::load_band() {
  const int n = std::min(band_rows_, src_h_ - next_);
  band_.resize(static_cast<std::size_t>(src_w_) * 4 * static_cast<std::size_t>(n));
  source_(next_, n, band_.data());
  return n;
}

void RowResamplerF32::account() {
  std::size_t held = band_.capacity() * sizeof(std::uint16_t) + filtered_.capacity() * sizeof(double);
  for (const std::vector<double> &r : rows_) {
    held += r.capacity() * sizeof(double);
  }
  for (const auto &entry : open_) {
    held += entry.second.capacity() * sizeof(double);
  }
  peak_ = std::max(peak_, held);
}

void RowResamplerF32::gather_to(int last) {
  const std::size_t src_line = static_cast<std::size_t>(src_w_) * 4;
  const std::size_t dst_line = static_cast<std::size_t>(dst_w_) * 4;
  while (next_ <= last && next_ < src_h_) {
    const int n = load_band();
    const std::size_t at = rows_.size();
    rows_.resize(at + static_cast<std::size_t>(n));
    pool_.parallel_for(static_cast<std::size_t>(n), [&](std::size_t r) {
      std::vector<double> prow(src_line);
      premultiply16(band_.data() + r * src_line, src_w_, prow.data());
      std::vector<double> &out = rows_[at + r];
      out.resize(dst_line);
      filter_row(ax_, prow.data(), dst_w_, out.data());
    });
    next_ += n;
    account();
  }
}

void RowResamplerF32::scatter_to(int last, int from) {
  const std::size_t src_line = static_cast<std::size_t>(src_w_) * 4;
  const std::size_t dst_line = static_cast<std::size_t>(dst_w_) * 4;
  const std::size_t chunks = (dst_line + kChunk - 1) / kChunk;
  std::vector<int> touched;
  while (next_ <= last && next_ < src_h_) {
    const int s0 = next_;
    const int n = load_band();
    const int s1 = s0 + n;
    filtered_.resize(dst_line * static_cast<std::size_t>(n));
    pool_.parallel_for(static_cast<std::size_t>(n), [&](std::size_t r) {
      std::vector<double> prow(src_line);
      premultiply16(band_.data() + r * src_line, src_w_, prow.data());
      filter_row(ax_, prow.data(), dst_w_, filtered_.data() + r * dst_line);
    });
    next_ = s1;
    touched.clear();
    for (int oy = from; oy < dst_h_ && keep_from_[static_cast<std::size_t>(oy)] < s1; ++oy) {
      const std::size_t i = static_cast<std::size_t>(oy);
      if (ay_.first[i] < s1 && ay_.first[i] + ay_.count[i] > s0) {
        touched.push_back(oy);
        open_.try_emplace(oy, dst_line, 0.0);
      }
    }
    account();
    pool_.parallel_for(touched.size() * chunks, [&](std::size_t job) {
      const int oy = touched[job / chunks];
      const std::size_t i0 = (job % chunks) * kChunk;
      const std::size_t i1 = std::min(dst_line, i0 + kChunk);
      const std::size_t i = static_cast<std::size_t>(oy);
      double *acc = open_.find(oy)->second.data();
      const double *w = ay_.weight.data() + ay_.offset[i];
      const int k0 = std::max(0, s0 - ay_.first[i]);
      const int k1 = std::min(ay_.count[i], s1 - ay_.first[i]);
      for (int k = k0; k < k1; ++k) {
        const double wk = w[k];
        const double *h = filtered_.data() + static_cast<std::size_t>(ay_.first[i] + k - s0) * dst_line;
        for (std::size_t x = i0; x < i1; ++x) {
          acc[x] += wk * h[x];
        }
      }
    });
  }
}

void RowResamplerF32::read(int y, int rows, float *rgba, Output output) {
  if (y <= last_read_ || y < 0 || rows < 1 || y + rows > dst_h_) {
    fail(StatusCode::InternalError, "Float32 resampler rows must be read once, in order");
  }
  last_read_ = y + rows - 1;
  int need = 0;
  for (int oy = y; oy <= last_read_; ++oy) {
    const std::size_t i = static_cast<std::size_t>(oy);
    need = std::max(need, ay_.first[i] + ay_.count[i] - 1);
  }
  const std::size_t dst_line = static_cast<std::size_t>(dst_w_) * 4;
  if (scatter_) {
    scatter_to(need, y);
    std::vector<double *> acc(static_cast<std::size_t>(rows));
    for (int r = 0; r < rows; ++r) {
      auto it = open_.find(y + r);
      if (it == open_.end()) {
        fail(StatusCode::InternalError, "Float32 resampler lost a destination row");
      }
      acc[static_cast<std::size_t>(r)] = it->second.data();
    }
    pool_.parallel_for(static_cast<std::size_t>(rows),
                       [&](std::size_t r) { emit(acc[r], dst_w_, rgba + r * dst_line, output); });
    open_.erase(open_.begin(), open_.upper_bound(last_read_));
    return;
  }
  const int keep = keep_from_[static_cast<std::size_t>(y)];
  while (first_ < keep && !rows_.empty()) {
    rows_.pop_front();
    ++first_;
  }
  gather_to(need);
  while (first_ < keep && !rows_.empty()) {
    rows_.pop_front();
    ++first_;
  }
  if (keep < first_ || need >= next_) {
    fail(StatusCode::InternalError, "Float32 resampler rows went backwards");
  }
  pool_.parallel_for(static_cast<std::size_t>(rows), [&](std::size_t r) {
    const std::size_t oy = static_cast<std::size_t>(y) + r;
    std::vector<double> acc(dst_line, 0.0);
    const double *w = ay_.weight.data() + ay_.offset[oy];
    for (int k = 0; k < ay_.count[oy]; ++k) {
      const double *h = rows_[static_cast<std::size_t>(ay_.first[oy] + k - first_)].data();
      const double wk = w[k];
      for (std::size_t i = 0; i < dst_line; ++i) {
        acc[i] += wk * h[i];
      }
    }
    emit(acc.data(), dst_w_, rgba + r * dst_line, output);
  });
}

}
