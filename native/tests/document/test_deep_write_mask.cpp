#include "harness.hpp"
#include "service_env.hpp"

#include "editor/assets/codecs/image_codec.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

using namespace editor;
using service_env::Call;
using service_env::Env;

namespace {

using Bytes = std::vector<std::uint8_t>;
using Samples = std::vector<std::uint16_t>;

constexpr int kSide = 512;

std::uint16_t source_sample(int x, int y, int c, bool alpha) {
  switch (c) {
  case 0:
    return static_cast<std::uint16_t>(0x4000 | ((x * 7 + y * 13) & 255));
  case 1:
    return 0x8073;
  case 2:
    return static_cast<std::uint16_t>(0xC000 | ((x * 3 + y * 5 + 0xB9) & 255));
  default:
    return alpha ? static_cast<std::uint16_t>(0x8000 | ((x + y * 3) & 255)) : 0xFFFF;
  }
}

Bytes pam16(bool alpha) {
  const std::string head = "P7\nWIDTH " + std::to_string(kSide) + "\nHEIGHT " + std::to_string(kSide) + "\nDEPTH " +
                           (alpha ? "4" : "3") + "\nMAXVAL 65535\nTUPLTYPE " + (alpha ? "RGB_ALPHA" : "RGB") +
                           "\nENDHDR\n";
  Bytes out(head.begin(), head.end());
  const int depth = alpha ? 4 : 3;
  for (int y = 0; y < kSide; ++y) {
    for (int x = 0; x < kSide; ++x) {
      for (int c = 0; c < depth; ++c) {
        const std::uint16_t v = source_sample(x, y, c, alpha);
        out.push_back(static_cast<std::uint8_t>(v >> 8));
        out.push_back(static_cast<std::uint8_t>(v & 255));
      }
    }
  }
  return out;
}

Samples samples_of(const Layer &l) {
  Samples out(static_cast<std::size_t>(l.raster.width()) * static_cast<std::size_t>(l.raster.height()) * 4);
  const bool deep = l.low.width() == l.raster.width() && l.low.height() == l.raster.height();
  for (int y = 0; y < l.raster.height(); ++y) {
    for (int x = 0; x < l.raster.width(); ++x) {
      const std::uint8_t *h = l.raster.pixel(x, y);
      const std::uint8_t *lo = deep ? l.low.pixel(x, y) : nullptr;
      for (int c = 0; c < 4; ++c) {
        const unsigned hi = h ? h[c] : 0u;
        const unsigned low = lo ? lo[c] : hi;
        out[(static_cast<std::size_t>(y) * static_cast<std::size_t>(l.raster.width()) + static_cast<std::size_t>(x)) * 4 +
            static_cast<std::size_t>(c)] = static_cast<std::uint16_t>((hi << 8) | low);
      }
    }
  }
  return out;
}

struct Doc {
  Env &env;
  std::string id;
  std::string layer;
  std::uint64_t rev = 0;

