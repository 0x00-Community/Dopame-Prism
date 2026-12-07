#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"
#include "editor/assets/codecs/png_codec.hpp"
#include "editor/assets/store/asset_store.hpp"
#include "editor/base/durable.hpp"
#include "editor/base/sha256.hpp"
#include "editor/base/temp_file.hpp"
#include "editor/document/args/asset_args.hpp"

#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>
#include <set>
#include <unistd.h>
#include <zlib.h>

inline std::vector<std::uint8_t> to_vector(const editor::ByteBuffer &b) {
  return std::vector<std::uint8_t>(b.begin(), b.end());
}

using namespace editor;
using namespace service_env;

namespace {

void put32(std::vector<std::uint8_t> &out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v >> 24));
  out.push_back(static_cast<std::uint8_t>(v >> 16));
  out.push_back(static_cast<std::uint8_t>(v >> 8));
  out.push_back(static_cast<std::uint8_t>(v));
}

void chunk(std::vector<std::uint8_t> &out, const char *type, const std::vector<std::uint8_t> &body) {
  put32(out, static_cast<std::uint32_t>(body.size()));
  std::size_t start = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), body.begin(), body.end());
  put32(out, static_cast<std::uint32_t>(crc32(0, out.data() + start, static_cast<uInt>(out.size() - start))));
}

std::uint8_t paeth_pred(int a, int b, int c) {
  int p = a + b - c;
  int pa = std::abs(p - a);
  int pb = std::abs(p - b);
  int pc = std::abs(p - c);
  return static_cast<std::uint8_t>(pa <= pb && pa <= pc ? a : (pb <= pc ? b : c));
}

struct PngSpec {
  int width;
  int height;
  int depth;
  int color;
  bool trns = false;
  int idat_split = 1;
};

std::vector<std::uint8_t> make_png(const PngSpec &s, std::mt19937 &rng) {
  const int channels = s.color == 0 || s.color == 3 ? 1 : s.color == 2 ? 3 : s.color == 4 ? 2 : 4;
  const std::size_t bits = static_cast<std::size_t>(channels * s.depth);
  const std::size_t stride = (static_cast<std::size_t>(s.width) * bits + 7) / 8;
  const std::size_t bpp = std::max<std::size_t>(1, bits / 8);
  std::vector<std::uint8_t> raw(stride * static_cast<std::size_t>(s.height));
  const int levels = s.color == 3 ? 7 : (1 << std::min(s.depth, 8));
  for (int y = 0; y < s.height; ++y) {
    for (std::size_t i = 0; i < stride; ++i) {
      std::uint8_t v = static_cast<std::uint8_t>(rng());
      if (s.depth < 8) {
        std::uint8_t packed = 0;
        for (int k = 0; k < 8 / s.depth; ++k) {
          packed = static_cast<std::uint8_t>((packed << s.depth) | (rng() % static_cast<unsigned>(levels)));
        }
        v = packed;
      } else if (s.color == 3) {
        v = static_cast<std::uint8_t>(rng() % 7);
      } else if ((y + static_cast<int>(i)) % 5 == 0) {
        v = static_cast<std::uint8_t>(y * 3);
      }
      raw[static_cast<std::size_t>(y) * stride + i] = v;
    }
  }
  std::vector<std::uint8_t> filtered;
  std::vector<std::uint8_t> zero(stride, 0);
  for (int y = 0; y < s.height; ++y) {
    const std::uint8_t *row = raw.data() + static_cast<std::size_t>(y) * stride;
    const std::uint8_t *prev = y ? row - stride : zero.data();
    std::uint8_t f = static_cast<std::uint8_t>(y % 5);
    filtered.push_back(f);
    for (std::size_t i = 0; i < stride; ++i) {
      int a = i >= bpp ? row[i - bpp] : 0;
      int b = prev[i];
      int c = i >= bpp ? prev[i - bpp] : 0;
      int pred = f == 0 ? 0 : f == 1 ? a : f == 2 ? b : f == 3 ? (a + b) / 2 : paeth_pred(a, b, c);
      filtered.push_back(static_cast<std::uint8_t>(row[i] - pred));
    }
  }
  uLongf zlen = compressBound(static_cast<uLong>(filtered.size()));
  std::vector<std::uint8_t> z(zlen);
  compress2(z.data(), &zlen, filtered.data(), static_cast<uLong>(filtered.size()), 6);
  z.resize(zlen);
  std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  std::vector<std::uint8_t> ihdr;
  put32(ihdr, static_cast<std::uint32_t>(s.width));
  put32(ihdr, static_cast<std::uint32_t>(s.height));
  ihdr.insert(ihdr.end(), {static_cast<std::uint8_t>(s.depth), static_cast<std::uint8_t>(s.color), 0, 0, 0});
  chunk(png, "IHDR", ihdr);
  if (s.color == 3) {
    std::vector<std::uint8_t> plte;
    for (int i = 0; i < 7; ++i) {
      plte.insert(plte.end(), {static_cast<std::uint8_t>(i * 40), static_cast<std::uint8_t>(255 - i * 30),
                               static_cast<std::uint8_t>(i * 17)});
    }
    chunk(png, "PLTE", plte);
    if (s.trns) {
      chunk(png, "tRNS", {0, 128, 255});
    }
  } else if (s.trns && s.color == 0) {
    chunk(png, "tRNS", {0, 1});
  } else if (s.trns && s.color == 2) {
    chunk(png, "tRNS", {0, 0, 0, 0, 0, 0});
  }
  std::size_t part = (z.size() + static_cast<std::size_t>(s.idat_split) - 1) / static_cast<std::size_t>(s.idat_split);
  for (std::size_t at = 0; at < z.size(); at += part) {
    chunk(png, "IDAT",
          std::vector<std::uint8_t>(z.begin() + static_cast<std::ptrdiff_t>(at),
                                    z.begin() + static_cast<std::ptrdiff_t>(std::min(z.size(), at + part))));
  }
  chunk(png, "IEND", {});
  return png;
}

