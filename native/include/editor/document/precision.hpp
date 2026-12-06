#pragma once

#include "editor/base/json_types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

enum class Writes : std::uint8_t { Nothing, Pixels, Masks };

enum class Bits : std::uint8_t { None, U8, High8, U8x257, U16, F32, Copy, Vector };

enum class LowBytes : std::uint8_t { None, Moved, Computed, FromHigh, Rebuilt, Fresh, Dropped };

using PathMatch = bool (*)(const Json &args);

struct PrecisionPath {
  int depth = 16;
  const char *when = "";
  PathMatch match = nullptr;
  Bits input = Bits::None;
  Bits compute = Bits::None;
  Bits intermediate = Bits::None;
  Bits output = Bits::None;
  LowBytes low = LowBytes::None;
  const char *bound = "";
  const char *loss = "";
  const char *verified_by = "";
};

struct OpPrecision {
  const char *op = "";
  Writes writes = Writes::Nothing;
  std::vector<PrecisionPath> paths;
};

struct ChainStage {
  std::string name;
  Bits input = Bits::None;
  Bits output = Bits::None;
  std::string loss;
  bool source = false;
};

struct ChainCheck {
  int carried = 0;
  std::vector<std::string> narrowed;
};

struct ExportRoute {
  bool deep = false;
  std::string narrowed_by;
  ChainCheck check;
};

int bits_width(Bits bits);
ChainCheck check_chain(Bits source, const std::vector<ChainStage> &stages);
ChainStage path_stage(const char *op, const PrecisionPath &path);
void check_operations(const Json &operations, int depth);
ExportRoute route_export(int depth, int format_bits, bool scaled, bool matte, bool convert);

const std::vector<OpPrecision> &op_precision_table();
const OpPrecision *find_op_precision(const std::string &op);
const PrecisionPath *select_precision_path(const OpPrecision &decl, const Json &args, int depth);
const PrecisionPath *fallback_precision_path(const OpPrecision &decl);
bool low_from_high(LowBytes low);
const char *writes_name(Writes writes);
const char *bits_name(Bits bits);
const char *low_bytes_name(LowBytes low);
Json op_precision_json();

}
