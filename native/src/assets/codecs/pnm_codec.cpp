#include "editor/assets/codecs/pnm_codec.hpp"

#include "editor/base/status.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace editor {

namespace {

constexpr int kBandRows = 256;
constexpr std::uint64_t kMaxSide = 1u << 30;

struct PnmHeader {
  int magic = 0;
  int width = 0;
  int height = 0;
  int channels = 1;
  int maxval = 1;
  bool ascii = false;
  bool bitmap = false;
  bool gray = false;
  std::size_t data_at = 0;
};

bool space(std::uint8_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }

struct Cursor {
  const std::uint8_t *d;
  std::size_t size;
  std::size_t pos;

  void skip() {
    while (pos < size) {
      if (d[pos] == '#') {
        while (pos < size && d[pos] != '\n' && d[pos] != '\r') {
          ++pos;
        }
      } else if (space(d[pos])) {
        ++pos;
      } else {
        return;
      }
    }
  }

  bool number(std::uint64_t &out, std::uint64_t limit) {
    skip();
    if (pos >= size || d[pos] < '0' || d[pos] > '9') {
      return false;
    }
    std::uint64_t v = 0;
    while (pos < size && d[pos] >= '0' && d[pos] <= '9') {
      v = v * 10 + static_cast<std::uint64_t>(d[pos] - '0');
      if (v > limit) {
        return false;
      }
      ++pos;
    }
    out = v;
    return true;
  }

  std::string word() {
    while (pos < size && (d[pos] == ' ' || d[pos] == '\t')) {
      ++pos;
    }
    const std::size_t start = pos;
    while (pos < size && !space(d[pos])) {
      ++pos;
    }
    return std::string(reinterpret_cast<const char *>(d + start), pos - start);
  }

  std::string rest_of_line() {
    while (pos < size && (d[pos] == ' ' || d[pos] == '\t')) {
      ++pos;
    }
    const std::size_t start = pos;
    while (pos < size && d[pos] != '\n' && d[pos] != '\r') {
      ++pos;
    }
    std::size_t end = pos;
    while (end > start && (d[end - 1] == ' ' || d[end - 1] == '\t')) {
      --end;
    }
    return std::string(reinterpret_cast<const char *>(d + start), end - start);
  }
};

bool tuple_type(PnmHeader &h, const std::string &type) {
  struct Kind {
    const char *name;
    int channels;
  };
  static const Kind kKinds[] = {{"BLACKANDWHITE", 1}, {"BLACKANDWHITE_ALPHA", 2}, {"GRAYSCALE", 1},
                                {"GRAYSCALE_ALPHA", 2}, {"RGB", 3},              {"RGB_ALPHA", 4}};
  for (const Kind &k : kKinds) {
    if (type == k.name) {
      if (k.channels != h.channels) {
        return false;
      }
      h.bitmap = type == "BLACKANDWHITE";
      return !h.bitmap || h.maxval == 1;
    }
  }
  return true;
}

bool parse_pam(Cursor &c, PnmHeader &h) {
  std::uint64_t width = 0;
  std::uint64_t height = 0;
  std::uint64_t depth = 0;
  std::uint64_t maxval = 0;
  std::string type;
  while (true) {
    c.skip();
    if (c.pos >= c.size) {
      return false;
    }
    const std::string key = c.word();
    if (key == "ENDHDR") {
      if (c.pos >= c.size || (c.d[c.pos] != '\n' && c.d[c.pos] != '\r')) {
        return false;
      }
      c.pos += c.d[c.pos] == '\r' && c.pos + 1 < c.size && c.d[c.pos + 1] == '\n' ? 2 : 1;
      break;
    }
    bool ok = true;
    if (key == "WIDTH") {
      ok = c.number(width, kMaxSide);
    } else if (key == "HEIGHT") {
      ok = c.number(height, kMaxSide);
    } else if (key == "DEPTH") {
      ok = c.number(depth, 4);
    } else if (key == "MAXVAL") {
      ok = c.number(maxval, 65535);
    } else if (key == "TUPLTYPE") {
      const std::string part = c.rest_of_line();
      type = type.empty() ? part : type + " " + part;
    } else {
      return false;
    }
    if (!ok) {
      return false;
    }
  }
  if (width == 0 || height == 0 || depth == 0 || maxval == 0) {
    return false;
  }
  h.width = static_cast<int>(width);
  h.height = static_cast<int>(height);
  h.channels = static_cast<int>(depth);
  h.maxval = static_cast<int>(maxval);
  h.gray = h.channels <= 2;
  h.data_at = c.pos;
  return tuple_type(h, type);
}

bool parse_header(const std::uint8_t *d, std::size_t size, PnmHeader &h) {
  if (size < 3 || d[0] != 'P' || d[1] < '1' || d[1] > '7' || !space(d[2])) {
    return false;
  }
  h.magic = d[1] - '0';
  Cursor c{d, size, 2};
  if (h.magic == 7) {
    return parse_pam(c, h) && h.data_at < size;
  }
  std::uint64_t width = 0;
  std::uint64_t height = 0;
  std::uint64_t maxval = 1;
  if (!c.number(width, kMaxSide) || !c.number(height, kMaxSide) || width == 0 || height == 0) {
    return false;
  }
  const bool pbm = h.magic == 1 || h.magic == 4;
  if (!pbm && (!c.number(maxval, 65535) || maxval == 0)) {
    return false;
  }
  h.width = static_cast<int>(width);
  h.height = static_cast<int>(height);
  h.maxval = static_cast<int>(maxval);
  h.ascii = h.magic <= 3;
  h.bitmap = pbm;
  h.channels = h.magic == 3 || h.magic == 6 ? 3 : 1;
  h.gray = h.channels == 1;
  if (h.ascii) {
    h.data_at = c.pos;
    return true;
  }
  if (c.pos >= size || !space(d[c.pos])) {
    return false;
  }
  h.data_at = c.pos + 1;
  return h.data_at < size;
}

class Samples {
public:
  Samples(const PnmHeader &h, const std::uint8_t *d, std::size_t size) : h_(h), c_{d, size, h.data_at} {}