std::vector<std::uint8_t> decode_all(const std::vector<std::uint8_t> &file, bool stb, int &w, int &h, bool &streamed) {
  std::vector<std::uint8_t> out;
  if (!image_dimensions(file.data(), file.size(), w, h)) {
    CHECK(false);
    return out;
  }
  out.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 0);
  std::string error;
  DecodeStats stats;
  auto sink = [&](int y, int rows, const std::uint8_t *rgba, std::size_t stride) {
    for (int r = 0; r < rows; ++r) {
      std::copy(rgba + static_cast<std::size_t>(r) * stride, rgba + static_cast<std::size_t>(r) * stride + w * 4,
                out.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y + r) * w * 4));
    }
  };
  bool ok = stb ? decode_image_stb(file.data(), file.size(), sink, error)
                : decode_image(file.data(), file.size(), sink, error, &stats);
  if (!ok) {
    std::fprintf(stderr, "decode failed: %s\n", error.c_str());
  }
  CHECK(ok);
  streamed = stats.streamed;
  return out;
}

struct FakeClock {
  std::int64_t t = 1000;
};

}

TEST(png_streaming_matches_stb_for_every_format) {
  std::mt19937 rng(11);
  const PngSpec specs[] = {{300, 260, 8, 6},        {300, 260, 16, 6},      {257, 300, 8, 2},
                           {257, 300, 16, 2, true}, {200, 513, 8, 2, true}, {123, 99, 1, 0},
                           {123, 99, 2, 0},         {123, 99, 4, 0},        {123, 99, 8, 0, true},
                           {123, 99, 16, 0},        {77, 300, 8, 4},        {77, 300, 16, 4},
                           {301, 50, 1, 3},         {301, 50, 2, 3, true},  {301, 50, 4, 3},
                           {301, 50, 8, 3, true},   {1, 1, 8, 6},           {600, 520, 8, 6, false, 37}};
  for (const PngSpec &s : specs) {
    std::vector<std::uint8_t> png = make_png(s, rng);
    int w1 = 0, h1 = 0, w2 = 0, h2 = 0;
    bool streamed = false, unused = false;
    std::vector<std::uint8_t> a = decode_all(png, false, w1, h1, streamed);
    std::vector<std::uint8_t> b = decode_all(png, true, w2, h2, unused);
    CHECK(streamed);
    CHECK_EQ(w1, s.width);
    CHECK_EQ(h1, s.height);
    if (a != b) {
      std::fprintf(stderr, "mismatch for depth %d color %d trns %d\n", s.depth, s.color, s.trns ? 1 : 0);
    }
    CHECK(a == b);
  }
}

TEST(png_streaming_rejects_truncated_and_corrupt_data) {
  std::mt19937 rng(5);
  std::vector<std::uint8_t> png = make_png({400, 400, 8, 6}, rng);
  std::vector<std::uint8_t> cut(png.begin(), png.begin() + static_cast<std::ptrdiff_t>(png.size() / 2));
  std::string error;
  auto sink = [](int, int, const std::uint8_t *, std::size_t) {};
  CHECK(!decode_image(cut.data(), cut.size(), sink, error));
  CHECK(!error.empty());
  std::vector<std::uint8_t> bad = png;
  for (std::size_t i = 60; i < 200; ++i) {
    bad[i] ^= 0x5a;
  }
  error.clear();
  CHECK(!decode_image(bad.data(), bad.size(), sink, error));
  const std::uint8_t text[] = "not an image at all";
  CHECK(sniff_image(text, sizeof(text)) == ImageFormat::Unknown);
  CHECK(!decode_image(text, sizeof(text), sink, error));
}

