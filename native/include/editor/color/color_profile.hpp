#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace editor {

class ThreadPool;

struct ToneCurve {
  enum class Kind { Parametric, Table };
  Kind kind = Kind::Parametric;
  int function = 0;
  std::array<double, 7> params{{1, 1, 0, 0, 0, 0, 0}};
  std::vector<std::uint16_t> table;

  double linear(double encoded) const;
  bool same_as(const ToneCurve &other, double tolerance) const;
};

using Matrix3 = std::array<double, 9>;

struct ColorProfile {
  std::string name;
  std::string hash;
  std::vector<std::uint8_t> icc;
  Matrix3 to_pcs{};
  std::array<ToneCurve, 3> trc;
};

using ProfilePtr = std::shared_ptr<const ColorProfile>;

struct Chromaticity {
  double x = 0;
  double y = 0;
};

struct ProfileSpec {
  std::string name;
  Chromaticity red;
  Chromaticity green;
  Chromaticity blue;
  Chromaticity white;
  ToneCurve curve;
};

enum class IccResult { Ok, Malformed, Unsupported };

IccResult parse_icc(const std::uint8_t *data, std::size_t size, ColorProfile &out, std::string &reason);
std::vector<std::uint8_t> write_icc(const ProfileSpec &spec);
ProfilePtr profile_from_icc(const std::uint8_t *data, std::size_t size, std::string &reason);

const std::vector<std::string> &builtin_profile_keys();
ProfilePtr builtin_profile(const std::string &key);
const ProfilePtr &srgb_profile();
bool same_color(const ColorProfile &a, const ColorProfile &b);
bool exact_color(const ColorProfile &a, const ColorProfile &b);
bool is_srgb(const ColorProfile *profile);
bool is_exact_srgb(const ColorProfile *profile);

enum class ColorMatch { Close, Exact };

class ColorTransform {
public:
  ColorTransform(const ColorProfile &src, const ColorProfile &dst, ColorMatch match = ColorMatch::Close);
  bool identity() const { return identity_; }
  void apply_rgba(std::uint8_t *rgba, std::size_t pixels) const;
  std::array<std::uint8_t, 3> apply(std::uint8_t r, std::uint8_t g, std::uint8_t b) const;
  const Matrix3 &matrix() const { return matrix_; }

private:
  std::uint8_t encode(int channel, double linear) const;

  bool identity_ = false;
  std::array<std::array<float, 256>, 3> in_{};
  Matrix3 matrix_{};
  std::array<std::array<float, 255>, 3> thresholds_{};
};

class ColorTransform16 {
public:
  ColorTransform16(const ColorProfile &src, const ColorProfile &dst);
  ColorTransform16(const ColorTransform16 &) = delete;
  ColorTransform16 &operator=(const ColorTransform16 &) = delete;
  bool identity() const { return identity_; }
  void apply_rgba(std::uint16_t *rgba, std::size_t pixels) const;
  void apply_unit(float *rgba, std::size_t pixels, bool fractional = false) const;
  std::size_t table_bytes() const;

private:
  float linear_in(std::size_t c, float v) const;
  float encode_unit(std::size_t c, float linear) const;
  float encode_code(std::size_t c, float linear) const;

  bool identity_ = false;
  std::array<float, 9> matrix_{};
  std::vector<std::vector<float>> tables_;
  std::array<std::uint8_t, 3> in_{};
  std::array<std::uint8_t, 3> out_{};
  std::array<int, 3> in_toe_{{-2, -2, -2}};
  std::array<int, 3> out_toe_{{-2, -2, -2}};
  std::array<float, 3> out_low_{};
  std::array<float, 3> out_high_{};
  std::array<ToneCurve, 3> src_curve_;
  std::array<ToneCurve, 3> dst_curve_;
};

void transform_rgba(const ColorTransform &t, std::uint8_t *rgba, std::size_t pixels, ThreadPool *pool);
std::vector<float> linear_table(const ToneCurve &curve, int size);
Matrix3 multiply(const Matrix3 &a, const Matrix3 &b);
bool invert(const Matrix3 &m, Matrix3 &out);

}