  bool next(unsigned &v) {
    if (h_.ascii) {
      if (h_.magic == 1) {
        c_.skip();
        if (c_.pos >= c_.size || (c_.d[c_.pos] != '0' && c_.d[c_.pos] != '1')) {
          return false;
        }
        v = c_.d[c_.pos++] == '1' ? 1u : 0u;
        return true;
      }
      std::uint64_t n = 0;
      if (!c_.number(n, 0xFFFFFFFFu)) {
        return false;
      }
      v = static_cast<unsigned>(n);
      return true;
    }
    const std::size_t bytes = h_.maxval > 255 ? 2 : 1;
    if (bytes > c_.size - c_.pos) {
      return false;
    }
    v = bytes == 2 ? (static_cast<unsigned>(c_.d[c_.pos]) << 8) | c_.d[c_.pos + 1] : c_.d[c_.pos];
    c_.pos += bytes;
    return true;
  }

  bool bits(std::uint8_t *row, std::size_t n) {
    if (n > c_.size - c_.pos) {
      return false;
    }
    std::memcpy(row, c_.d + c_.pos, n);
    c_.pos += n;
    return true;
  }

private:
  const PnmHeader &h_;
  Cursor c_;
};

void put_sample(const PnmHeader &h, unsigned v, std::uint8_t &hi, std::uint8_t &lo) {
  const unsigned m = static_cast<unsigned>(h.maxval);
  v = std::min(v, m);
  if (m > 255) {
    const unsigned wide = m == 65535 ? v : static_cast<unsigned>((static_cast<std::uint64_t>(v) * 65535u + m / 2) / m);
    hi = static_cast<std::uint8_t>(wide >> 8);
    lo = static_cast<std::uint8_t>(wide & 255u);
    return;
  }
  hi = static_cast<std::uint8_t>(m == 255 ? v : (v * 255u + m / 2) / m);
  lo = hi;
}

bool read_row(const PnmHeader &h, Samples &in, std::vector<std::uint8_t> &packed, std::uint8_t *hi, std::uint8_t *lo) {
  const std::size_t w = static_cast<std::size_t>(h.width);
  if (h.magic == 4) {
    packed.resize((w + 7) / 8);
    if (!in.bits(packed.data(), packed.size())) {
      return false;
    }
    for (std::size_t x = 0; x < w; ++x) {
      const bool black = (packed[x / 8] >> (7 - x % 8)) & 1u;
      std::uint8_t *p = hi + x * 4;
      p[0] = p[1] = p[2] = black ? 0 : 255;
      p[3] = 255;
    }
    std::memcpy(lo, hi, w * 4);
    return true;
  }
  for (std::size_t x = 0; x < w; ++x) {
    std::uint8_t sh[4] = {0, 0, 0, 255};
    std::uint8_t sl[4] = {0, 0, 0, 255};
    for (int c = 0; c < h.channels; ++c) {
      unsigned v = 0;
      if (!in.next(v)) {
        return false;
      }
      if (h.magic == 1) {
        v = v ? 0u : 1u;
      }
      put_sample(h, v, sh[c], sl[c]);
    }
    std::uint8_t *p = hi + x * 4;
    std::uint8_t *q = lo + x * 4;
    if (h.channels <= 2) {
      const std::uint8_t ah = h.channels == 2 ? sh[1] : 255;
      const std::uint8_t al = h.channels == 2 ? sl[1] : 255;
      p[0] = p[1] = p[2] = sh[0];
      q[0] = q[1] = q[2] = sl[0];
      p[3] = ah;
      q[3] = al;
    } else {
      std::memcpy(p, sh, 4);
      std::memcpy(q, sl, 4);
    }
  }
  return true;
}

struct Writer {
  const ByteSink &sink;
  std::string text;

