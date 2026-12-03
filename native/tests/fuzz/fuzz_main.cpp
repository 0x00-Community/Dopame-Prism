#include "fuzz_targets.hpp"

#include "editor/assets/codecs/gif_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/codecs/raster_formats.hpp"
#include "editor/assets/codecs/pnm_codec.hpp"
#include "editor/assets/codecs/tga_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/base/sha256.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/color/proof_lut.hpp"
#include "editor/scheduler/thread_pool.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using Bytes = std::vector<std::uint8_t>;
namespace fs = std::filesystem;

namespace {

struct Region {
  std::uint8_t *start;
  std::uint8_t *stop;
};

std::vector<Region> &regions() {
  static std::vector<Region> r;
  return r;
}

}

extern "C" void __sanitizer_cov_8bit_counters_init(std::uint8_t *start, std::uint8_t *stop) {
  if (start == stop) {
    return;
  }
  for (const Region &r : regions()) {
    if (r.start == start && r.stop == stop) {
      return;
    }
  }
  regions().push_back({start, stop});
}

extern "C" void __sanitizer_set_death_callback(void (*callback)());

namespace {

const Bytes *current = nullptr;
char crash_dir[4096] = {};

void save_current(const char *tag) {
  if (current == nullptr || crash_dir[0] == '\0') {
    return;
  }
  char path[4300];
  std::snprintf(path, sizeof path, "%s/%s-%d", crash_dir, tag, static_cast<int>(getpid()));
  const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd >= 0) {
    const std::uint8_t *p = current->data();
    std::size_t left = current->size();
    while (left > 0) {
      const ssize_t n = write(fd, p, left);
      if (n <= 0) {
        break;
      }
      p += n;
      left -= static_cast<std::size_t>(n);
    }
    close(fd);
  }
  const char msg[] = "\neditor-fuzz: input saved to crash directory\n";
  ssize_t ignored = write(2, msg, sizeof msg - 1);
  (void)ignored;
}

void on_death() { save_current("crash"); }

void on_alarm(int) {
  save_current("timeout");
  const char msg[] = "editor-fuzz: timeout\n";
  ssize_t ignored = write(2, msg, sizeof msg - 1);
  (void)ignored;
  _exit(70);
}

void arm_timer(int seconds) {
  itimerval t{};
  t.it_value.tv_sec = seconds;
  setitimer(ITIMER_REAL, &t, nullptr);
}

Bytes read_file(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void write_file(const fs::path &p, const Bytes &b) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
}

std::string name_of(const Bytes &b) { return editor::to_hex(editor::sha256(b.data(), b.size())).substr(0, 20); }

class Coverage {
public:
  void reset() {
    for (const Region &r : regions()) {
      std::memset(r.start, 0, static_cast<std::size_t>(r.stop - r.start));
    }
  }

  std::size_t collect() {
    std::size_t fresh = 0;
    std::size_t base = 0;
    for (const Region &r : regions()) {
      const std::size_t n = static_cast<std::size_t>(r.stop - r.start);
      if (seen_.size() < base + n) {
        seen_.resize(base + n, 0);
      }
      for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t v = r.start[i];
        if (v == 0) {
          continue;
        }
        const std::uint8_t bit = static_cast<std::uint8_t>(1u << bucket(v));
        if ((seen_[base + i] & bit) == 0) {
          seen_[base + i] |= bit;
          ++fresh;
          ++features_;
        }
      }
      base += n;
    }
    return fresh;
  }

  std::size_t features() const { return features_; }

  std::size_t edges() const {
    std::size_t n = 0;
    for (std::uint8_t v : seen_) {
      n += v != 0;
    }
    return n;
  }

  std::size_t counters() const {
    std::size_t n = 0;
    for (const Region &r : regions()) {
      n += static_cast<std::size_t>(r.stop - r.start);
    }
    return n;
  }

private:
  static int bucket(std::uint8_t v) {
    if (v <= 3) {
      return v - 1;
    }
    if (v <= 7) {
      return 3;
    }
    if (v <= 15) {
      return 4;
    }
    if (v <= 31) {
      return 5;
    }
    if (v <= 127) {
      return 6;
    }
    return 7;
  }

  std::vector<std::uint8_t> seen_;
  std::size_t features_ = 0;
};