TEST(jpeg_encode_decode_roundtrip) {
  const int w = 96;
  const int h = 64;
  std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      std::uint8_t *p = &rgba[(static_cast<std::size_t>(y) * w + x) * 4];
      p[0] = static_cast<std::uint8_t>(x * 2);
      p[1] = static_cast<std::uint8_t>(y * 3);
      p[2] = 128;
      p[3] = x < 8 ? 0 : 255;
    }
  }
  std::vector<std::uint8_t> jpg = to_vector(encode_jpeg(rgba.data(), w, h, static_cast<std::size_t>(w) * 4, 95));
  REQUIRE(!jpg.empty());
  CHECK(sniff_image(jpg.data(), jpg.size()) == ImageFormat::Jpeg);
  int dw = 0, dh = 0;
  bool streamed = false;
  std::vector<std::uint8_t> back = decode_all(jpg, false, dw, dh, streamed);
  CHECK_EQ(dw, w);
  CHECK_EQ(dh, h);
  int worst = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 12; x < w - 4; ++x) {
      for (int c = 0; c < 3; ++c) {
        int d = std::abs(back[(static_cast<std::size_t>(y) * w + x) * 4 + c] -
                         rgba[(static_cast<std::size_t>(y) * w + x) * 4 + c]);
        worst = std::max(worst, d);
      }
    }
  }
  CHECK(worst <= 12);
  CHECK(back[(static_cast<std::size_t>(10) * w + 2) * 4] >= 240);
}

TEST(temp_file_unlinks_unless_committed) {
  Env env;
  const std::string a = env.dir + "/a.tmp";
  const std::string b = env.dir + "/b.tmp";
  const std::string c = env.dir + "/c.tmp";
  for (const std::string &p : {a, b, c}) {
    std::ofstream(p) << "x";
  }
  {
    TempFile drop(a);
    TempFile keep(b);
    keep.commit();
    TempFile moved(c);
    TempFile owner(std::move(moved));
    CHECK(!moved.armed());
    CHECK(owner.armed());
  }
  CHECK(!std::filesystem::exists(a));
  CHECK(std::filesystem::exists(b));
  CHECK(!std::filesystem::exists(c));
}

TEST(asset_store_chunks_out_of_order_and_checksums) {
  const test_support::TempDir temp;
  const std::string &dir = temp.path();
  FakeClock clock;
  {
    AssetStore store(dir, [&] { return clock.t; });
    std::vector<std::uint8_t> data(200000);
    std::mt19937 rng(3);
    for (auto &b : data) {
      b = static_cast<std::uint8_t>(rng());
    }
    const std::size_t cb = kMinChunkBytes;
    Json begun = asset_begin(store, {{"name", "x.bin"}, {"size", data.size()}, {"chunk_bytes", cb}});
    std::string id = begun["asset_id"];
    CHECK_EQ(begun["chunks"].get<int>(), 4);
    auto send = [&](std::size_t index, bool corrupt) {
      std::size_t at = index * cb;
      std::size_t n = std::min(cb, data.size() - at);
      std::vector<std::uint8_t> part(data.begin() + static_cast<std::ptrdiff_t>(at),
                                     data.begin() + static_cast<std::ptrdiff_t>(at + n));
      std::string sha = to_hex(sha256(part.data(), part.size()));
      if (corrupt) {
        part[7] ^= 1;
      }
      return asset_chunk(store, {{"asset_id", id}, {"offset", at}, {"sha256", sha}}, part.data(), part.size());
    };
    bool threw = false;
    try {
      send(2, true);
    } catch (const Error &e) {
      threw = e.code() == StatusCode::Interrupted;
    }
    CHECK(threw);
    send(3, false);
    send(1, false);
    threw = false;
    try {
      asset_commit(store, {{"asset_id", id}});
    } catch (const Error &e) {
      threw = e.code() == StatusCode::InvalidArgument;
    }
    CHECK(threw);
    send(2, false);
    send(2, false);
    Json last = send(0, false);
    CHECK_EQ(last["received"].get<std::size_t>(), data.size());
    Sha256 manifest;
    for (std::size_t i = 0; i < 4; ++i) {
      std::size_t at = i * cb;
      Sha256Digest d = sha256(data.data() + at, std::min(cb, data.size() - at));
      manifest.update(d.data(), d.size());
    }
    Json ref = asset_commit(store, {{"asset_id", id}, {"chunks_sha256", to_hex(manifest.finish())}});
    CHECK_EQ(ref["sha256"].get<std::string>(), to_hex(sha256(data.data(), data.size())));
    CHECK_EQ(ref["size"].get<std::size_t>(), data.size());
    MappedFile mapped = store.map(id);
    REQUIRE(mapped.size() == data.size());
    CHECK(std::equal(data.begin(), data.end(), mapped.data()));
    Json got;
    Blob part = asset_read(store, {{"asset_id", id}, {"offset", 70000}, {"length", 100}}, got);
    CHECK_EQ(got["length"].get<std::size_t>(), std::size_t{100});
    CHECK(std::equal(part.bytes(), part.bytes() + 100, data.begin() + 70000));
    Blob tail = asset_read(store, {{"asset_id", id}, {"offset", 199990}, {"length", 100}}, got);
    CHECK_EQ(tail.size, std::size_t{10});
    clock.t += kAssetLeaseMs + 1;
    store.sweep();
    CHECK_EQ(store.live(), std::size_t{0});
    threw = false;
    try {
      store.map(id);
    } catch (const Error &e) {
      threw = e.code() == StatusCode::NotFound;
    }
    CHECK(threw);
  }
  std::error_code ec;
  CHECK(std::filesystem::is_empty(std::filesystem::path(dir) / "assets", ec));
}