  void flush() {
    if (!text.empty()) {
      sink(reinterpret_cast<const std::uint8_t *>(text.data()), text.size());
      text.clear();
    }
  }
};

unsigned flat(unsigned c, unsigned a, unsigned top) {
  return static_cast<unsigned>((static_cast<std::uint64_t>(c) * a + static_cast<std::uint64_t>(top) * (top - a) + top / 2) /
                               top);
}

unsigned luminance(unsigned r, unsigned g, unsigned b) {
  return static_cast<unsigned>((30ull * r + 59ull * g + 11ull * b + 50ull) / 100ull);
}

}

bool pnm_signature(const std::uint8_t *data, std::size_t size) {
  return size >= 3 && data[0] == 'P' && data[1] >= '1' && data[1] <= '7' && space(data[2]);
}

bool pnm_dimensions(const std::uint8_t *data, std::size_t size, int &width, int &height) {
  PnmHeader h;
  if (!parse_header(data, size, h)) {
    return false;
  }
  width = h.width;
  height = h.height;
  return true;
}

ImageMode pnm_mode(const std::uint8_t *data, std::size_t size) {
  PnmHeader h;
  if (!parse_header(data, size, h)) {
    return ImageMode::Rgb;
  }
  return h.bitmap ? ImageMode::Bitmap : h.gray ? ImageMode::Gray : ImageMode::Rgb;
}

bool pnm_deep(const std::uint8_t *data, std::size_t size) {
  PnmHeader h;
  return parse_header(data, size, h) && h.maxval > 255;
}

bool decode_pnm(const std::uint8_t *data, std::size_t size, const RowSink &sink, std::string &error,
                const RowSink *low) {
  PnmHeader h;
  if (!parse_header(data, size, h)) {
    error = "Portable Bitmap header is invalid";
    return false;
  }
  const std::size_t w = static_cast<std::size_t>(h.width);
  const std::uint64_t samples = static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h.height) *
                                static_cast<std::uint64_t>(h.channels);
  const std::uint64_t packed_bytes = static_cast<std::uint64_t>((w + 7) / 8) * static_cast<std::uint64_t>(h.height);
  const std::uint64_t needed = h.magic == 4 ? packed_bytes : h.ascii ? samples : samples * (h.maxval > 255 ? 2 : 1);
  if (needed > size - h.data_at) {
    error = "Portable Bitmap image data is truncated";
    return false;
  }
  const int band = std::min(kBandRows, h.height);
  std::vector<std::uint8_t> hi(w * 4 * static_cast<std::size_t>(band));
  std::vector<std::uint8_t> lo(hi.size());
  std::vector<std::uint8_t> packed;
  Samples in(h, data, size);
  const bool deep = low && h.maxval > 255;
  for (int y = 0; y < h.height; y += kBandRows) {
    const int rows = std::min(kBandRows, h.height - y);
    for (int r = 0; r < rows; ++r) {
      const std::size_t at = static_cast<std::size_t>(r) * w * 4;
      if (!read_row(h, in, packed, hi.data() + at, lo.data() + at)) {
        error = "Portable Bitmap image data is truncated or not a number";
        return false;
      }
    }
    sink(y, rows, hi.data(), w * 4);
    if (deep) {
      (*low)(y, rows, lo.data(), w * 4);
    }
  }
  return true;
}

