#include "fuzz_targets.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/codecs/raw_codec.hpp"
#include "editor/assets/codecs/tiff_codec.hpp"
#include "editor/assets/psd/psd_codec.hpp"
#include "editor/assets/store/asset_store.hpp"
#include "editor/assets/store/journal.hpp"
#include "editor/base/sha256.hpp"
#include "editor/color/color_profile.hpp"
#include "editor/color/proof_lut.hpp"
#include "editor/document/document.hpp"
#include "editor/document/kernel/kernel.hpp"
#include "editor/document/psd/psd_document.hpp"
#include "editor/document/psd/psd_smart.hpp"
#include "editor/document/psd/psd_text.hpp"
#include "editor/host/frame.hpp"
#include "editor/scheduler/thread_pool.hpp"
#include "editor/worker/service.hpp"
#include "../../src/assets/psd/psd_descriptor_internal.hpp"
#include "../../src/document/psd/psd_text_internal.hpp"
#include "../support/wal_lines.hpp"
#include "editor/assets/store/wal_frame.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <unistd.h>
#include <vector>

namespace fuzz {

namespace {

using namespace editor;
using Bytes = std::vector<std::uint8_t>;

ThreadPool &pool() {
  static ThreadPool p(2);
  return p;
}

TextEngine &typeset() {
  static TextEngine t;
  return t;
}

bool fits(int w, int h) {
  return w > 0 && h > 0 && static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) <= kMaxFuzzPixels;
}

void guarded(void (*body)(const std::uint8_t *, std::size_t), const std::uint8_t *data, std::size_t size) {
  try {
    body(data, size);
  } catch (const std::exception &) {
  }
}

std::uint64_t sink_sum = 0;

RowSink counting_sink() {
  return [](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
    if (rows > 0 && rgba != nullptr) {
      sink_sum += static_cast<std::uint64_t>(y) + rgba[0] + rgba[(static_cast<std::size_t>(rows) - 1) * stride];
    }
  };
}

void psd_buffers(const std::uint8_t *data, std::size_t size) {
  int w = 0;
  int h = 0;
  if (!psd_dimensions(data, size, w, h) || !fits(w, h)) {
    return;
  }
  ImportEstimate estimate;
  if (estimate_psd(data, size, estimate) && estimate.bytes > kMaxFuzzBytes) {
    return;
  }
  PsdDocument psd;
  std::string error;
  read_psd(data, size, psd, error, pool(), PsdPixels::Buffers);
  psd_icc(data, size);
}

void psd_import(const std::uint8_t *data, std::size_t size) {
  int w = 0;
  int h = 0;
  if (!psd_dimensions(data, size, w, h) || !fits(w, h)) {
    return;
  }
  ImportEstimate estimate;
  if (estimate_psd(data, size, estimate) && estimate.bytes > kMaxFuzzBytes) {
    return;
  }
  PsdDocument psd;
  std::string error;
  if (!read_psd(data, size, psd, error, pool(), PsdPixels::Streamed)) {
    return;
  }
  psd.fetch = [data, size](std::size_t offset, std::size_t n, std::uint8_t *dst) {
    if (offset > size || n > size - offset) {
      return false;
    }
    std::memcpy(dst, data + offset, n);
    return true;
  };
  const RowSink sink = counting_sink();
  psd_composite_rows(psd, sink, &sink, error, pool());
  for (std::size_t i = 0; i < psd.alpha_sources.size(); ++i) {
    Bytes plane;
    psd_alpha_bytes(psd, i, plane, error);
  }
  for (const PsdLayer &l : psd.layers) {
    if (l.has_mask) {
      Bytes m;
      psd_mask_bytes(psd, l.mask, m, error);
    }
  }
  DocState state;
  state.width = psd.width;
  state.height = psd.height;
  std::uint64_t ids = 0;
  std::uint64_t clock = 0;
  import_psd(psd, state, ids, clock, pool(), typeset());
  if (psd.depth == 16) {
    complete_low_planes(state);
  }
}

void image_open(const std::uint8_t *data, std::size_t size) {
  sniff_image(data, size);
  embedded_icc(data, size);
  embedded_xmp(data, size);
  image_orientation(data, size);
  int w = 0;
  int h = 0;
  oriented_dimensions(data, size, w, h);
  if (!image_dimensions(data, size, w, h) || !fits(w, h)) {
    return;
  }
  ImportEstimate estimate;
  if (estimate_image(data, size, estimate) && estimate.bytes > kMaxFuzzBytes) {
    return;
  }
  const RowSink sink = counting_sink();
  std::string error;
  DecodeStats stats;
  decode_image(data, size, sink, error, &stats, &sink);
}

void raw_layout(const std::uint8_t *data, std::size_t size) {
  if (size < 4) {
    return;
  }
  RawLayout l;
  l.width = 1 + data[0] % 64;
  l.channels = data[1] & 0x80 ? data[1] % 64 : 1 + data[1] % 8;
  l.depth = data[2] & 1 ? 16 : 8;
  l.interleaved = (data[2] & 2) != 0;
  l.little_endian = (data[2] & 4) != 0;
  l.header = data[3] % 64;
  const std::uint8_t *body = data + 4;
  const std::size_t n = size - 4;
  const std::uint64_t row = static_cast<std::uint64_t>(l.width) * static_cast<std::uint64_t>(std::max(l.channels, 1)) *
                            static_cast<std::uint64_t>(l.depth / 8);
  l.height = static_cast<int>(std::min<std::uint64_t>(n > l.header ? (n - l.header) / row : 0, 4096)) + (data[2] & 8 ? 1 : 0);
  std::string error;
  Bytes planes;
  const std::size_t sample = static_cast<std::size_t>(l.depth / 8);
  const bool ok = decode_raw(
      body, n, l,
      [&](int, int rows, const std::uint8_t *src) {
        planes.insert(planes.end(), src, src + static_cast<std::size_t>(rows) * static_cast<std::size_t>(l.width) *
                                                    static_cast<std::size_t>(l.channels) * sample);
      },
      error);
  if (!ok) {
    return;
  }
  const std::size_t plane = static_cast<std::size_t>(l.width) * static_cast<std::size_t>(l.height) * sample;
  const int band = std::min(raw_band_rows(l), l.height);
  Bytes ordered(planes.size());
  std::size_t at = 0;
  for (int y = 0; y < l.height; y += band) {
    const std::size_t slice = static_cast<std::size_t>(std::min(band, l.height - y)) * static_cast<std::size_t>(l.width) * sample;
    for (int c = 0; c < l.channels; ++c) {
      std::memcpy(ordered.data() + static_cast<std::size_t>(c) * plane + static_cast<std::size_t>(y) * l.width * sample,
                  planes.data() + at, slice);
      at += slice;
    }
  }
  Bytes again;
  encode_raw(
      l,
      [&](int y, int rows, std::uint8_t *dst) {
        const std::size_t slice = static_cast<std::size_t>(rows) * static_cast<std::size_t>(l.width) * sample;
        for (int c = 0; c < l.channels; ++c) {
          std::memcpy(dst + static_cast<std::size_t>(c) * slice,
                      ordered.data() + static_cast<std::size_t>(c) * plane + static_cast<std::size_t>(y) * l.width * sample, slice);
        }
      },
      [&](std::uint64_t at, const std::uint8_t *d, std::size_t k) {
        again.resize(std::max<std::size_t>(again.size(), static_cast<std::size_t>(at) + k));
        std::memcpy(again.data() + at, d, k);
      });
  if (again.size() != l.header + raw_data_bytes(l) ||
      std::memcmp(again.data() + l.header, body + l.header, static_cast<std::size_t>(raw_data_bytes(l))) != 0) {
    std::abort();
  }
}

void image_stb(const std::uint8_t *data, std::size_t size) {
  int w = 0;
  int h = 0;
  if (!image_dimensions(data, size, w, h) || !fits(w, h)) {
    return;
  }
  std::string error;
  decode_image_stb(data, size, counting_sink(), error);
}

void png_whole(const std::uint8_t *data, std::size_t size) {
  int w = 0;
  int h = 0;
  if (!png_dimensions(data, size, w, h) || !fits(w, h)) {
    return;
  }
  Image img;
  std::string error;
  decode_png(data, size, img, error);
}

void tiff_whole(const std::uint8_t *data, std::size_t size) {
  tiff_icc(data, size);
  tiff_orientation(data, size);
  tiff_xmp(data, size);
  int w = 0;
  int h = 0;
  if (!tiff_dimensions(data, size, w, h) || !fits(w, h)) {
    return;
  }
  std::string error;
  decode_tiff(data, size, counting_sink(), error);
}

void icc_profile(const std::uint8_t *data, std::size_t size) {
  ColorProfile parsed;
  std::string reason;
  parse_icc(data, size, parsed, reason);
  ProfilePtr p = profile_from_icc(data, size, reason);
  if (p) {
    ColorTransform to(*p, *srgb_profile());
    ColorTransform from(*srgb_profile(), *p);
    std::uint8_t px[16] = {0, 0, 0, 255, 255, 255, 255, 255, 128, 64, 32, 255, 7, 200, 99, 0};
    to.apply_rgba(px, 4);
    from.apply_rgba(px, 4);
    for (const ToneCurve &c : p->trc) {
      linear_table(c, 64);
    }
  }
  icc_is_cmyk_output(data, size);
  icc_description(Bytes(data, data + size));
}

void icc_proof(const std::uint8_t *data, std::size_t size) {
  const Bytes icc(data, data + size);
  std::string reason;
  ProofSettings settings;
  settings.proof_icc = icc;
  ProofLut lut;
  build_proof_lut(srgb_profile()->icc, srgb_profile()->icc, settings, 5, lut, reason);
  build_proof_lut(icc, srgb_profile()->icc, ProofSettings{synthetic_cmyk_profile()}, 5, lut, reason);
}

void descriptor(const std::uint8_t *data, std::size_t size) {
  Descriptor d;
  std::string error;
  std::size_t pos = 0;
  if (read_descriptor(data, size, pos, d, error)) {
    Bytes out;
    write_descriptor(out, d);
  }
  const Bytes block(data, data + size);
  Descriptor v;
  if (read_versioned_descriptor(block, 0, v, error)) {
    versioned_descriptor(v);
  }
}

void engine_data(const std::uint8_t *data, std::size_t size) {
  Descriptor d;
  std::string error;
  if (parse_engine_data(data, size, d, error)) {
    write_engine_data(d);
  }
}

void linked_files(const std::uint8_t *data, std::size_t size) {
  const Bytes block(data, data + size);
  for (const PsdLinkedFile &f : psd_linked_files(block)) {
    sink_sum += f.data_size + f.entry_size;
  }
}

struct TempRoot {
  std::string path;
  TempRoot() {
    const char *tmp = std::getenv("TMPDIR");
    std::string pattern = std::string(tmp && *tmp ? tmp : "/tmp") + "/editor-fuzz-journal-XXXXXX";
    std::vector<char> buf(pattern.begin(), pattern.end());
    buf.push_back('\0');
    if (!mkdtemp(buf.data())) {
      std::abort();
    }
    path = buf.data();
  }
  ~TempRoot() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  TempRoot(const TempRoot &) = delete;
  TempRoot &operator=(const TempRoot &) = delete;
};

const std::string &journal_root() {
  static TempRoot root;
  return root.path;
}

struct Session {
  Journal journal;
  AssetStore assets;
  Kernel kernel;
  Service service;
  int counter = 0;

