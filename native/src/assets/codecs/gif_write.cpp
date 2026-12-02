#include "editor/assets/codecs/gif_codec.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/status.hpp"

#include <algorithm>
#include <unordered_map>

namespace editor {

namespace {

class BitWriter {
public:
  explicit BitWriter(std::vector<std::uint8_t> &out) : out_(out) {}

  void put(unsigned code, int bits) {
    acc_ |= static_cast<std::uint32_t>(code) << nbits_;
    nbits_ += bits;
    while (nbits_ >= 8) {
      byte(static_cast<std::uint8_t>(acc_ & 0xFF));
      acc_ >>= 8;
      nbits_ -= 8;
    }
  }

  void finish() {
    if (nbits_ > 0) {
      byte(static_cast<std::uint8_t>(acc_ & 0xFF));
    }
    flush();
    out_.push_back(0);
  }

private:
  void byte(std::uint8_t b) {
    block_[count_++] = b;
    if (count_ == 255) {
      flush();
    }
  }

  void flush() {
    if (count_ == 0) {
      return;
    }
    out_.push_back(static_cast<std::uint8_t>(count_));
    out_.insert(out_.end(), block_, block_ + count_);
    count_ = 0;
  }

  std::vector<std::uint8_t> &out_;
  std::uint32_t acc_ = 0;
  int nbits_ = 0;
  std::uint8_t block_[255] = {};
  int count_ = 0;
};

}

std::vector<std::uint8_t> encode_gif(int width, int height, const std::vector<std::array<std::uint8_t, 3>> &palette,
                                     const std::uint8_t *indices, int transparent) {
  if (width < 1 || height < 1 || width > 65535 || height > 65535) {
    fail(StatusCode::InvalidArgument, "GIF width and height must be 1..65535");
  }
  if (palette.empty() || palette.size() > 256 || transparent < -1 || transparent > 255) {
    fail(StatusCode::InvalidArgument, "GIF needs 1..256 colors and a transparent index below 256");
  }
  std::vector<std::uint8_t> out;
  ByteWriter w(out, Endian::Little);
  w.raw("GIF89a");
  w.u16(static_cast<std::uint16_t>(width));
  w.u16(static_cast<std::uint16_t>(height));
  const std::size_t used = std::max<std::size_t>({palette.size(), static_cast<std::size_t>(transparent + 1), 2});
  int bits_per_entry = 1;
  while ((std::size_t{1} << bits_per_entry) < used && bits_per_entry < 8) {
    ++bits_per_entry;
  }
  out.push_back(static_cast<std::uint8_t>(0xF0 | (bits_per_entry - 1)));
  out.push_back(0);
  out.push_back(0);
  for (std::size_t i = 0; i < (std::size_t{1} << bits_per_entry); ++i) {
    const std::array<std::uint8_t, 3> c = i < palette.size() ? palette[i] : std::array<std::uint8_t, 3>{0, 0, 0};
    out.insert(out.end(), c.begin(), c.end());
  }
  if (transparent >= 0) {
    const std::uint8_t gce[] = {0x21, 0xF9, 0x04, 0x01, 0x00, 0x00, static_cast<std::uint8_t>(transparent), 0x00};
    out.insert(out.end(), gce, gce + sizeof gce);
  }
  out.push_back(0x2C);
  w.u16(0);
  w.u16(0);
  w.u16(static_cast<std::uint16_t>(width));
  w.u16(static_cast<std::uint16_t>(height));
  out.push_back(0);
  const int kMin = std::max(2, bits_per_entry);
  out.push_back(static_cast<std::uint8_t>(kMin));
  const unsigned clear = 1u << kMin;
  const unsigned eoi = clear + 1;
  BitWriter bits(out);
  std::unordered_map<std::uint32_t, unsigned> dict;
  dict.reserve(8192);
  unsigned next = eoi + 1;
  int width_bits = kMin + 1;
  bits.put(clear, width_bits);
  const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  if (n == 0) {
    bits.put(eoi, width_bits);
    bits.finish();
    out.push_back(0x3B);
    return out;
  }
  unsigned prefix = indices[0];
  for (std::size_t i = 1; i < n; ++i) {
    const std::uint8_t k = indices[i];
    const std::uint32_t key = (prefix << 8) | k;
    auto it = dict.find(key);
    if (it != dict.end()) {
      prefix = it->second;
      continue;
    }
    bits.put(prefix, width_bits);
    if (next < 4096) {
      dict.emplace(key, next);
      ++next;
      if (next > (1u << width_bits) && width_bits < 12) {
        ++width_bits;
      }
    } else {
      bits.put(clear, width_bits);
      dict.clear();
      next = eoi + 1;
      width_bits = kMin + 1;
    }
    prefix = k;
  }
  bits.put(prefix, width_bits);
  bits.put(eoi, width_bits);
  bits.finish();
  out.push_back(0x3B);
  return out;
}

}