  Call commit(Json ops, const Json &extra = Json::object()) {
    Call c = env.commit(id, rev, std::move(ops), extra);
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }
  Call step(const char *method) {
    Call c = env.call(method, {{"document_id", id}, {"expected_revision", rev}});
    if (c.ok()) {
      rev = c.result()["revision"];
    }
    return c;
  }
  const Layer &top() const { return env.kernel.documents().get(id)->state.layers[0]; }
  Samples samples() const { return samples_of(top()); }
  Bytes selection() {
    Call c = env.call("selection.read",
                      {{"document_id", id}, {"rect", {{"x", 0}, {"y", 0}, {"w", kSide}, {"h", kSide}}}});
    Bytes out(static_cast<std::size_t>(kSide) * kSide, 0);
    if (c.ok() && c.result()["rect"]["w"].get<int>() == kSide) {
      std::copy(c.binary.bytes(), c.binary.bytes() + c.binary.size, out.begin());
    }
    return out;
  }
};

Doc open_deep(Env &env, bool alpha) {
  const std::string asset = env.upload(pam16(alpha));
  Call opened = env.call("document.open", {{"asset_id", asset}});
  Doc d{env, "", "", 0};
  if (!opened.ok()) {
    return d;
  }
  d.id = opened.result()["document_id"];
  d.layer = opened.result()["nodes"][0]["id"];
  d.rev = opened.result()["revision"];
  return d;
}

Json op(const char *name, const std::string &target, Json args) {
  return {{"op", name}, {"target_id", target}, {"args", std::move(args)}};
}

Json rect(int x, int y, int w, int h) { return {{"x", x}, {"y", y}, {"w", w}, {"h", h}}; }

struct Region {
  int x = 0;
  int y = 0;
  int w = kSide;
  int h = kSide;
  bool contains(int px, int py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

using Rule = std::function<int(int x, int y, int c, std::uint16_t before, std::uint8_t cover)>;

struct Tally {
  std::size_t outside_changed = 0;
  std::size_t inside_off = 0;
  std::size_t inside = 0;
  std::size_t outside = 0;
};

Tally compare(const Samples &before, const Samples &after, const Region &area, const Bytes &cover, const Rule &rule,
              const std::vector<int> &channels = {0, 1, 2, 3}) {
  Tally t;
  for (int y = 0; y < kSide; ++y) {
    for (int x = 0; x < kSide; ++x) {
      const std::size_t p = static_cast<std::size_t>(y) * kSide + static_cast<std::size_t>(x);
      const std::uint8_t k = area.contains(x, y) ? cover[p] : 0;
      for (int c = 0; c < 4; ++c) {
        const std::size_t i = p * 4 + static_cast<std::size_t>(c);
        const bool edited = k != 0 && std::find(channels.begin(), channels.end(), c) != channels.end();
        if (!edited) {
          ++t.outside;
          t.outside_changed += before[i] != after[i] ? 1 : 0;
          continue;
        }
        ++t.inside;
        const int want = rule(x, y, c, before[i], k);
        if (want >= 0 && std::abs(want - static_cast<int>(after[i])) > 1) {
          ++t.inside_off;
        }
      }
    }
  }
  return t;
}

Rule over_rule(const Samples &before, const std::array<int, 4> &color) {
  return [&before, color](int x, int y, int c, std::uint16_t, std::uint8_t k) {
    const std::size_t p = (static_cast<std::size_t>(y) * kSide + static_cast<std::size_t>(x)) * 4;
    const double as = color[3] / 255.0 * (k / 255.0);
    const double ab = before[p + 3] / 65535.0;
    const double ao = as + ab * (1.0 - as);
    if (c == 3) {
      return static_cast<int>(std::lround(ao * 65535.0));
    }
    const double cs = color[static_cast<std::size_t>(c)] / 255.0;
    const double cb = before[p + static_cast<std::size_t>(c)] / 65535.0;
    const double v = ao > 0.0 ? (cs * as + cb * ab * (1.0 - as)) / ao : 0.0;
    return static_cast<int>(std::lround(v * 65535.0));
  };
}

Bytes full_cover() { return Bytes(static_cast<std::size_t>(kSide) * kSide, 255); }

void check_history(Doc &d, const Samples &before, const Samples &after) {
  REQUIRE(d.step("edit.undo").ok());
  CHECK(d.samples() == before);
  REQUIRE(d.step("edit.redo").ok());
  CHECK(d.samples() == after);
}

struct FillCase {
  const char *name;
  Region area;
  std::array<int, 4> color;
  bool feather;
};

void run_fill_case(bool alpha, const FillCase &fc) {
  Env env;
  Doc d = open_deep(env, alpha);
  REQUIRE(!d.id.empty());
  REQUIRE(env.snapshot(d.id)["bit_depth"].get<int>() == 16);
  const Samples original = d.samples();
  Bytes cover = full_cover();
  Json args{{"color", {fc.color[0], fc.color[1], fc.color[2], fc.color[3]}}};
  if (fc.feather) {
    REQUIRE(d.commit({{{"op", "selection.set"},
                       {"args",
                        {{"mode", "replace"},
                         {"shape", {{"kind", "ellipse"}, {"x", fc.area.x}, {"y", fc.area.y}, {"w", fc.area.w}, {"h", fc.area.h}}},
                         {"antialias", true},
                         {"feather", 12}}}}})
                .ok());
    cover = d.selection();
    REQUIRE(std::count_if(cover.begin(), cover.end(), [](std::uint8_t v) { return v > 0 && v < 255; }) > 1000);
  } else {
    args["rect"] = rect(fc.area.x, fc.area.y, fc.area.w, fc.area.h);
  }
  const Samples before = d.samples();
  CHECK(before == original);
  REQUIRE(d.commit({op("fill.apply", d.layer, args)}).ok());
  const Samples after = d.samples();
  const Region area = fc.feather ? Region{} : fc.area;
  const Tally t = compare(before, after, area, cover, over_rule(before, fc.color));
  std::printf("    %s%s: %zu outside samples, %zu changed; %zu inside, %zu off the rule\n", fc.name,
              alpha ? " (semi-transparent layer)" : "", t.outside, t.outside_changed, t.inside, t.inside_off);
  CHECK_EQ(t.outside_changed, std::size_t{0});
  CHECK_EQ(t.inside_off, std::size_t{0});
  CHECK(t.inside > 0);
  check_history(d, before, after);
}

struct Stack {
  ThreadPool pool{4};
  Journal journal;
  AssetStore assets;
  Kernel kernel;
  Service service;
  int counter = 0;
  explicit Stack(const std::string &dir) : journal(dir), assets(dir), kernel(pool, journal, assets), service(kernel) {}
  Call call(const std::string &method, const Json &payload) {
    Json req{{"protocol_version", "1.0"},
             {"request_id", "q" + std::to_string(++counter)},
             {"method", method},
             {"payload", payload}};
    InFrame in;
    in.json = req.dump();
    in.received = std::chrono::steady_clock::now();
    OutFrame out = service.handle(in);
    Call c;
    c.response = Json::parse(out.json);
    c.binary = out.binary;
    return c;
  }
};

Samples decode_png16(const Bytes &png) {
  Samples out(static_cast<std::size_t>(kSide) * kSide * 4, 0);
  std::string error;
  Bytes hi(out.size());
  Bytes lo(out.size());
  const RowSink high = [&](int y, int rows, const std::uint8_t *px, std::size_t stride) {
    for (int r = 0; r < rows; ++r) {
      std::copy(px + static_cast<std::size_t>(r) * stride, px + static_cast<std::size_t>(r) * stride + kSide * 4,
                hi.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y + r) * kSide * 4));
    }
  };
  const RowSink low = [&](int y, int rows, const std::uint8_t *px, std::size_t stride) {
    for (int r = 0; r < rows; ++r) {
      std::copy(px + static_cast<std::size_t>(r) * stride, px + static_cast<std::size_t>(r) * stride + kSide * 4,
                lo.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y + r) * kSide * 4));
    }
  };
  if (!decode_image(png.data(), png.size(), high, error, nullptr, &low)) {
    return {};
  }
  for (std::size_t i = 0; i < out.size(); ++i) {
    out[i] = static_cast<std::uint16_t>((hi[i] << 8) | lo[i]);
  }
  return out;
}

}