TEST(asset_store_commit_retry_after_a_rejected_sha256) {
  const test_support::TempDir temp;
  const std::string &dir = temp.path();
  {
    AssetStore store(dir);
    std::vector<std::uint8_t> data(150000);
    std::mt19937 rng(8);
    for (auto &b : data) {
      b = static_cast<std::uint8_t>(rng());
    }
    Json begun = asset_begin(store, {{"name", "r.bin"}, {"size", data.size()}});
    std::string id = begun["asset_id"];
    asset_chunk(store, {{"asset_id", id}, {"offset", 0}}, data.data(), data.size());
    const std::string good = to_hex(sha256(data.data(), data.size()));
    bool threw = false;
    try {
      asset_commit(store, {{"asset_id", id}, {"sha256", std::string(64, '0')}});
    } catch (const Error &e) {
      threw = e.code() == StatusCode::Interrupted;
    }
    CHECK(threw);
    Json ref = asset_commit(store, {{"asset_id", id}, {"sha256", good}});
    CHECK_EQ(ref["sha256"].get<std::string>(), good);
    MappedFile mapped = store.map(id);
    REQUIRE(mapped.size() == data.size());
    CHECK(std::equal(data.begin(), data.end(), mapped.data()));
  }
}

TEST(asset_store_budgets_and_bad_requests) {
  const test_support::TempDir temp;
  const std::string &dir = temp.path();
  {
    AssetStore store(dir);
    auto code_of = [](auto fn) {
      try {
        fn();
      } catch (const Error &e) {
        return std::string(status_name(e.code()));
      }
      return std::string("OK");
    };
    CHECK_EQ(code_of([&] { asset_begin(store, {{"size", kMaxAssetBytes + 1}}); }), std::string("OUT_OF_BUDGET"));
    CHECK_EQ(code_of([&] { asset_begin(store, {{"size", 10}, {"chunk_bytes", 1000}}); }),
             std::string("INVALID_ARGUMENT"));
    Json a = asset_begin(store, {{"size", 100000}, {"chunk_bytes", kMinChunkBytes}});
    std::vector<std::uint8_t> small(10);
    CHECK_EQ(
        code_of([&] { asset_chunk(store, {{"asset_id", a["asset_id"]}, {"offset", 0}}, small.data(), small.size()); }),
        std::string("INVALID_ARGUMENT"));
    CHECK_EQ(
        code_of([&] { asset_chunk(store, {{"asset_id", a["asset_id"]}, {"offset", 5}}, small.data(), small.size()); }),
        std::string("INVALID_ARGUMENT"));
    Json out;
    CHECK_EQ(code_of([&] { asset_read(store, {{"asset_id", a["asset_id"]}}, out); }), std::string("INVALID_ARGUMENT"));
    for (std::size_t i = 1; i < kMaxLiveAssets; ++i) {
      asset_begin(store, {{"size", 1}});
    }
    CHECK_EQ(code_of([&] { asset_begin(store, {{"size", 1}}); }), std::string("OUT_OF_BUDGET"));
  }
}