  explicit Session(const std::string &dir) : journal(dir), assets(dir), kernel(pool(), journal, assets), service(kernel) {}
  ~Session() { journal.close_all(); }

  Json call(const std::string &method, const Json &payload, Blob *binary = nullptr) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "f" + std::to_string(++counter)},
             {"session_id", "fuzz"},
             {"method", method},
             {"payload", payload}};
    InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    OutFrame out = service.handle(in);
    if (binary != nullptr) {
      *binary = out.binary;
    }
    return Json::parse(out.json);
  }
};

void clear_dir(const std::string &dir) {
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir, ec);
}

void write_file(const std::string &path, const std::uint8_t *data, std::size_t size) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
}

Bytes read_file(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string composite_digest(Session &s, const std::string &doc, int w, int h) {
  Blob composite;
  Json r = s.call("composite.read", {{"document_id", doc}, {"rect", {{"x", 0}, {"y", 0}, {"w", w}, {"h", h}}}},
                  &composite);
  if (!r.value("ok", false) || composite.bytes() == nullptr) {
    return {};
  }
  return to_hex(sha256(composite.bytes(), composite.size));
}

ReplayResult replay_in(const std::string &dir, const std::uint8_t *data, std::size_t size) {
  ReplayResult out;
  if (size < 4) {
    return out;
  }
  std::size_t wal = static_cast<std::size_t>(data[0]) | static_cast<std::size_t>(data[1]) << 8 |
                    static_cast<std::size_t>(data[2]) << 16 | static_cast<std::size_t>(data[3]) << 24;
  wal = std::min(wal, size - 4);
  clear_dir(dir);
  {
    const std::string id = "D900";
    std::error_code ec;
    std::filesystem::create_directories(dir + "/journal", ec);
    write_file(dir + "/journal/" + id + ".wal", data + 4, wal);
    write_file(dir + "/journal/" + id + ".pack", data + 4 + wal, size - 4 - wal);
    Session s(dir);
    s.call("journal.list", Json::object());
    Json rec = s.call("document.recover", {{"journal_id", id}});
    if (!rec.value("ok", false) && rec.contains("error") && rec["error"].value("code", "") == "INTERRUPTED") {
      out.damaged = true;
      rec = s.call("document.recover", {{"journal_id", id}, {"truncate_corrupt", true}});
    }
    if (rec.value("ok", false)) {
      const Json &r = rec["result"];
      const int w = r.value("width", 0);
      const int h = r.value("height", 0);
      const std::string doc = r.value("document_id", "");
      out.ok = true;
      out.revision = r["recovery"].value("restored_revision", std::uint64_t{0});
      out.discarded = r["recovery"].value("discarded_bytes", std::uint64_t{0});
      if (fits(w, h)) {
        out.digest = composite_digest(s, doc, w, h);
      }
      s.call("document.close", {{"document_id", doc}});
    }
  }
  clear_dir(dir);
  return out;
}

void journal_replay(const std::uint8_t *data, std::size_t size) { replay_in(journal_root() + "/d", data, size); }

Json random_op(std::mt19937 &rng, const std::vector<std::string> &layers, int w, int h) {
  auto pick = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
  const std::string target = layers[static_cast<std::size_t>(pick(0, static_cast<int>(layers.size()) - 1))];
  const int x = pick(-8, w - 1);
  const int y = pick(-8, h - 1);
  const Json rect{{"x", x}, {"y", y}, {"w", pick(1, w)}, {"h", pick(1, h)}};
  switch (pick(0, 6)) {
  case 0:
    return {{"op", "layer.create"}, {"args", {{"name", "L" + std::to_string(pick(0, 999))}}}};
  case 1:
    return {{"op", "layer.blend.set"},
            {"target_id", target},
            {"args", {{"mode", pick(0, 1) != 0 ? "multiply" : "screen"}}}};
  case 2:
    return {{"op", "layer.opacity.set"}, {"target_id", target}, {"args", {{"opacity", pick(0, 100) / 100.0}}}};
  case 3:
    return {{"op", "selection.set"},
            {"args",
             {{"mode", "replace"},
              {"shape", {{"kind", pick(0, 1) != 0 ? "ellipse" : "rect"}, {"x", x}, {"y", y}, {"w", pick(1, w)},
                         {"h", pick(1, h)}}},
              {"antialias", true},
              {"feather", 0}}}};
  case 4:
    return {{"op", "mask.add"}, {"target_id", target}, {"args", {{"from", "selection"}}}};
  default:
    return {{"op", "fill.apply"},
            {"target_id", target},
            {"args", {{"color", {pick(0, 255), pick(0, 255), pick(0, 255), pick(1, 255)}}, {"rect", rect}}}};
  }
}

#define FUZZ_GUARD(fn)                                                                                                 \
  [](const std::uint8_t *d, std::size_t n) { guarded(fn, d, n); }

}

