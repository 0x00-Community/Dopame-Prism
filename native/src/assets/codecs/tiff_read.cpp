#include "editor/assets/codecs/tiff_codec.hpp"

#include "compression_internal.hpp"

#include "editor/base/endian.hpp"

#include <algorithm>
#include <cstring>
#include <map>

namespace editor {

namespace {

struct Field {
  std::uint16_t type = 0;
  std::uint32_t count = 0;
  std::size_t at = 0;
};

using Ifd = std::map<std::uint16_t, Field>;

std::size_t type_size(std::uint16_t t) {
  switch (t) {
  case 1:
  case 2:
  case 6:
  case 7:
    return 1;
  case 3:
  case 8:
    return 2;
  case 4:
  case 9:
  case 11:
    return 4;
  case 5:
  case 10:
  case 12:
    return 8;
  default:
    return 0;
  }
}

bool read_ifd(const ByteReader &r, Ifd &ifd) {
  if (r.size() < 8) {
    return false;
  }
  const std::uint32_t off = r.u32_at(4);
  if (!r.has(off, 2)) {
    return false;
  }
  const std::uint16_t n = r.u16_at(off);
  if (!r.has(off + 2, static_cast<std::size_t>(n) * 12)) {
    return false;
  }
  for (std::uint16_t i = 0; i < n; ++i) {
    const std::size_t e = off + 2 + static_cast<std::size_t>(i) * 12;
    Field f;
    f.type = r.u16_at(e + 2);
    f.count = r.u32_at(e + 4);
    const std::size_t bytes = type_size(f.type) * f.count;
    f.at = bytes <= 4 ? e + 8 : r.u32_at(e + 8);
    if (type_size(f.type) == 0 || !r.has(f.at, bytes)) {
      continue;
    }
    ifd[r.u16_at(e)] = f;
  }
  return true;
}

std::vector<std::uint32_t> values(const ByteReader &r, const Ifd &ifd, std::uint16_t tag) {
  std::vector<std::uint32_t> out;
  auto it = ifd.find(tag);
  if (it == ifd.end()) {
    return out;
  }
  const Field &f = it->second;
  for (std::uint32_t i = 0; i < f.count; ++i) {
    if (f.type == 3) {
      out.push_back(r.u16_at(f.at + i * 2));
    } else if (f.type == 4) {
      out.push_back(r.u32_at(f.at + i * 4));
    } else if (f.type == 1) {
      out.push_back(*r.at(f.at + i));
    }
  }
  return out;
}

std::uint32_t value(const ByteReader &r, const Ifd &ifd, std::uint16_t tag, std::uint32_t fallback) {
  const std::vector<std::uint32_t> v = values(r, ifd, tag);
  return v.empty() ? fallback : v[0];
}

bool open(const std::uint8_t *data, std::size_t size, ByteReader &r) {
  if (size < 8) {
    return false;
  }
  if (data[0] == 'I' && data[1] == 'I' && data[2] == 42 && data[3] == 0) {
    r = ByteReader(data, size, Endian::Little);
    return true;
  }
  if (data[0] == 'M' && data[1] == 'M' && data[2] == 0 && data[3] == 42) {
    r = ByteReader(data, size, Endian::Big);
    return true;
  }
  return false;
}

bool lzw_decode(const std::uint8_t *in, std::size_t n, std::vector<std::uint8_t> &out, std::size_t want) {
  std::vector<std::uint16_t> prefix(4096);
  std::vector<std::uint8_t> suffix(4096);
  std::vector<std::uint16_t> length(4096);
  std::vector<std::uint8_t> stack;
  for (int i = 0; i < 256; ++i) {
    prefix[static_cast<std::size_t>(i)] = 0xFFFF;
    suffix[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
    length[static_cast<std::size_t>(i)] = 1;
  }
  unsigned next = 258;
  int width = 9;
  int old = -1;
  std::uint64_t bitpos = 0;
  const std::uint64_t total = static_cast<std::uint64_t>(n) * 8;
  auto emit = [&](unsigned code) {
    stack.clear();
    for (unsigned c = code; c != 0xFFFF; c = prefix[c]) {
      stack.push_back(suffix[c]);
    }
    out.insert(out.end(), stack.rbegin(), stack.rend());
    return stack.back();
  };
  while (bitpos + static_cast<std::uint64_t>(width) <= total && out.size() < want) {
    unsigned code = 0;
    for (int b = 0; b < width; ++b, ++bitpos) {
      code = (code << 1) | ((in[bitpos >> 3] >> (7 - (bitpos & 7))) & 1u);
    }
    if (code == 257) {
      break;
    }
    if (code == 256) {
      next = 258;
      width = 9;
      old = -1;
      continue;
    }
    if (old < 0) {
      if (code > 255) {
        return false;
      }
      out.push_back(static_cast<std::uint8_t>(code));
      old = static_cast<int>(code);
      continue;
    }
    std::uint8_t first;
    if (code < next) {
      first = emit(code);
    } else if (code == next) {
      const std::uint8_t f = emit(static_cast<unsigned>(old));
      out.push_back(f);
      first = f;
    } else {
      return false;
    }
    if (next < 4096) {
      prefix[next] = static_cast<std::uint16_t>(old);
      suffix[next] = first;
      length[next] = static_cast<std::uint16_t>(length[static_cast<std::size_t>(old)] + 1);
      ++next;
    }
    if (next + 1 >= (1u << width) && width < 12) {
      ++width;
    }
    old = static_cast<int>(code);
  }
  return true;
}

}

bool tiff_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height) {
  ByteReader r(data, size);
  Ifd ifd;
  if (!open(data, size, r) || !read_ifd(r, ifd)) {
    return false;
  }
  width = static_cast<int>(value(r, ifd, 256, 0));
  height = static_cast<int>(value(r, ifd, 257, 0));
  return width > 0 && height > 0;
}

bool tiff_sixteen_bit(const std::uint8_t *data, std::size_t size) {
  ByteReader r(data, size);
  Ifd ifd;
  if (!open(data, size, r) || !read_ifd(r, ifd)) {
    return false;
  }
  const std::vector<std::uint32_t> bits = values(r, ifd, 258);
  return !bits.empty() && bits[0] == 16 && value(r, ifd, 262, 2) != 3;
}

std::vector<std::uint8_t> tiff_icc(const std::uint8_t *data, std::size_t size) {
  ByteReader r(data, size);
  Ifd ifd;
  if (!open(data, size, r) || !read_ifd(r, ifd)) {
    return {};
  }
  auto it = ifd.find(34675);
  if (it == ifd.end() || it->second.count == 0) {
    return {};
  }
  return std::vector<std::uint8_t>(data + it->second.at, data + it->second.at + it->second.count);
}

int tiff_orientation(const std::uint8_t *data, std::size_t size) {
  ByteReader r(data, size);
  Ifd ifd;
  if (!open(data, size, r) || !read_ifd(r, ifd)) {
    return 1;
  }
  const std::uint32_t v = value(r, ifd, 274, 1);
  return v >= 1 && v <= 8 ? static_cast<int>(v) : 1;
}

std::string tiff_xmp(const std::uint8_t *data, std::size_t size) {
  ByteReader r(data, size);
  Ifd ifd;
  if (!open(data, size, r) || !read_ifd(r, ifd)) {
    return {};
  }
  auto it = ifd.find(700);
  if (it == ifd.end() || it->second.count <= 4) {
    return {};
  }
  return std::string(reinterpret_cast<const char *>(data + it->second.at), it->second.count);
}

bool decode_tiff(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error, const RowSink *low_sink) {
  ByteReader r(data, size);
  Ifd ifd;
  if (!open(data, size, r) || !read_ifd(r, ifd)) {
    error = "not a readable TIFF";
    return false;
  }
  const int w = static_cast<int>(value(r, ifd, 256, 0));
  const int h = static_cast<int>(value(r, ifd, 257, 0));
  const std::uint32_t spp = value(r, ifd, 277, 1);
  const std::vector<std::uint32_t> bits_list = values(r, ifd, 258);
  const std::uint32_t bps = bits_list.empty() ? 1 : bits_list[0];
  const std::uint32_t compression = value(r, ifd, 259, 1);
  const std::uint32_t photometric = value(r, ifd, 262, 2);
  const std::uint32_t planar = value(r, ifd, 284, 1);
  const std::uint32_t predictor = value(r, ifd, 317, 1);
  const std::uint32_t rows_per_strip = std::min<std::uint32_t>(value(r, ifd, 278, static_cast<std::uint32_t>(h)), static_cast<std::uint32_t>(h));
  const std::vector<std::uint32_t> offsets = values(r, ifd, 273);
  const std::vector<std::uint32_t> counts = values(r, ifd, 279);
  const std::vector<std::uint32_t> extra = values(r, ifd, 338);
  const std::vector<std::uint32_t> colormap = values(r, ifd, 320);
  if (w <= 0 || h <= 0) {
    error = "TIFF has no image size";
    return false;
  }
  if (!image_fits(w, h)) {
    error = "TIFF is larger than " + std::to_string(kMaxImagePixels) + " pixels";
    return false;
  }
  if (ifd.count(322)) {
    error = "tiled TIFF is not supported (strips are)";
    return false;
  }
  if (planar != 1) {
    error = "planar TIFF is not supported (interleaved is)";
    return false;
  }
  if (bps != 8 && bps != 16 && !(photometric == 3 && (bps == 8 || bps == 4))) {
    error = "TIFF bit depth " + std::to_string(bps) + " is not supported (8 and 16 are)";
    return false;
  }
  if (!(photometric == 2 && (spp == 3 || spp == 4)) && !((photometric == 0 || photometric == 1) && (spp == 1 || spp == 2)) &&
      !(photometric == 3 && spp == 1)) {
    error = "TIFF colour model is not supported (RGB, grey and palette are)";
    return false;
  }
  if (compression != 1 && compression != 5 && compression != 8 && compression != 32946 && compression != 32773) {
    error = "TIFF compression " + std::to_string(compression) + " is not supported (none, LZW, ZIP and PackBits are)";
    return false;
  }
  if (offsets.empty() || offsets.size() != counts.size() || rows_per_strip == 0) {
    error = "TIFF strips are missing";
    return false;
  }
  const bool alpha = (photometric == 2 && spp == 4) || ((photometric <= 1) && spp == 2);
  const bool associated = alpha && !extra.empty() && extra[0] == 1;
  const std::size_t bytes_per_sample = bps == 16 ? 2 : 1;
  const std::size_t row_bytes =
      photometric == 3 && bps == 4 ? (static_cast<std::size_t>(w) + 1) / 2 : static_cast<std::size_t>(w) * spp * bytes_per_sample;
  const bool deep = low_sink && bps == 16 && photometric != 3;
  std::vector<std::uint8_t> strip;
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * 4 * rows_per_strip);
  std::vector<std::uint8_t> low(deep ? rgba.size() : 0);
  for (std::size_t s = 0; s < offsets.size(); ++s) {
    const std::uint64_t first_row = static_cast<std::uint64_t>(s) * rows_per_strip;
    if (first_row >= static_cast<std::uint64_t>(h)) {
      break;
    }
    const int y0 = static_cast<int>(first_row);
    const int rows = std::min<int>(static_cast<int>(rows_per_strip), h - y0);
    const std::size_t want = row_bytes * static_cast<std::size_t>(rows);
    if (!r.has(offsets[s], counts[s])) {
      error = "TIFF strip is outside the file";
      return false;
    }
    const std::uint8_t *in = data + offsets[s];
    strip.clear();
    bool ok = true;
    if (compression == 1) {
      strip.assign(in, in + std::min<std::size_t>(counts[s], want));
    } else if (compression == 32773) {
      strip.resize(want);
      ok = packbits_decode(in, counts[s], strip.data(), want);
    } else if (compression == 5) {
      ok = lzw_decode(in, counts[s], strip, want);
    } else {
      ok = inflate_fits(counts[s], want);
      if (ok) {
        strip.resize(want);
        ok = inflate_exact(in, counts[s], strip.data(), want);
      }
    }
    if (!ok || strip.size() < want) {
      error = "TIFF strip " + std::to_string(s) + " is truncated or corrupt";
      return false;
    }
    if (predictor == 2) {
      for (int y = 0; y < rows; ++y) {
        std::uint8_t *row = strip.data() + static_cast<std::size_t>(y) * row_bytes;
        if (bytes_per_sample == 1) {
          for (std::size_t i = spp; i < row_bytes; ++i) {
            row[i] = static_cast<std::uint8_t>(row[i] + row[i - spp]);
          }
        } else {
          for (std::size_t i = spp; i < static_cast<std::size_t>(w) * spp; ++i) {
            std::uint8_t *p = row + i * 2;
            const std::uint8_t *q = row + (i - spp) * 2;
            const unsigned v = (load16(p, r.order()) + load16(q, r.order())) & 0xFFFF;
            store16(p, static_cast<std::uint16_t>(v), r.order());
          }
        }
      }
    }
    auto sample = [&](const std::uint8_t *row, std::size_t i) -> std::uint8_t {
      if (bytes_per_sample == 1) {
        return row[i];
      }
      return r.order() == Endian::Big ? row[i * 2] : row[i * 2 + 1];
    };
    if (deep) {
      for (int y = 0; y < rows; ++y) {
        const std::uint8_t *row = strip.data() + static_cast<std::size_t>(y) * row_bytes;
        std::uint8_t *o = rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4;
        std::uint8_t *q = low.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4;
        for (int x = 0; x < w; ++x) {
          unsigned c[4] = {0, 0, 0, 65535};
          const std::size_t at = static_cast<std::size_t>(x) * spp;
          if (photometric == 2) {
            for (std::uint32_t k = 0; k < spp; ++k) {
              c[k] = load16(row + (at + k) * 2, r.order());
            }
          } else {
            unsigned g = load16(row + at * 2, r.order());
            if (photometric == 0) {
              g = 65535u - g;
            }
            c[0] = c[1] = c[2] = g;
            if (spp == 2) {
              c[3] = load16(row + (at + 1) * 2, r.order());
            }
          }
          if (!alpha) {
            c[3] = 65535;
          } else if (associated && c[3] > 0 && c[3] < 65535) {
            for (int k = 0; k < 3; ++k) {
              c[k] = std::min(65535u, (c[k] * 65535u + c[3] / 2u) / c[3]);
            }
          }
          for (int k = 0; k < 4; ++k) {
            o[static_cast<std::size_t>(x) * 4 + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(c[k] >> 8);
            q[static_cast<std::size_t>(x) * 4 + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(c[k] & 255u);
          }
        }
      }
      sink(y0, rows, rgba.data(), static_cast<std::size_t>(w) * 4);
      (*low_sink)(y0, rows, low.data(), static_cast<std::size_t>(w) * 4);
      continue;
    }
    for (int y = 0; y < rows; ++y) {
      const std::uint8_t *row = strip.data() + static_cast<std::size_t>(y) * row_bytes;
      std::uint8_t *o = rgba.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4;
      for (int x = 0; x < w; ++x) {
        std::uint8_t c[4] = {0, 0, 0, 255};
        if (photometric == 3) {
          unsigned idx = bps == 4 ? ((row[x / 2] >> ((x & 1) ? 0 : 4)) & 0xF) : row[x];
          const std::size_t n = std::size_t{1} << bps;
          if (colormap.size() >= n * 3) {
            c[0] = static_cast<std::uint8_t>(colormap[idx] >> 8);
            c[1] = static_cast<std::uint8_t>(colormap[n + idx] >> 8);
            c[2] = static_cast<std::uint8_t>(colormap[2 * n + idx] >> 8);
          }
        } else if (photometric == 2) {
          for (std::uint32_t k = 0; k < spp; ++k) {
            c[k] = sample(row, static_cast<std::size_t>(x) * spp + k);
          }
        } else {
          std::uint8_t g = sample(row, static_cast<std::size_t>(x) * spp);
          if (photometric == 0) {
            g = static_cast<std::uint8_t>(255 - g);
          }
          c[0] = c[1] = c[2] = g;
          if (spp == 2) {
            c[3] = sample(row, static_cast<std::size_t>(x) * spp + 1);
          }
        }
        if (associated && c[3] > 0 && c[3] < 255) {
          for (int k = 0; k < 3; ++k) {
            c[k] = static_cast<std::uint8_t>(std::min(255, (c[k] * 255 + c[3] / 2) / c[3]));
          }
        }
        if (!alpha) {
          c[3] = 255;
        }
        std::memcpy(o + static_cast<std::size_t>(x) * 4, c, 4);
      }
    }
    sink(y0, rows, rgba.data(), static_cast<std::size_t>(w) * 4);
  }
  return true;
}

}
