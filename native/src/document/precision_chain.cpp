#include "editor/document/precision.hpp"

#include "editor/base/status.hpp"

#include <algorithm>

namespace editor {

int bits_width(Bits bits) {
  switch (bits) {
  case Bits::U8:
  case Bits::High8:
  case Bits::U8x257:
    return 8;
  case Bits::U16:
    return 16;
  case Bits::F32:
    return 24;
  case Bits::Vector:
    return 64;
  case Bits::Copy:
  case Bits::None:
    break;
  }
  return 0;
}

ChainCheck check_chain(Bits source, const std::vector<ChainStage> &stages) {
  ChainCheck out;
  out.carried = bits_width(source);
  for (std::size_t i = 0; i < stages.size(); ++i) {
    const ChainStage &s = stages[i];
    const int in = bits_width(s.input);
    const int written = bits_width(s.output);
    const int read = s.source || in == 0 ? out.carried : std::min(out.carried, in);
    const int kept = written == 0 ? read : std::min(read, written);
    const bool narrows = !s.source && kept < out.carried;
    if (narrows && s.loss.empty()) {
      fail(StatusCode::InternalError, "precision chain step " + std::to_string(i + 1) + " (" + s.name + ") narrows " +
                                          std::to_string(out.carried) + "-bit data to " + std::to_string(kept) +
                                          " bits without a declared loss");
    }
    if (narrows) {
      out.narrowed.push_back(s.loss);
    }
    out.carried = s.source ? (written == 0 ? out.carried : written) : kept;
  }
  return out;
}

ChainStage path_stage(const char *op, const PrecisionPath &path) {
  ChainStage s;
  s.name = std::string(op) + (path.when[0] != '\0' ? std::string(", ") + path.when : std::string());
  s.input = path.input;
  s.output = path.output;
  s.loss = path.loss;
  s.source = path.input == Bits::U8 || path.input == Bits::Vector || path.low == LowBytes::Fresh;
  if (path.low == LowBytes::Dropped && s.loss.empty()) {
    s.loss = "converted to 8 bits by the user";
  }
  return s;
}

void check_operations(const Json &operations, int depth) {
  if (depth != 16 || !operations.is_array()) {
    return;
  }
  for (const Json &op : operations) {
    if (!op.is_object() || !op.contains("op") || !op["op"].is_string()) {
      continue;
    }
    const OpPrecision *decl = find_op_precision(op["op"].get<std::string>());
    if (!decl || decl->writes != Writes::Pixels) {
      continue;
    }
    const Json none = Json::object();
    const Json &args = op.contains("args") && op["args"].is_object() ? op["args"] : none;
    if (const PrecisionPath *p = select_precision_path(*decl, args, 16)) {
      check_chain(Bits::U16, {path_stage(decl->op, *p)});
    }
  }
}

ExportRoute route_export(int depth, int format_bits, bool scaled, bool matte, bool convert) {
  std::vector<ChainStage> after;
  if (scaled) {
    after.push_back(ChainStage{"resize", Bits::U8, Bits::U8, "the export is resized", false});
  }
  if (matte) {
    after.push_back(ChainStage{"matte", Bits::U8, Bits::U8, "the export is flattened onto a matte", false});
  }
  if (convert) {
    after.push_back(ChainStage{"convert to sRGB", Bits::U8, Bits::U8, "the export is converted to sRGB", false});
  }
  after.push_back(ChainStage{"encode", format_bits >= 16 ? Bits::U16 : Bits::U8, Bits::None, "the format holds 8", false});
  ExportRoute route;
  const Bits source = depth == 16 ? Bits::U16 : Bits::U8;
  const auto eight_only = std::find_if(after.begin(), after.end(), [](const ChainStage &s) { return bits_width(s.input) < 16; });
  route.deep = depth == 16 && eight_only == after.end();
  ChainStage composite{"composite", source, route.deep ? Bits::U16 : Bits::U8, "", false};
  if (depth == 16 && !route.deep) {
    route.narrowed_by = eight_only->loss;
    composite.loss = route.narrowed_by;
  }
  std::vector<ChainStage> chain{composite};
  chain.insert(chain.end(), after.begin(), after.end());
  route.check = check_chain(source, chain);
  return route;
}

}