TEST(deep_fill_changes_only_samples_inside_the_write_mask) {
  const FillCase cases[] = {
      {"one pixel inside a tile", {100, 100, 1, 1}, {200, 200, 200, 255}, false},
      {"2 x 2 across four tiles", {255, 255, 2, 2}, {200, 200, 200, 255}, false},
      {"same high bytes, other low bytes", {100, 100, 1, 1}, {0x40, 0x80, 0xC0, 255}, false},
      {"semi-transparent colour", {240, 240, 40, 40}, {200, 30, 90, 128}, false},
      {"feathered ellipse", {200, 180, 150, 120}, {10, 220, 60, 255}, true},
      {"feathered ellipse, semi-transparent colour", {200, 180, 150, 120}, {250, 10, 10, 77}, true},
  };
  for (bool alpha : {false, true}) {
    for (const FillCase &fc : cases) {
      run_fill_case(alpha, fc);
    }
  }
}

TEST(deep_clear_with_a_feathered_selection_scales_alpha_only_inside_it) {
  Env env;
  Doc d = open_deep(env, true);
  REQUIRE(!d.id.empty());
  REQUIRE(d.commit({{{"op", "selection.set"},
                     {"args",
                      {{"mode", "replace"},
                       {"shape", {{"kind", "ellipse"}, {"x", 230}, {"y", 230}, {"w", 60}, {"h", 70}}},
                       {"antialias", true},
                       {"feather", 8}}}}})
              .ok());
  const Bytes cover = d.selection();
  const Samples before = d.samples();
  REQUIRE(d.commit({op("pixels.clear", d.layer, Json::object())}).ok());
  const Samples after = d.samples();
  const Tally t = compare(before, after, Region{}, cover, [](int, int, int c, std::uint16_t was, std::uint8_t k) {
    return c == 3 ? static_cast<int>(std::lround(was / 65535.0 * (1.0 - k / 255.0) * 65535.0)) : static_cast<int>(was);
  });
  CHECK_EQ(t.outside_changed, std::size_t{0});
  CHECK_EQ(t.inside_off, std::size_t{0});
  CHECK(t.inside > 0);
  check_history(d, before, after);
}