const std::vector<Target> &targets() {
  static const std::vector<Target> all = {
      {"psd", FUZZ_GUARD(psd_buffers)},
      {"psd-import", FUZZ_GUARD(psd_import)},
      {"image", FUZZ_GUARD(image_open)},
      {"image-stb", FUZZ_GUARD(image_stb)},
      {"raw", FUZZ_GUARD(raw_layout)},
      {"png", FUZZ_GUARD(png_whole)},
      {"tiff", FUZZ_GUARD(tiff_whole)},
      {"icc", FUZZ_GUARD(icc_profile)},
      {"icc-proof", FUZZ_GUARD(icc_proof)},
      {"descriptor", FUZZ_GUARD(descriptor)},
      {"engine", FUZZ_GUARD(engine_data)},
      {"linked", FUZZ_GUARD(linked_files)},
      {"journal", FUZZ_GUARD(journal_replay)},
  };
  return all;
}

const Target *find_target(const std::string &name) {
  for (const Target &t : targets()) {
    if (name == t.name) {
      return &t;
    }
  }
  return nullptr;
}

RecordedSession record_session(unsigned seed, int ops) {
  RecordedSession out;
  const std::string dir = journal_root() + "/r";
  clear_dir(dir);
  std::mt19937 rng(seed);
  const int w = std::uniform_int_distribution<int>(16, 300)(rng);
  const int h = std::uniform_int_distribution<int>(16, 300)(rng);
  std::string doc;
  {
    Session s(dir);
    Json created = s.call("document.create", {{"name", "Fuzz"}, {"width", w}, {"height", h}, {"background", "white"}});
    doc = created["result"]["document_id"].get<std::string>();
    std::uint64_t rev = created["result"]["revision"];
    for (int i = 0; i < ops; ++i) {
      std::vector<std::string> layers;
      Json snap = s.call("document.snapshot", {{"document_id", doc}})["result"];
      for (const Json &n : snap["nodes"]) {
        layers.push_back(n["id"].get<std::string>());
      }
      if (std::uniform_int_distribution<int>(0, 9)(rng) == 0 && rev > 0) {
        Json undo = s.call("edit.undo", {{"document_id", doc}, {"expected_revision", rev}});
        if (undo.value("ok", false)) {
          rev = undo["result"]["revision"];
          ++out.ops;
        }
        continue;
      }
      Json tx{{"schema_version", "1.0"},
              {"transaction_id", "fz-" + std::to_string(seed) + "-" + std::to_string(i)},
              {"document_id", doc},
              {"expected_revision", rev},
              {"origin", "human"},
              {"label", "fuzz"},
              {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
              {"operations", Json::array({random_op(rng, layers, w, h)})}};
      Json c = s.call("edit.commit", {{"document_id", doc}, {"transaction", tx}});
      if (c.value("ok", false)) {
        rev = c["result"]["revision"];
        ++out.ops;
      }
    }
    Json snap = s.call("document.snapshot", {{"document_id", doc}})["result"];
    out.digest = composite_digest(s, doc, snap["width"], snap["height"]);
    out.revision = rev;
    const test_support::JournalFiles files = test_support::journal_for(s.journal.directory(), doc);
    Bytes wal;
    Bytes pack;
    for (const std::string &log : files.logs) {
      for (const std::string &line : test_support::wal_lines(log)) {
        if (line.find("\"kind\":\"header\"") == std::string::npos) {
          const std::string framed = frame_wal_record(line);
          wal.insert(wal.end(), framed.begin(), framed.end());
        }
      }
    }
    for (const std::string &p : files.packs) {
      const Bytes b = read_file(p);
      pack.insert(pack.end(), b.begin(), b.end());
    }
    out.input = journal_input(wal, pack);
  }
  clear_dir(dir);
  return out;
}

std::string replay_digest(const Bytes &input) { return replay_journal(input).digest; }

ReplayResult replay_journal(const Bytes &input) { return replay_in(journal_root() + "/p", input.data(), input.size()); }

Bytes journal_input(const Bytes &wal, const Bytes &pack) {
  Bytes out;
  const std::uint32_t n = static_cast<std::uint32_t>(wal.size());
  out.push_back(static_cast<std::uint8_t>(n));
  out.push_back(static_cast<std::uint8_t>(n >> 8));
  out.push_back(static_cast<std::uint8_t>(n >> 16));
  out.push_back(static_cast<std::uint8_t>(n >> 24));
  out.insert(out.end(), wal.begin(), wal.end());
  out.insert(out.end(), pack.begin(), pack.end());
  return out;
}

std::vector<std::uint8_t> edit_journal_record(const std::vector<std::uint8_t> &input, const std::string &key,
                                              const std::string &value, bool last, bool reframe) {
  const std::size_t wal = static_cast<std::size_t>(input[0]) | static_cast<std::size_t>(input[1]) << 8 |
                          static_cast<std::size_t>(input[2]) << 16 | static_cast<std::size_t>(input[3]) << 24;
  std::string text(input.begin() + 4, input.begin() + 4 + static_cast<std::ptrdiff_t>(wal));
  const std::string needle = "\"" + key + "\":";
  const std::size_t at = last ? text.rfind(needle) : text.find(needle);
  if (at == std::string::npos) {
    return {};
  }
  const std::size_t from = at + needle.size();
  const std::size_t to = text.find_first_of(",}", from);
  text.replace(from, to - from, value);
  if (reframe) {
    const std::string before = std::string(input.begin() + 4, input.begin() + 4 + static_cast<std::ptrdiff_t>(wal));
    std::size_t start = std::string::npos;
    std::size_t json = 0;
    std::size_t size = 0;
    std::size_t end = 0;
    std::size_t pos = 0;
    while (pos < before.size()) {
      const editor::WalFrame f = editor::read_wal_frame(before.data(), before.size(), pos);
      if (f.kind == editor::WalFrameKind::Bad) {
        break;
      }
      if (last || start == std::string::npos) {
        start = pos;
        json = f.json;
        size = f.size;
        end = f.next;
      }
      pos = f.next;
    }
    if (start == std::string::npos) {
      return {};
    }
    editor::Json record = editor::Json::parse(before.substr(json, size));
    if (!record.is_object() || !record.contains(key)) {
      return {};
    }
    record[key] = "@@hostile@@";
    std::string line = record.dump();
    line.replace(line.find("\"@@hostile@@\""), 13, value);
    text = before.substr(0, start) + editor::frame_wal_record(line) + before.substr(end);
  }
  return journal_input(std::vector<std::uint8_t>(text.begin(), text.end()),
                       std::vector<std::uint8_t>(input.begin() + 4 + static_cast<std::ptrdiff_t>(wal), input.end()));
}

}