const std::vector<std::string> &dictionary() {
  static const std::vector<std::string> d = {
      "8BIM", "8B64", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn", "Alph", "lfx2", "lfxs", "TySh", "SoLd", "SoLE",
      "PlLd", "plLd", "lnk2", "lnk3", "lnkD", "lnkE", "liFD", "liFE", "liFA", "artb", "artd", "abdd", "lsct", "lsdk",
      "luni", "lyid", "vmsk", "vsms", "vscg", "SoCo", "GdFl", "PtFl", "levl", "curv", "brit", "hue2", "blwh", "mixr",
      "selc", "post", "thrs", "nvrt", "vibA", "expA", "grdm", "phfl", "clrL", "Objc", "GlbO", "VlLs", "doub", "long",
      "comp", "UntF", "bool", "enum", "type", "GlbC", "alis", "tdta", "TEXT", "obj ", "Enmr", "rele", "Idnt", "indx",
      "name", "prop", "Clss", "UnFl", "#Pxl", "#Prc", "#Ang", "IHDR", "IDAT", "IEND", "PLTE", "tRNS", "iCCP", "eXIf",
      "iTXt", "zTXt", "gAMA", "sRGB", "acTL", "fcTL", "Exif", "MM", "II", "acsp", "mntr", "prtr", "RGB ", "CMYK",
      "GRAY", "XYZ ", "Lab ", "rXYZ", "gXYZ", "bXYZ", "wtpt", "rTRC", "gTRC", "bTRC", "kTRC", "para", "mluc", "desc",
      "text", "mft1", "mft2", "mAB ", "mBA ", "A2B0", "B2A0", "chad", "sf32", "<<", ">>", "/EngineDict", "/Editor",
      "/ParagraphRun", "/StyleRun", "/RunLengthArray", "/RunArray", "/Text", "/FontSet", "/Name", "(\xfe\xff", "[", "]",
      "true", "false", "/StyleSheet", "/FontSize", "/Leading", "GIF89a", "GIF87a", "NETSCAPE2.0", "BM", "Ln", "FIN!",
      "{\"", "\"op\"", "\"revision\"", "\"tiles\"", "\"layers\"", "\"rect\"", "\"width\"", "\"height\"", "DPK1",
  };
  return d;
}

class Mutator {
public:
  explicit Mutator(std::uint64_t seed) : rng_(seed) {}

  std::size_t below(std::size_t n) { return n == 0 ? 0 : static_cast<std::size_t>(rng_() % n); }