TEST(service_open_place_and_export_through_assets) {
  Env env;
  std::mt19937 rng(9);
  std::vector<std::uint8_t> png = make_png({700, 530, 8, 6}, rng);
  auto upload = [&](const std::vector<std::uint8_t> &bytes) -> std::string {
    Call b = env.call("asset.begin", {{"name", "in.png"}, {"size", bytes.size()}, {"chunk_bytes", kMinChunkBytes}});
    if (!b.ok()) {
      CHECK(false);
      return "";
    }
    std::string id = b.result()["asset_id"];
    for (std::size_t at = 0; at < bytes.size(); at += kMinChunkBytes) {
      std::vector<std::uint8_t> part(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                                     bytes.begin() +
                                         static_cast<std::ptrdiff_t>(std::min(bytes.size(), at + kMinChunkBytes)));
      Call c = env.call("asset.chunk",
                        {{"asset_id", id}, {"offset", at}, {"sha256", to_hex(sha256(part.data(), part.size()))}}, part);
      CHECK(c.ok());
    }
    Call done = env.call("asset.commit", {{"asset_id", id}});
    CHECK(done.ok());
    return id;
  };
  std::string id = upload(png);
  Call opened = env.call("document.open", {{"name", "big"}, {"asset_id", id}});
  REQUIRE(opened.ok());
  CHECK_EQ(opened.result()["width"].get<int>(), 700);
  std::string doc = opened.result()["document_id"];
  std::string layer = opened.result()["nodes"][0]["id"];
  int w = 0, h = 0;
  bool streamed = false;
  std::vector<std::uint8_t> expected = decode_all(png, true, w, h, streamed);
  CHECK(env.read_layer(doc, layer) == expected);

  std::vector<std::uint8_t> small = make_png({40, 30, 8, 2}, rng);
  std::string small_id = upload(small);
  Call placed = env.commit(doc, opened.result()["revision"].get<std::uint64_t>(),
                           Json::array({{{"op", "image.place"},
                                         {"target_id", ""},
                                         {"args", {{"asset_id", small_id}, {"x", 690}, {"y", -5}, {"index", 1}}}}}));
  REQUIRE(placed.ok());
  CHECK(placed.result()["affected"]["created"].size() == 1);

  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "png"}});
  REQUIRE(exported.ok());
  std::string out_id = exported.result()["asset_id"];
  std::size_t size = exported.result()["size"];
  std::vector<std::uint8_t> file;
  for (std::size_t at = 0; at < size; at += 300000) {
    Call r = env.call("asset.read", {{"asset_id", out_id}, {"offset", at}, {"length", 300000}});
    REQUIRE(r.ok());
    file.insert(file.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
  }
  CHECK_EQ(to_hex(sha256(file.data(), file.size())), exported.result()["sha256"].get<std::string>());
  std::vector<std::uint8_t> composite = env.read_composite(doc);
  CHECK(decode_all(file, false, w, h, streamed) == composite);

  Call jpeg = env.call("document.export", {{"document_id", doc}, {"format", "jpeg"}, {"quality", 80}});
  REQUIRE(jpeg.ok());
  CHECK_EQ(jpeg.result()["mime"].get<std::string>(), std::string("image/jpeg"));
  CHECK(env.call("asset.release", {{"asset_id", out_id}}).ok());
  CHECK_EQ(env.call("asset.read", {{"asset_id", out_id}}).code(), std::string("NOT_FOUND"));
  CHECK_EQ(env.call("document.open", {{"asset_id", "A999"}}).code(), std::string("NOT_FOUND"));
}

TEST(service_level_reads_box_filter_premultiplied) {
  Env env;
  const int w = 1000;
  const int h = 700;
  std::mt19937 rng(21);
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < px.size(); i += 4) {
    px[i] = static_cast<std::uint8_t>(rng());
    px[i + 1] = static_cast<std::uint8_t>(rng());
    px[i + 2] = static_cast<std::uint8_t>(rng());
    const unsigned r = rng() % 4;
    px[i + 3] = r == 0 ? 0 : r == 1 ? 255 : static_cast<std::uint8_t>(rng());
  }
  std::vector<std::uint8_t> png = to_vector(encode_png(px.data(), w, h, static_cast<std::size_t>(w) * 4, nullptr));
  Call opened = env.call("document.open_png", {{"name", "lv"}}, png);
  REQUIRE(opened.ok());
  std::string doc = opened.result()["document_id"];
  std::string layer = opened.result()["nodes"][0]["id"];
  std::vector<std::uint8_t> base = env.read_layer(doc, layer);
  REQUIRE(base == px);
  for (int level = 1; level <= 4; ++level) {
    const int n = 1 << level;
    const int lw = (w + n - 1) / n;
    const int lh = (h + n - 1) / n;
    Call r = env.call("layer.read", {{"document_id", doc},
                                     {"layer_id", layer},
                                     {"level", level},
                                     {"rect", {{"x", 0}, {"y", 0}, {"w", 4096}, {"h", 4096}}}});
    REQUIRE(r.ok());
    CHECK_EQ(r.result()["rect"]["w"].get<int>(), lw);
    CHECK_EQ(r.result()["rect"]["h"].get<int>(), lh);
    int bad = 0;
    for (int oy = 0; oy < lh; ++oy) {
      for (int ox = 0; ox < lw; ++ox) {
        std::uint64_t s[4] = {0, 0, 0, 0};
        std::uint64_t count = 0;
        for (int y = oy * n; y < std::min(h, oy * n + n); ++y) {
          for (int x = ox * n; x < std::min(w, ox * n + n); ++x) {
            const std::uint8_t *p = &px[(static_cast<std::size_t>(y) * w + x) * 4];
            s[0] += p[0] * p[3];
            s[1] += p[1] * p[3];
            s[2] += p[2] * p[3];
            s[3] += p[3];
            ++count;
          }
        }
        std::uint8_t e[4] = {0, 0, 0, 0};
        if (s[3]) {
          for (int c = 0; c < 3; ++c) {
            e[c] = static_cast<std::uint8_t>((2 * s[c] + s[3]) / (2 * s[3]));
          }
          e[3] = static_cast<std::uint8_t>((2 * s[3] + count) / (2 * count));
        }
        const std::uint8_t *g = r.binary.bytes() + (static_cast<std::size_t>(oy) * lw + ox) * 4;
        if (std::memcmp(g, e, 4) != 0) {
          ++bad;
        }
      }
    }
    CHECK_EQ(bad, 0);
  }
  Call masked =
      env.commit(doc, opened.result()["revision"].get<std::uint64_t>(),
                 Json::array({{{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "reveal_all"}}}}}));
  REQUIRE(masked.ok());
  Call m1 = env.call("mask.read", {{"document_id", doc}, {"layer_id", layer}, {"level", 3}});
  REQUIRE(m1.ok());
  CHECK_EQ(m1.result()["rect"]["w"].get<int>(), 125);
  CHECK_EQ(m1.result()["rect"]["h"].get<int>(), 88);
  CHECK(std::all_of(m1.binary.bytes(), m1.binary.bytes() + m1.binary.size, [](std::uint8_t v) { return v == 255; }));
  CHECK_EQ(env.call("layer.read", {{"document_id", doc}, {"layer_id", layer}, {"level", 5}}).code(),
           std::string("INVALID_ARGUMENT"));
}