TEST(deep_eight_bit_operators_keep_low_bytes_outside_their_write_mask) {
  Env env;
  Doc d = open_deep(env, false);
  REQUIRE(!d.id.empty());
  REQUIRE(d.commit({{{"op", "selection.set"},
                     {"args",
                      {{"mode", "replace"},
                       {"shape", {{"kind", "rect"}, {"x", 120}, {"y", 200}, {"w", 200}, {"h", 100}}},
                       {"antialias", false},
                       {"feather", 0}}}}})
              .ok());
  const Bytes cover = d.selection();
  const Samples before = d.samples();
  REQUIRE(d.commit({op("filter.apply", d.layer, {{"kind", "add_noise"}, {"amount", 0.2}, {"distribution", "uniform"},
                                                  {"monochromatic", false}, {"seed", 3}})})
              .ok());
  const Samples after = d.samples();
  const Tally t = compare(before, after, Region{}, cover, [](int, int, int, std::uint16_t, std::uint8_t) { return -1; });
  std::printf("    add noise in a rectangle: %zu outside samples, %zu changed\n", t.outside, t.outside_changed);
  CHECK_EQ(t.outside_changed, std::size_t{0});
  std::size_t eight_bit = 0;
  std::size_t kept = 0;
  for (std::size_t i = 0; i < after.size(); ++i) {
    if (after[i] != before[i]) {
      eight_bit += (after[i] >> 8) == (after[i] & 255) ? 1 : 0;
    } else if ((before[i] >> 8) != (before[i] & 255)) {
      ++kept;
    }
  }
  CHECK(eight_bit > 10000);
  CHECK(kept > 300000);
  check_history(d, before, after);

  const Samples noisy = d.samples();
  REQUIRE(d.commit({op("fill.apply", d.layer, {{"color", {0, 255, 0, 255}}, {"rect", rect(110, 190, 30, 30)}})},
                   {{"channel", "red"}})
              .ok());
  const Samples red = d.samples();
  const Tally rt = compare(noisy, red, Region{110, 190, 30, 30}, cover,
                           [](int, int, int c, std::uint16_t, std::uint8_t) { return c == 0 ? 0 : -1; }, {0});
  std::printf("    red-only fill: %zu outside samples, %zu changed; %zu inside, %zu off\n", rt.outside, rt.outside_changed,
              rt.inside, rt.inside_off);
  CHECK_EQ(rt.outside_changed, std::size_t{0});
  CHECK_EQ(rt.inside_off, std::size_t{0});
}

