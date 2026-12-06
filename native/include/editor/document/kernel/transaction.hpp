#pragma once

#include "editor/document/document.hpp"
#include "editor/text/text_spec.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace editor {

class TextEngine;
class ThreadPool;

struct BinarySlice {
  const std::uint8_t *data = nullptr;
  std::size_t size = 0;
};

struct TxHeader {
  std::string transaction_id;
  std::string label;
  std::string origin;
  std::uint64_t expected_revision = 0;
};

struct TxOutcome {
  DocState state;
  PixelRects rects;
  PixelRects mask_rects;
  TouchedSet touched;
  std::vector<std::string> warnings;
  std::vector<PrecisionNote> precision;
};

constexpr int kMaxCanvas = 16384;

void check_canvas(std::int64_t width, std::int64_t height, const std::string &what = "canvas");

TxHeader parse_transaction(const Json &tx, const std::string &document_id);
void check_policy(const Json &tx, const TxHeader &header);
std::vector<BinarySlice> split_binaries(const Json &operations, const std::vector<std::uint8_t> &binary);
TxOutcome apply_operations(const Document &doc, const Json &operations, const std::vector<BinarySlice> &binaries,
                           std::uint64_t &next_layer_id, ThreadPool &pool, TextEngine &typeset,
                           int channel = -1);
int parse_tx_channel(const Json &tx);
TextSpec parse_text_spec(const Json &args);
const std::vector<std::string> &supported_ops();
const std::vector<const char *> *op_arg_keys(const std::string &op);
const std::vector<std::string> &incomplete_arg_ops();
bool is_binary_op(const std::string &name);
bool op_takes_binary(const Json &op);
std::size_t op_binary_slots(const Json &op);

}
