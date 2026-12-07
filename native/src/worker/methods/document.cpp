#include "editor/worker/methods.hpp"

#include "editor/base/name_table.hpp"
#include "editor/document/args/args.hpp"
#include "editor/document/kernel/transaction.hpp"
#include "editor/scheduler/interrupt.hpp"

#include <memory>

namespace editor {
namespace methods {

namespace {

constexpr NameEntry<bool> kRawByteOrders[] = {{"mac", false}, {"ibm", true}};

constexpr NameEntry<Rgba8> kBackgrounds[] = {{"white", {{255, 255, 255, 255}}}, {"transparent", {{0, 0, 0, 0}}}};

OpenOptions open_options(const Json &payload) {
  OpenOptions options;
  options.name = Parsed<std::string>::from([&] { return get_string_or(payload, "name", ""); });
  options.policy = Parsed<ProfilePolicy>::from(
      [&] { return get_enum_or(payload, "profile_policy", kProfilePolicies, ProfilePolicy::Keep, true); });
  options.raw = Parsed<std::optional<RawLayout>>::from([&]() -> std::optional<RawLayout> {
    if (!has_field(payload, "raw")) {
      return std::nullopt;
    }
    const Json &raw = payload["raw"];
    if (!raw.is_object()) {
      fail(StatusCode::InvalidArgument, "raw must be an object");
    }
    RawLayout l;
    l.width = static_cast<int>(get_int_in(raw, "width", 1, kRawMaxSide));
    l.height = static_cast<int>(get_int_in(raw, "height", 1, kRawMaxSide));
    l.channels = static_cast<int>(get_int_in(raw, "channels", 1, kRawMaxChannels));
    l.depth = static_cast<int>(has_field(raw, "depth") ? get_int_in(raw, "depth", 8, 16) : 8);
    if (l.depth != 8 && l.depth != 16) {
      fail(StatusCode::InvalidArgument, "raw.depth must be 8 or 16");
    }
    l.interleaved = get_bool_or(raw, "interleaved", true);
    l.little_endian = get_enum_or(raw, "byte_order", kRawByteOrders, false, true);
    l.header = static_cast<std::uint64_t>(has_field(raw, "header") ? get_int_in(raw, "header", 0, static_cast<std::int64_t>(kRawMaxHeader)) : 0);
    return l;
  });
  return options;
}

Json open_result(const StagedOpen &staged) {
  Json result = snapshot_json(*staged.doc);
  if (staged.import_report) {
    result["import_report"] = *staged.import_report;
  }
  result["profile_report"] = staged.profile_report;
  return result;
}

struct PendingOpen {
  StagedOpen staged;
  Json result;
};

JobWork open_job(Kernel &k, const Json &p, const InFrame &in, bool png) {
  auto pending = std::make_shared<PendingOpen>();
  pending->staged.request = k.request();
  const std::uint64_t number = k.prepare_open(pending->staged);
  return {[&k, &p, &in, pending, png, number](Interrupt *interrupt) {
            StagedOpen opened;
            {
              InterruptScope scope(interrupt);
              OpenOptions options = open_options(p);
              options.number = number;
              if (png) {
                opened = k.stage_open_png(in.binary, options);
              } else {
                opened = k.stage_open_asset(asset_lease(k.assets(), p), options);
              }
              pending->result = open_result(opened);
              Interrupt::check();
            }
            pending->staged.doc = std::move(opened.doc);
            pending->staged.import_report = std::move(opened.import_report);
            pending->staged.profile_report = std::move(opened.profile_report);
            pending->staged.kind = std::move(opened.kind);
            k.journal_open(pending->staged);
          },
          [&k, pending] {
            k.adopt(pending->staged);
            return Reply{std::move(pending->result), {}};
          }};
}

}

Reply document_create(Kernel &k, const Json &p, const InFrame &) {
  std::int64_t width = get_int(p, "width");
  std::int64_t height = get_int(p, "height");
  check_canvas(width, height);
  NewDocument spec;
  spec.width = static_cast<int>(width);
  spec.height = static_cast<int>(height);
  if (has_field(p, "background")) {
    const Json &bg = p["background"];
    if (bg.is_string()) {
      if (!find_name(kBackgrounds, bg.get<std::string>(), spec.background)) {
        fail(StatusCode::InvalidArgument, "background must be \"white\", \"transparent\" or [r,g,b,a]");
      }
    } else {
      spec.background = parse_color(bg, 4, "background");
    }
  }
  spec.number = k.documents().reserve_number();
  spec.name = get_string_or(p, "name", "Untitled-" + std::to_string(spec.number));
  spec.profile = get_string_or(p, "profile", "srgb");
  return {snapshot_json(k.create_document(spec)), {}};
}

Reply document_duplicate(Kernel &k, const Json &p, const InFrame &) {
  const Document &source = k.documents().find(get_string(p, "document_id"));
  const std::uint64_t number = k.documents().reserve_number();
  const std::string name = get_string_or(p, "name", source.name + " copy");
  return {snapshot_json(k.duplicate_document(source, number, name)), {}};
}

Reply document_snapshot(Kernel &k, const Json &p, const InFrame &) {
  return {snapshot_json(k.documents().find(get_string(p, "document_id"))), {}};
}

Reply document_close(Kernel &k, const Json &p, const InFrame &) {
  k.close_document(get_string(p, "document_id"));
  return {Json::object(), {}};
}

JobWork document_open_png(Kernel &k, const Json &p, const InFrame &in) { return open_job(k, p, in, true); }

JobWork document_open(Kernel &k, const Json &p, const InFrame &in) { return open_job(k, p, in, false); }

}
}