TEST(service_composite_read_at_levels_matches_level_layers) {
  Env env;
  const int w = 900;
  const int h = 610;
  std::mt19937 rng(31);
  std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
  for (std::size_t i = 0; i < px.size(); ++i) {
    px[i] = i % 4 == 3 ? 255 : static_cast<std::uint8_t>(rng());
  }
  std::vector<std::uint8_t> png = to_vector(encode_png(px.data(), w, h, static_cast<std::size_t>(w) * 4, nullptr));
  Call opened = env.call("document.open_png", {{"name", "lv"}}, png);
  REQUIRE(opened.ok());
  std::string doc = opened.result()["document_id"];
  std::string layer = opened.result()["nodes"][0]["id"];
  auto read = [&](const std::string &method, int level, bool with_layer) {
    Json payload{{"document_id", doc}, {"level", level}};
    if (with_layer) {
      payload["layer_id"] = layer;
    }
    Call r = env.call(method, payload);
    return r.ok() ? std::vector<std::uint8_t>(r.binary.bytes(), r.binary.bytes() + r.binary.size)
                  : std::vector<std::uint8_t>{};
  };
  for (int level = 1; level <= 4; ++level) {
    CHECK(read("composite.read", level, false) == read("layer.read", level, true));
  }
  Json sel{{"mode", "replace"},
           {"shape", {{"kind", "ellipse"}, {"x", 100}, {"y", 80}, {"w", 600}, {"h", 400}}},
           {"antialias", true},
           {"feather", 0}};
  REQUIRE(env.commit(doc, 0,
                     {{{"op", "selection.set"}, {"args", sel}},
                      {{"op", "mask.add"}, {"target_id", layer}, {"args", {{"from", "selection"}}}}})
              .ok());
  for (int level = 1; level <= 4; ++level) {
    std::vector<std::uint8_t> comp = read("composite.read", level, false);
    std::vector<std::uint8_t> colour = read("layer.read", level, true);
    std::vector<std::uint8_t> mask = read("mask.read", level, true);
    REQUIRE(!comp.empty() && comp.size() == colour.size() && mask.size() * 4 == comp.size());
    int bad = 0;
    for (std::size_t i = 0; i < mask.size(); ++i) {
      const std::uint8_t *c = &comp[i * 4];
      if (c[3] != mask[i]) {
        ++bad;
      } else if (mask[i] > 0 && (c[0] != colour[i * 4] || c[1] != colour[i * 4 + 1] || c[2] != colour[i * 4 + 2])) {
        ++bad;
      }
    }
    CHECK_EQ(bad, 0);
  }
}