void encode_pnm(int width, int height, const PnmOptions &o, const BandSource &source, const ByteSink &sink) {
  if (width <= 0 || height <= 0) {
    fail(StatusCode::InvalidArgument, "Portable Bitmap needs a non-empty image");
  }
  if (o.kind == PnmKind::Pam && o.ascii) {
    fail(StatusCode::InvalidArgument, "PAM has no ASCII encoding");
  }
  const bool wide = o.depth == 16 && o.kind != PnmKind::Pbm;
  const unsigned top = o.depth == 16 ? 65535u : 255u;
  const unsigned maxval = wide ? 65535u : 255u;
  const int lanes = o.depth == 16 ? 8 : 4;
  const bool alpha = o.kind == PnmKind::Pam;
  const int channels = o.kind == PnmKind::Ppm || (o.kind == PnmKind::Pam && !o.gray) ? 3 : 1;
  Writer out{sink, {}};
  const std::string dims = std::to_string(width) + " " + std::to_string(height);
  if (o.kind == PnmKind::Pam) {
    out.text = "P7\nWIDTH " + std::to_string(width) + "\nHEIGHT " + std::to_string(height) + "\nDEPTH " +
               std::to_string(channels + 1) + "\nMAXVAL " + std::to_string(maxval) + "\nTUPLTYPE " +
               (o.gray ? "GRAYSCALE_ALPHA" : "RGB_ALPHA") + "\nENDHDR\n";
  } else {
    const char magic = o.kind == PnmKind::Pbm ? (o.ascii ? '1' : '4') : o.kind == PnmKind::Pgm ? (o.ascii ? '2' : '5')
                                                                                                 : (o.ascii ? '3' : '6');
    out.text = std::string("P") + magic + "\n" + dims + "\n" + (o.kind == PnmKind::Pbm ? "" : std::to_string(maxval) + "\n");
  }
  const std::size_t stride = static_cast<std::size_t>(width) * static_cast<std::size_t>(lanes);
  std::vector<std::uint8_t> band(stride * static_cast<std::size_t>(std::min(kBandRows, height)));
  std::vector<unsigned> values;
  std::vector<std::uint8_t> bytes;
  for (int y = 0; y < height; y += kBandRows) {
    const int rows = std::min(kBandRows, height - y);
    source(y, rows, band.data(), stride);
    for (int r = 0; r < rows; ++r) {
      const std::uint8_t *row = band.data() + static_cast<std::size_t>(r) * stride;
      values.clear();
      for (int x = 0; x < width; ++x) {
        unsigned v[4];
        for (int c = 0; c < 4; ++c) {
          const std::uint8_t *p = row + static_cast<std::size_t>(x) * static_cast<std::size_t>(lanes);
          v[c] = lanes == 8 ? (static_cast<unsigned>(p[c * 2]) << 8) | p[c * 2 + 1] : p[c];
        }
        if (!alpha) {
          for (int c = 0; c < 3; ++c) {
            v[c] = flat(v[c], v[3], top);
          }
        }
        if (o.kind == PnmKind::Pbm) {
          values.push_back(luminance(v[0], v[1], v[2]) * 2u < top ? 1u : 0u);
          continue;
        }
        if (channels == 1) {
          values.push_back(o.gray ? v[0] : luminance(v[0], v[1], v[2]));
        } else {
          values.insert(values.end(), v, v + 3);
        }
        if (alpha) {
          values.push_back(v[3]);
        }
      }
      if (o.ascii) {
        std::size_t line = 0;
        for (std::size_t i = 0; i < values.size(); ++i) {
          const std::string token = std::to_string(values[i]);
          if (line > 0 && line + 1 + token.size() > 70) {
            out.text += '\n';
            line = 0;
          } else if (line > 0) {
            out.text += ' ';
            ++line;
          }
          out.text += token;
          line += token.size();
        }
        out.text += '\n';
        continue;
      }
      bytes.clear();
      if (o.kind == PnmKind::Pbm) {
        bytes.assign((static_cast<std::size_t>(width) + 7) / 8, 0);
        for (std::size_t x = 0; x < values.size(); ++x) {
          bytes[x / 8] = static_cast<std::uint8_t>(bytes[x / 8] | (values[x] << (7 - x % 8)));
        }
      } else {
        for (unsigned v : values) {
          if (wide) {
            bytes.push_back(static_cast<std::uint8_t>(v >> 8));
          }
          bytes.push_back(static_cast<std::uint8_t>(v));
        }
      }
      out.text.append(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    }
    out.flush();
  }
  out.flush();
}

}