TEST(deep_fill_survives_recovery_and_exports_both_bytes) {
  Env env;
  Doc d = open_deep(env, false);
  REQUIRE(!d.id.empty());
  REQUIRE(d.commit({{{"op", "selection.set"},
                     {"args",
                      {{"mode", "replace"},
                       {"shape", {{"kind", "ellipse"}, {"x", 180}, {"y", 200}, {"w", 160}, {"h", 100}}},
                       {"antialias", true},
                       {"feather", 10}}}}})
              .ok());
  REQUIRE(d.commit({op("fill.apply", d.layer, {{"color", {30, 60, 90, 255}}})}).ok());
  REQUIRE(d.commit({op("fill.apply", d.layer, {{"color", {0x40, 0x80, 0xC0, 255}}, {"rect", rect(5, 5, 1, 1)}})}).ok());
  const Samples after = d.samples();

  Call exported = env.call("document.export", {{"document_id", d.id}, {"format", "png"}, {"convert_srgb", false}});
  REQUIRE(exported.ok());
  const Bytes png = env.download(exported.result());
  REQUIRE(png.size() > 33 && png[24] == 16);
  const Samples decoded = decode_png16(png);
  REQUIRE(!decoded.empty());
  std::size_t differ = 0;
  for (std::size_t i = 0; i < decoded.size(); ++i) {
    differ += decoded[i] != after[i] ? 1 : 0;
  }
  CHECK_EQ(differ, std::size_t{0});
  CHECK_EQ(exported.result()["export_report"]["preserved"][0], std::string("16 bits per channel"));
  const Json eight[] = {{{"scale", 0.5}}, {{"matte", {255, 255, 255}}}, {{"format", "jpeg"}}, {{"format", "tiff"}}};
  for (const Json &extra : eight) {
    Json payload{{"document_id", d.id}, {"format", "png"}, {"convert_srgb", false}};
    payload.update(extra);
    Call e = env.call("document.export", payload);
    REQUIRE(e.ok());
    const std::string line = e.result()["export_report"]["degraded"][0];
    CHECK(line.rfind("16 bits per channel saved as 8", 0) == 0);
  }

  Stack second(env.dir);
  Call rec = second.call("document.recover", {{"journal_id", d.id}});
  REQUIRE(rec.ok());
  const std::string recovered = rec.result()["document_id"];
  CHECK(samples_of(second.kernel.documents().get(recovered)->state.layers[0]) == after);
}

TEST(deep_layer_via_copy_and_cut_keep_both_bytes) {
  for (bool cut : {false, true}) {
    Env env;
    Doc d = open_deep(env, true);
    REQUIRE(!d.id.empty());
    REQUIRE(d.commit({{{"op", "selection.set"},
                       {"args",
                        {{"mode", "replace"},
                         {"shape", {{"kind", "ellipse"}, {"x", 150}, {"y", 220}, {"w", 220}, {"h", 90}}},
                         {"antialias", true},
                         {"feather", 6}}}}})
                .ok());
    const Bytes cover = d.selection();
    const Samples source = d.samples();
    REQUIRE(d.commit({op("layer.via_copy", d.layer, {{"cut", cut}})}).ok());
    const auto &layers = env.kernel.documents().get(d.id)->state.layers;
    REQUIRE(layers.size() == 2);
    const Samples copied = samples_of(layers[1]);
    const Samples left = samples_of(layers[0]);
    std::size_t copy_off = 0;
    std::size_t source_off = 0;
    for (std::size_t p = 0; p < cover.size(); ++p) {
      const double k = cover[p] / 255.0;
      const long alpha = std::lround(source[p * 4 + 3] * k);
      const bool empty = alpha == 0;
      for (int c = 0; c < 4; ++c) {
        const std::size_t i = p * 4 + static_cast<std::size_t>(c);
        const long want = empty ? 0 : c == 3 ? alpha : source[i];
        copy_off += std::abs(want - static_cast<long>(copied[i])) > (c == 3 ? 1 : 0) ? 1 : 0;
        const long kept = !cut || cover[p] == 0 ? source[i]
                          : c == 3              ? std::lround(source[i] * (1.0 - k))
                                                : source[i];
        source_off += std::abs(kept - static_cast<long>(left[i])) > (c == 3 ? 1 : 0) ? 1 : 0;
      }
    }
    std::printf("    layer via %s: %zu copied samples off, %zu source samples off\n", cut ? "cut" : "copy", copy_off,
                source_off);
    CHECK_EQ(copy_off, std::size_t{0});
    CHECK_EQ(source_off, std::size_t{0});
  }
}