TEST(png_16_bit_round_trips_the_low_bytes) {
  const int w = 5;
  const int h = 3;
  std::vector<std::uint8_t> raw;
  auto value = [](int x, int y, int c) { return static_cast<std::uint16_t>(c == 3 ? 65535 : 1000 * (x + 1) + 300 * y + 17 * c); };
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 4; ++c) {
        raw.push_back(static_cast<std::uint8_t>(value(x, y, c) >> 8));
        raw.push_back(static_cast<std::uint8_t>(value(x, y, c) & 255));
      }
    }
  }
  uLongf packed_size = compressBound(static_cast<uLong>(raw.size()));
  std::vector<std::uint8_t> packed(packed_size);
  REQUIRE(compress2(packed.data(), &packed_size, raw.data(), static_cast<uLong>(raw.size()), 6) == Z_OK);
  packed.resize(packed_size);
  std::vector<std::uint8_t> png = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
  std::vector<std::uint8_t> ihdr;
  put32(ihdr, w);
  put32(ihdr, h);
  ihdr.insert(ihdr.end(), {16, 6, 0, 0, 0});
  chunk(png, "IHDR", ihdr);
  chunk(png, "IDAT", packed);
  chunk(png, "IEND", {});

  Env env;
  Call opened = env.call("document.open_png", {{"name", "deep"}}, png);
  REQUIRE(opened.ok());
  CHECK_EQ(opened.result()["bit_depth"].get<int>(), 16);
  const std::string doc = opened.result()["document_id"];
  auto v16 = [&](const std::string &id, int x, int y, int c) {
    const Layer &l = env.kernel.documents().get(id)->state.layers[0];
    return (l.raster.pixel(x, y)[c] << 8) | l.low.pixel(x, y)[c];
  };
  CHECK_EQ(v16(doc, 0, 0, 0), value(0, 0, 0));
  CHECK_EQ(v16(doc, 4, 2, 2), value(4, 2, 2));
  CHECK_EQ(v16(doc, 3, 1, 1), value(3, 1, 1));

  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "png"}});
  REQUIRE(exported.ok());
  CHECK_EQ(exported.result()["export_report"]["preserved"][0], std::string("16 bits per channel"));
  std::vector<std::uint8_t> out;
  for (std::uint64_t got = 0; got < exported.result()["size"].get<std::uint64_t>();) {
    Call r = env.call("asset.read", {{"asset_id", exported.result()["asset_id"]}, {"offset", got}, {"length", 1 << 20}});
    REQUIRE(r.ok());
    out.insert(out.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
    got += r.binary.size;
  }
  REQUIRE(out.size() > 26);
  CHECK_EQ(static_cast<int>(out[24]), 16);
  Call again = env.call("document.open_png", {{"name", "again"}}, out);
  REQUIRE(again.ok());
  const std::string doc2 = again.result()["document_id"];
  CHECK_EQ(v16(doc2, 0, 0, 0), value(0, 0, 0));
  CHECK_EQ(v16(doc2, 4, 2, 2), value(4, 2, 2));
  CHECK_EQ(v16(doc2, 2, 1, 3), 65535);

  Json tx{{"schema_version", "1.0"}, {"transaction_id", "tx-layer"}, {"document_id", doc2},
          {"expected_revision", again.result()["revision"]}, {"origin", "human"}, {"label", "test"},
          {"policy", {{"principal", "user"}, {"scopes", {"document:write"}}, {"approved", true}}},
          {"operations", Json::array({{{"op", "layer.create"}, {"args", {{"name", "Top"}, {"fill", {0, 0, 0, 255}}}}}})}};
  Call layered = env.call("edit.commit", {{"document_id", doc2}, {"transaction", tx}});
  REQUIRE(layered.ok());
  REQUIRE(env.kernel.documents().get(doc2)->state.layers.size() == 2);
  Json half_tx = tx;
  half_tx["transaction_id"] = "tx-half";
  half_tx["expected_revision"] = layered.result()["revision"];
  half_tx["operations"] = Json::array({{{"op", "layer.opacity.set"},
                                        {"target_id", env.kernel.documents().get(doc2)->state.layers[1].id},
                                        {"args", {{"opacity", 0.5}}}}});
  REQUIRE(env.call("edit.commit", {{"document_id", doc2}, {"transaction", half_tx}}).ok());
  Call mixed = env.call("document.export", {{"document_id", doc2}, {"format", "png"}});
  REQUIRE(mixed.ok());
  CHECK_EQ(mixed.result()["export_report"]["degraded"].size(), 0u);
  std::vector<std::uint8_t> half;
  for (std::uint64_t got = 0; got < mixed.result()["size"].get<std::uint64_t>();) {
    Call r = env.call("asset.read", {{"asset_id", mixed.result()["asset_id"]}, {"offset", got}, {"length", 1 << 20}});
    REQUIRE(r.ok());
    half.insert(half.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
    got += r.binary.size;
  }
  Call third = env.call("document.open_png", {{"name", "half"}}, half);
  REQUIRE(third.ok());
  const std::string doc3 = third.result()["document_id"];
  CHECK_EQ(env.kernel.documents().get(doc2)->state.layers[1].opacity, 0.5);
  for (int x = 0; x < w; ++x) {
    for (int c = 0; c < 3; ++c) {
      CHECK(std::abs(v16(doc3, x, 1, c) - value(x, 1, c) / 2) <= 2);
    }
  }
}

TEST(png_16_bit_composite_runs_adjustment_layers_in_16_bits) {
  Env env;
  Json snap = env.create(256, 2);
  const std::string doc = snap["document_id"];
  const std::string bg = snap["nodes"][0]["id"];
  std::uint64_t rev = 0;
  auto commit = [&](Json ops) {
    Call c = env.commit(doc, rev, std::move(ops));
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c.ok();
  };
  REQUIRE(commit({{{"op", "image.mode"}, {"target_id", ""}, {"args", {{"depth", 16}}}}}));
  REQUIRE(commit({{{"op", "gradient.apply"}, {"target_id", bg},
                   {"args", {{"kind", "linear"}, {"x0", 0}, {"y0", 0}, {"x1", 256}, {"y1", 0}, {"from", {0, 0, 0, 255}},
                             {"to", {16, 16, 16, 255}}, {"opacity", 1}}}}}));
  REQUIRE(commit({{{"op", "adjustment.create"}, {"args", {{"kind", "levels"}, {"in_white", 16}}}}}));
  Call exported = env.call("document.export", {{"document_id", doc}, {"format", "png"}});
  REQUIRE(exported.ok());
  std::vector<std::uint8_t> out;
  for (std::uint64_t got = 0; got < exported.result()["size"].get<std::uint64_t>();) {
    Call r = env.call("asset.read", {{"asset_id", exported.result()["asset_id"]}, {"offset", got}, {"length", 1 << 20}});
    REQUIRE(r.ok());
    out.insert(out.end(), r.binary.bytes(), r.binary.bytes() + r.binary.size);
    got += r.binary.size;
  }
  Call opened = env.call("document.open_png", {{"name", "adj"}}, out);
  REQUIRE(opened.ok());
  const Layer &l = env.kernel.documents().get(opened.result()["document_id"])->state.layers[0];
  std::set<int> seen;
  for (int x = 0; x < 256; ++x) {
    seen.insert((l.raster.pixel(x, 1)[0] << 8) | l.low.pixel(x, 1)[0]);
  }
  CHECK(seen.size() >= 200u);
}

TEST(durable_sync_flushes_files_and_their_directory) {
  test_support::TempDir dir("editor-durable");
  const std::string path = dir.path() + "/f.bin";
  UniqueFd fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
  REQUIRE(static_cast<bool>(fd));
  CHECK_EQ(::write(fd.get(), "abc", 3), static_cast<ssize_t>(3));
  CHECK(sync_file(fd.get()));
  CHECK(sync_file(fd.get(), Durability::Device));
  CHECK(sync_parent(path));
  CHECK(sync_parent(path, Durability::Device));
  CHECK(sync_directory(dir.path(), Durability::Device));
  CHECK(!sync_directory(dir.path() + "/missing"));
  CHECK(!sync_file(-1));
  CHECK(!sync_file(-1, Durability::Device));
  Journal journal(dir.path());
  CHECK(journal.commit_sync() == Durability::Os);
  journal.set_commit_sync(Durability::Device);
  journal.create("D1", "a.jlog", "{}");
  journal.append("D1", "a.jlog", "{}");
  journal.close_all();
}

TEST(asset_store_output_takes_positional_writes_and_hashes_the_file) {
  const test_support::TempDir temp;
  AssetStore store(temp.path());
  std::vector<std::uint8_t> data(3u << 20);
  std::mt19937 rng(11);
  for (auto &b : data) {
    b = static_cast<std::uint8_t>(rng());
  }
  OutputAsset out(store, "planes.raw", "application/octet-stream");
  const std::size_t third = data.size() / 3;
  out.write_at(2 * third, data.data() + 2 * third, data.size() - 2 * third);
  out.write_at(0, data.data(), third);
  out.write_at(third, data.data() + third, third);
  const AssetInfo info = out.close();
  CHECK_EQ(info.size, static_cast<std::uint64_t>(data.size()));
  CHECK_EQ(info.sha256, to_hex(sha256(data.data(), data.size())));
  MappedFile file = store.map(info.id);
  CHECK(file.size() == data.size() && std::memcmp(file.data(), data.data(), data.size()) == 0);
  OutputAsset ordered(store, "ordered.raw", "application/octet-stream");
  ordered.write_at(0, data.data(), third);
  ordered.write_at(third, data.data() + third, data.size() - third);
  ordered.write_at(data.size() + 7, data.data(), 0);
  const AssetInfo in_order = ordered.close();
  CHECK_EQ(in_order.size, static_cast<std::uint64_t>(data.size()));
  CHECK_EQ(in_order.sha256, info.sha256);
}