  void mutate(Bytes &b, const std::vector<Bytes> &corpus, std::size_t max_len) {
    const int rounds = 1 + static_cast<int>(below(4));
    for (int i = 0; i < rounds; ++i) {
      one(b, corpus, max_len);
    }
    if (b.size() > max_len) {
      b.resize(max_len);
    }
  }

private:
  void put_int(Bytes &b, std::size_t at, std::uint32_t v, int width, bool big) {
    for (int k = 0; k < width && at + static_cast<std::size_t>(k) < b.size(); ++k) {
      const int shift = big ? 8 * (width - 1 - k) : 8 * k;
      b[at + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(v >> shift);
    }
  }

  std::uint32_t get_int(const Bytes &b, std::size_t at, int width, bool big) {
    std::uint32_t v = 0;
    for (int k = 0; k < width && at + static_cast<std::size_t>(k) < b.size(); ++k) {
      const int shift = big ? 8 * (width - 1 - k) : 8 * k;
      v |= static_cast<std::uint32_t>(b[at + static_cast<std::size_t>(k)]) << shift;
    }
    return v;
  }

  void one(Bytes &b, const std::vector<Bytes> &corpus, std::size_t max_len) {
    static const std::uint32_t kInteresting[] = {0,     1,     2,      3,      4,          7,          8,
                                                 15,    16,    31,     32,     63,         64,         100,
                                                 127,   128,   255,    256,    512,        1000,       1024,
                                                 4096,  32767, 32768,  65535,  65536,      0x7fffffff, 0x80000000,
                                                 0xfffffffe,   0xffffffff, 0x10000000, 0x01000000, 16384, 30000};
    if (b.empty()) {
      b.push_back(static_cast<std::uint8_t>(rng_()));
      return;
    }
    const std::size_t at = below(b.size());
    switch (below(12)) {
    case 0:
      b[at] ^= static_cast<std::uint8_t>(1u << below(8));
      break;
    case 1:
      b[at] = static_cast<std::uint8_t>(rng_());
      break;
    case 2: {
      const int widths[] = {1, 2, 4};
      put_int(b, at, kInteresting[below(sizeof kInteresting / sizeof kInteresting[0])], widths[below(3)],
              below(4) != 0);
      break;
    }
    case 3: {
      const int widths[] = {1, 2, 4};
      const int width = widths[below(3)];
      const bool big = below(4) != 0;
      const std::int32_t delta = static_cast<std::int32_t>(below(33)) - 16;
      put_int(b, at, get_int(b, at, width, big) + static_cast<std::uint32_t>(delta), width, big);
      break;
    }
    case 4: {
      const std::size_t n = std::min(b.size() - at, 1 + below(below(2) != 0 ? 16 : 512));
      b.erase(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
      break;
    }
    case 5: {
      if (b.size() >= max_len) {
        break;
      }
      const std::size_t n = 1 + below(below(2) != 0 ? 8 : 256);
      Bytes ins(n);
      const std::uint8_t fill = static_cast<std::uint8_t>(rng_());
      const bool same = below(2) != 0;
      for (auto &v : ins) {
        v = same ? fill : static_cast<std::uint8_t>(rng_());
      }
      b.insert(b.begin() + static_cast<std::ptrdiff_t>(at), ins.begin(), ins.end());
      break;
    }
    case 6: {
      const std::size_t from = below(b.size());
      const std::size_t n = std::min({b.size() - from, b.size() - at, 1 + below(64)});
      std::memmove(b.data() + at, b.data() + from, n);
      break;
    }
    case 7: {
      if (corpus.empty()) {
        break;
      }
      const Bytes &other = corpus[below(corpus.size())];
      if (other.empty()) {
        break;
      }
      const std::size_t from = below(other.size());
      const std::size_t n = std::min(other.size() - from, 1 + below(512));
      if (below(2) != 0) {
        const std::size_t m = std::min(n, b.size() - at);
        std::memcpy(b.data() + at, other.data() + from, m);
      } else if (b.size() + n <= max_len) {
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(at), other.begin() + static_cast<std::ptrdiff_t>(from),
                 other.begin() + static_cast<std::ptrdiff_t>(from + n));
      }
      break;
    }
    case 8:
      b.resize(at + 1);
      break;
    case 9: {
      const std::string &w = dictionary()[below(dictionary().size())];
      if (below(2) != 0 && b.size() + w.size() <= max_len) {
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(at), w.begin(), w.end());
      } else {
        const std::size_t m = std::min(w.size(), b.size() - at);
        std::memcpy(b.data() + at, w.data(), m);
      }
      break;
    }
    case 10: {
      std::size_t hit = b.size();
      for (std::size_t tries = 0; tries < 64 && hit == b.size(); ++tries) {
        const std::size_t p = below(b.size() > 4 ? b.size() - 4 : 1);
        if (b.size() >= 8 && (std::memcmp(b.data() + p, "8BIM", 4) == 0 || std::memcmp(b.data() + p, "8B64", 4) == 0)) {
          hit = p;
        }
      }
      if (hit + 12 <= b.size()) {
        put_int(b, hit + 8, kInteresting[below(sizeof kInteresting / sizeof kInteresting[0])], 4, true);
      } else {
        b[at] = static_cast<std::uint8_t>(~b[at]);
      }
      break;
    }
    default: {
      const std::size_t n = std::min(b.size() - at, 1 + below(32));
      const std::uint8_t v = below(2) != 0 ? 0 : 0xff;
      std::memset(b.data() + at, v, n);
      break;
    }
    }
  }

  std::mt19937_64 rng_;
};

int usage() {
  std::fprintf(stderr,
               "usage: editor-fuzz --list\n"
               "       editor-fuzz <target> <corpus-dir> [--seconds N] [--crashes DIR] [--max-len N] [--seed N]\n"
               "                   [--timeout S] [--extra DIR]...\n"
               "       editor-fuzz <target> --run FILE...\n"
               "       editor-fuzz <target> --minimize CRASH OUT\n"
               "       editor-fuzz --seeds OUT-DIR [PSD-DIR]...\n");
  return 2;
}

std::vector<fs::path> files_in(const fs::path &dir) {
  std::vector<fs::path> out;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    return out;
  }
  for (const auto &e : fs::directory_iterator(dir, ec)) {
    if (e.is_regular_file() && e.path().filename().string()[0] != '.') {
      out.push_back(e.path());
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

int run_files(const fuzz::Target &t, int argc, char **argv, int from) {
  for (int i = from; i < argc; ++i) {
    const Bytes b = read_file(argv[i]);
    current = &b;
    t.run(b.data(), b.size());
    std::printf("ok %s (%zu bytes)\n", argv[i], b.size());
  }
  return 0;
}

bool crashes(const fuzz::Target &t, const Bytes &b, int timeout) {
  const pid_t pid = fork();
  if (pid == 0) {
    const int devnull = open("/dev/null", O_WRONLY);
    if (devnull >= 0) {
      dup2(devnull, 2);
    }
    crash_dir[0] = '\0';
    arm_timer(timeout);
    t.run(b.data(), b.size());
    _exit(0);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int minimize(const fuzz::Target &t, const fs::path &in, const fs::path &out, int timeout) {
  Bytes b = read_file(in);
  if (!crashes(t, b, timeout)) {
    std::fprintf(stderr, "editor-fuzz: %s does not crash\n", in.c_str());
    return 1;
  }
  for (std::size_t chunk = std::max<std::size_t>(1, b.size() / 2); chunk >= 1; chunk /= 2) {
    bool progress = true;
    while (progress) {
      progress = false;
      for (std::size_t at = 0; at < b.size();) {
        Bytes trial = b;
        trial.erase(trial.begin() + static_cast<std::ptrdiff_t>(at),
                    trial.begin() + static_cast<std::ptrdiff_t>(std::min(b.size(), at + chunk)));
        if (crashes(t, trial, timeout)) {
          b = std::move(trial);
          progress = true;
        } else {
          at += chunk;
        }
      }
    }
    if (chunk == 1) {
      break;
    }
  }
  write_file(out, b);
  std::printf("minimized %s: %zu bytes -> %s\n", in.c_str(), b.size(), out.c_str());
  return 0;
}

Bytes rgba_pattern(int w, int h) {
  Bytes px(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  for (std::size_t i = 0; i < px.size(); ++i) {
    px[i] = static_cast<std::uint8_t>((i * 37) ^ (i >> 5));
  }
  for (std::size_t i = 3; i < px.size(); i += 4) {
    px[i] = static_cast<std::uint8_t>(i % 7 == 0 ? 0 : 200 + i % 56);
  }
  return px;
}

Bytes exif_jpeg(const Bytes &jpeg, int orientation) {
  const std::uint8_t tiff[] = {'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1,
                               0, static_cast<std::uint8_t>(orientation), 0, 0, 0, 0, 0, 0};
  Bytes app1 = {0xff, 0xe1, 0, 0, 'E', 'x', 'i', 'f', 0, 0};
  app1.insert(app1.end(), std::begin(tiff), std::end(tiff));
  const std::size_t len = app1.size() - 2;
  app1[2] = static_cast<std::uint8_t>(len >> 8);
  app1[3] = static_cast<std::uint8_t>(len);
  Bytes out(jpeg.begin(), jpeg.begin() + 2);
  out.insert(out.end(), app1.begin(), app1.end());
  out.insert(out.end(), jpeg.begin() + 2, jpeg.end());
  return out;
}

void block_slices(const Bytes &file, const fs::path &out, std::size_t &counts_desc, std::size_t &counts_engine,
                  std::size_t &counts_linked) {
  static const char *kDescKeys[] = {"lfx2", "TySh", "SoLd", "SoLE", "PlLd", "artb", "artd", "vscg", "vmsk", "vogk",
                                    "GdFl", "PtFl", "SoCo", "blwh", "CgEd", "pths", "anFX", "shmd", "Txt2", "lfxs"};
  static const char *kLinkedKeys[] = {"lnk2", "lnk3", "lnkD", "lnkE"};
  for (std::size_t p = 0; p + 12 <= file.size(); ++p) {
    if (std::memcmp(file.data() + p, "8BIM", 4) != 0 && std::memcmp(file.data() + p, "8B64", 4) != 0) {
      continue;
    }
    const std::string key(reinterpret_cast<const char *>(file.data() + p + 4), 4);
    const std::uint32_t len = static_cast<std::uint32_t>(file[p + 8]) << 24 | static_cast<std::uint32_t>(file[p + 9]) << 16 |
                              static_cast<std::uint32_t>(file[p + 10]) << 8 | file[p + 11];
    if (len == 0 || p + 12 + len > file.size() || len > (1u << 20)) {
      continue;
    }
    const Bytes block(file.begin() + static_cast<std::ptrdiff_t>(p + 12),
                      file.begin() + static_cast<std::ptrdiff_t>(p + 12 + len));
    for (const char *k : kLinkedKeys) {
      if (key == k) {
        write_file(out / "linked" / name_of(block), block);
        ++counts_linked;
      }
    }
    bool desc = false;
    for (const char *k : kDescKeys) {
      desc = desc || key == k;
    }
    if (!desc) {
      continue;
    }
    for (std::size_t q = 0; q + 8 <= block.size(); ++q) {
      if (block[q] == 0 && block[q + 1] == 0 && block[q + 2] == 0 && block[q + 3] == 16 && block[q + 4] == 0 &&
          block[q + 5] == 0 && block[q + 6] == 0) {
        const Bytes slice(block.begin() + static_cast<std::ptrdiff_t>(q), block.end());
        write_file(out / "descriptor" / name_of(slice), slice);
        ++counts_desc;
      }
      if (std::memcmp(block.data() + q, "tdta", 4) == 0 && q + 8 <= block.size()) {
        const std::uint32_t n = static_cast<std::uint32_t>(block[q + 4]) << 24 |
                                static_cast<std::uint32_t>(block[q + 5]) << 16 |
                                static_cast<std::uint32_t>(block[q + 6]) << 8 | block[q + 7];
        if (q + 8 + n <= block.size()) {
          const Bytes slice(block.begin() + static_cast<std::ptrdiff_t>(q + 8),
                            block.begin() + static_cast<std::ptrdiff_t>(q + 8 + n));
          write_file(out / "engine" / name_of(slice), slice);
          ++counts_engine;
        }
      }
    }
  }
}

int seeds(const fs::path &out, int argc, char **argv, int from) {
  for (const fuzz::Target &t : fuzz::targets()) {
    fs::create_directories(out / t.name);
  }
  editor::ThreadPool pool(2);
  std::size_t psd_files = 0;
  std::size_t descs = 0;
  std::size_t engines = 0;
  std::size_t linked = 0;
  for (int i = from; i < argc; ++i) {
    std::error_code ec;
    for (const auto &e : fs::recursive_directory_iterator(argv[i], ec)) {
      const std::string ext = e.path().extension().string();
      if (!e.is_regular_file() || (ext != ".psd" && ext != ".psb" && ext != ".PSD")) {
        continue;
      }
      const Bytes file = read_file(e.path());
      block_slices(file, out, descs, engines, linked);
      if (file.size() <= (std::size_t{256} << 10)) {
        write_file(out / "psd" / name_of(file), file);
        write_file(out / "psd-import" / name_of(file), file);
        ++psd_files;
      }
    }
  }
  for (int depth : {8, 16}) {
    for (bool gray : {false, true}) {
      Bytes psd;
      std::vector<editor::PsdOutLayer> layers(3);
      layers[0].section = editor::PsdSection::GroupOpen;
      layers[0].name = "Group";
      layers[1].name = "Paint";
      layers[1].rect = {2, 3, 13, 9};
      layers[1].blend_key = "mul ";
      layers[1].opacity = 180;
      layers[1].rgba = [](int, int rows, std::uint8_t *dst, std::size_t stride) {
        for (std::size_t k = 0; k < static_cast<std::size_t>(rows) * stride; ++k) {
          dst[k] = static_cast<std::uint8_t>(k * 13 + 7);
        }
      };
      layers[1].has_mask = true;
      layers[1].mask_rect = {4, 4, 6, 5};
      layers[1].mask_default = 0;
      layers[1].mask = [](int, int rows, std::uint8_t *dst, std::size_t stride) {
        for (std::size_t k = 0; k < static_cast<std::size_t>(rows) * stride; ++k) {
          dst[k] = static_cast<std::uint8_t>(k * 29);
        }
      };
      layers[2].section = editor::PsdSection::GroupEnd;
      std::vector<editor::PsdOutChannel> channels(1);
      channels[0].name = "Alpha 1";
      channels[0].rows = layers[1].mask;
      editor::write_psd(
          20, 14, layers,
          [](int, int rows, std::uint8_t *dst, std::size_t stride) {
            for (std::size_t k = 0; k < static_cast<std::size_t>(rows) * stride; ++k) {
              dst[k] = static_cast<std::uint8_t>(k * 3);
            }
          },
          [&psd](const std::uint8_t *d, std::size_t n) { psd.insert(psd.end(), d, d + n); }, pool, channels, {}, depth,
          gray);
      write_file(out / "psd" / name_of(psd), psd);
      write_file(out / "psd-import" / name_of(psd), psd);
    }
  }
  const Bytes px = rgba_pattern(17, 11);
  const editor::ByteBuffer png = editor::encode_png(px.data(), 17, 11, 17 * 4, nullptr);
  const Bytes png_bytes(png.begin(), png.end());
  Bytes png16;
  editor::encode_png_bands(
      9, 7,
      [](int, int rows, std::uint8_t *dst, std::size_t stride) {
        for (std::size_t k = 0; k < static_cast<std::size_t>(rows) * stride; ++k) {
          dst[k] = static_cast<std::uint8_t>(k * 11);
        }
      },
      [&png16](const std::uint8_t *d, std::size_t n) { png16.insert(png16.end(), d, d + n); }, nullptr, 3,
      std::size_t{16} << 20, 16);
  Bytes png_icc;
  editor::encode_png_bands(
      5, 4,
      [&px](int, int rows, std::uint8_t *dst, std::size_t stride) {
        for (std::size_t k = 0; k < static_cast<std::size_t>(rows) * stride; ++k) {
          dst[k] = px[k % px.size()];
        }
      },
      editor::with_png_xmp(editor::with_png_icc([&png_icc](const std::uint8_t *d,
                                                            std::size_t n) { png_icc.insert(png_icc.end(), d, d + n); },
                                                editor::srgb_profile()->icc, "sRGB"),
                           "<x:xmpmeta/>"),
      nullptr);
  const editor::ByteBuffer jpeg = editor::encode_jpeg(px.data(), 17, 11, 17 * 4, 80);
  const editor::ByteBuffer jpeg_icc = editor::jpeg_with_xmp(editor::jpeg_with_icc(jpeg, editor::srgb_profile()->icc),
                                                            "<x:xmpmeta/>");
  const Bytes jpeg_bytes(jpeg.begin(), jpeg.end());
  std::vector<Bytes> images = {png_bytes, png16, png_icc, jpeg_bytes, Bytes(jpeg_icc.begin(), jpeg_icc.end()),
                               exif_jpeg(jpeg_bytes, 6), exif_jpeg(jpeg_bytes, 3),
                               editor::encode_tiff_rgba(17, 11, px.data(), editor::srgb_profile()->icc, "<x:xmpmeta/>"),
                               editor::encode_bmp_rgb(17, 11, px.data())};
  std::vector<std::array<std::uint8_t, 3>> palette = {{0, 0, 0}, {255, 0, 0}, {0, 255, 0}, {0, 0, 255}};
  Bytes indices(17 * 11);
  for (std::size_t k = 0; k < indices.size(); ++k) {
    indices[k] = static_cast<std::uint8_t>(k % 4);
  }
  images.push_back(editor::encode_gif(17, 11, palette, indices.data(), 2));
  const editor::BandSource pattern_rows = [&px](int y, int rows, std::uint8_t *dst, std::size_t stride) {
    std::memcpy(dst, px.data() + static_cast<std::size_t>(y) * stride, static_cast<std::size_t>(rows) * stride);
  };
  for (const editor::TgaOptions &o : {editor::TgaOptions{32, true, false}, editor::TgaOptions{24, false, false},
                                      editor::TgaOptions{16, true, false}, editor::TgaOptions{24, true, true}}) {
    Bytes tga;
    editor::encode_tga(17, 11, o, pattern_rows, [&tga](const std::uint8_t *d, std::size_t n) { tga.insert(tga.end(), d, d + n); });
    images.push_back(std::move(tga));
  }
  for (const editor::PnmOptions &o :
       {editor::PnmOptions{editor::PnmKind::Pbm, false, 8, false}, editor::PnmOptions{editor::PnmKind::Pbm, true, 8, false},
        editor::PnmOptions{editor::PnmKind::Pgm, true, 8, false}, editor::PnmOptions{editor::PnmKind::Ppm, false, 8, false},
        editor::PnmOptions{editor::PnmKind::Pam, false, 8, false}, editor::PnmOptions{editor::PnmKind::Pam, false, 8, true}}) {
    Bytes pnm;
    editor::encode_pnm(17, 11, o, pattern_rows, [&pnm](const std::uint8_t *d, std::size_t n) { pnm.insert(pnm.end(), d, d + n); });
    images.push_back(std::move(pnm));
  }
  const std::string deep_pgm = "P5\n# deep\n3 2 1000\n";
  images.push_back(Bytes(deep_pgm.begin(), deep_pgm.end()));
  images.back().resize(images.back().size() + 12, 0x83);
  for (const std::uint8_t mode : {0x00, 0x03, 0x05, 0x06, 0x0B}) {
    Bytes raw = {17, 3, mode, 5};
    raw.insert(raw.end(), px.begin(), px.end());
    write_file(out / "raw" / name_of(raw), raw);
  }
  for (const Bytes &img : images) {
    write_file(out / "image" / name_of(img), img);
    write_file(out / "image-stb" / name_of(img), img);
    if (editor::png_signature(img.data(), img.size())) {
      write_file(out / "png" / name_of(img), img);
    }
    if (img.size() > 4 && (img[0] == 'I' || img[0] == 'M') && img[0] == img[1]) {
      write_file(out / "tiff" / name_of(img), img);
    }
  }
  for (const std::string &key : editor::builtin_profile_keys()) {
    const editor::ProfilePtr p = editor::builtin_profile(key);
    if (p) {
      write_file(out / "icc" / name_of(p->icc), p->icc);
    }
  }
  write_file(out / "icc" / "synthetic-cmyk", editor::synthetic_cmyk_profile());
  int sessions = 0;
  for (unsigned s = 1; s <= 6; ++s) {
    const fuzz::RecordedSession r = fuzz::record_session(s, 10);
    write_file(out / "journal" / name_of(r.input), r.input);
    ++sessions;
  }
  std::printf("seeds: %zu psd files, %zu descriptor slices, %zu engine data, %zu linked blocks, %zu images, %d "
              "journals\n",
              psd_files, descs, engines, linked, images.size(), sessions);
  return 0;
}

int fuzz_loop(const fuzz::Target &t, const fs::path &corpus_dir, int argc, char **argv, int from) {
  double seconds = 60;
  std::size_t max_len = 0;
  std::uint64_t seed = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                       static_cast<std::uint64_t>(getpid());
  int timeout = 20;
  std::vector<fs::path> extra;
  fs::path crashes_dir = corpus_dir.parent_path() / "crashes";
  for (int i = from; i < argc; ++i) {
    const std::string a = argv[i];
    if (i + 1 >= argc) {
      return usage();
    }
    if (a == "--seconds") {
      seconds = std::atof(argv[++i]);
    } else if (a == "--crashes") {
      crashes_dir = argv[++i];
    } else if (a == "--max-len") {
      max_len = static_cast<std::size_t>(std::atoll(argv[++i]));
    } else if (a == "--seed") {
      seed = static_cast<std::uint64_t>(std::atoll(argv[++i]));
    } else if (a == "--timeout") {
      timeout = std::atoi(argv[++i]);
    } else if (a == "--extra") {
      extra.emplace_back(argv[++i]);
    } else {
      return usage();
    }
  }
  fs::create_directories(corpus_dir);
  fs::create_directories(crashes_dir);
  std::snprintf(crash_dir, sizeof crash_dir, "%s", crashes_dir.c_str());
  __sanitizer_set_death_callback(on_death);
  std::signal(SIGALRM, on_alarm);
  Coverage cov;
  std::vector<Bytes> corpus;
  std::vector<fs::path> inputs = files_in(corpus_dir);
  for (const fs::path &d : extra) {
    for (const fs::path &p : files_in(d)) {
      inputs.push_back(p);
    }
  }
  std::size_t seed_max = 0;
  const auto start = std::chrono::steady_clock::now();
  std::uint64_t execs = 0;
  for (const fs::path &p : inputs) {
    Bytes b = read_file(p);
    seed_max = std::max(seed_max, b.size());
    current = &b;
    cov.reset();
    arm_timer(timeout);
    t.run(b.data(), b.size());
    arm_timer(0);
    ++execs;
    if (cov.collect() > 0 || corpus.empty()) {
      if (p.parent_path() != corpus_dir) {
        write_file(corpus_dir / name_of(b), b);
      }
      corpus.push_back(std::move(b));
    }
  }
  if (max_len == 0) {
    max_len = std::max<std::size_t>(seed_max + seed_max / 4, 4096);
  }
  if (corpus.empty()) {
    corpus.push_back(Bytes(16, 0));
  }
  std::fprintf(stderr, "editor-fuzz %s: %zu inputs loaded, corpus %zu, features %zu, counters %zu, max-len %zu\n",
               t.name, inputs.size(), corpus.size(), cov.features(), cov.counters(), max_len);
  Mutator m(seed);
  Bytes b;
  auto last = start;
  std::uint64_t last_execs = execs;
  for (;;) {
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double>(now - start).count();
    if (elapsed >= seconds) {
      break;
    }
    if (std::chrono::duration<double>(now - last).count() >= 15) {
      std::fprintf(stderr, "editor-fuzz %s: %.0fs execs %llu (%.0f/s) corpus %zu features %zu edges %zu\n", t.name,
                   elapsed, static_cast<unsigned long long>(execs),
                   static_cast<double>(execs - last_execs) / std::chrono::duration<double>(now - last).count(),
                   corpus.size(), cov.features(), cov.edges());
      last = now;
      last_execs = execs;
    }
    const std::size_t pick = m.below(2) != 0 && corpus.size() > 8 ? corpus.size() - 1 - m.below(corpus.size() / 4)
                                                                  : m.below(corpus.size());
    b = corpus[pick];
    m.mutate(b, corpus, max_len);
    current = &b;
    cov.reset();
    arm_timer(timeout);
    t.run(b.data(), b.size());
    arm_timer(0);
    ++execs;
    if (cov.collect() > 0) {
      write_file(corpus_dir / name_of(b), b);
      corpus.push_back(b);
    }
  }
  const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("editor-fuzz %s: done %.0fs execs %llu corpus %zu features %zu edges %zu\n", t.name, elapsed,
              static_cast<unsigned long long>(execs), corpus.size(), cov.features(), cov.edges());
  return 0;
}

}

int main(int argc, char **argv) {
  if (argc < 2) {
    return usage();
  }
  const std::string first = argv[1];
  if (first == "--list") {
    for (const fuzz::Target &t : fuzz::targets()) {
      std::printf("%s\n", t.name);
    }
    return 0;
  }
  if (first == "--seeds") {
    return argc < 3 ? usage() : seeds(argv[2], argc, argv, 3);
  }
  const fuzz::Target *t = fuzz::find_target(first);
  if (t == nullptr || argc < 3) {
    return usage();
  }
  const std::string mode = argv[2];
  if (mode == "--run") {
    return run_files(*t, argc, argv, 3);
  }
  if (mode == "--minimize") {
    return argc < 5 ? usage() : minimize(*t, argv[3], argv[4], 20);
  }
  return fuzz_loop(*t, argv[2], argc, argv, 3);
}
