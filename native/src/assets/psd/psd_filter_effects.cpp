#include "editor/assets/psd/psd_filter_effects.hpp"

#include "../codecs/compression_internal.hpp"

#include "editor/base/endian.hpp"
#include "editor/base/status.hpp"
#include "editor/base/text_encoding.hpp"

#include <algorithm>
#include <limits>

namespace editor {

namespace {

using Writer = ByteWriter<std::vector<std::uint8_t>>;

constexpr std::int64_t kMaxSide = 300000;
constexpr int kChannelSlots = 26;
constexpr int kAlphaSlot = 25;

std::size_t take_length(ByteReader &in) {
  const std::uint64_t len = in.u64();
  if (len > in.left()) {
    throw ParseError("filter effects entry runs past its block");
  }
  return static_cast<std::size_t>(len);
}

IRect read_rect(ByteReader &in) {
  const std::int32_t top = static_cast<std::int32_t>(in.u32());
  const std::int32_t left = static_cast<std::int32_t>(in.u32());
  const std::int32_t bottom = static_cast<std::int32_t>(in.u32());
  const std::int32_t right = static_cast<std::int32_t>(in.u32());
  if (bottom < top || right < left || std::int64_t{bottom} - top > kMaxSide || std::int64_t{right} - left > kMaxSide) {
    throw ParseError("filter effects rectangle is out of range");
  }
  return {left, top, right - left, bottom - top};
}

bool decode_plane(const std::uint8_t *data, std::size_t size, std::uint16_t compression, int w, int h,
                  std::vector<std::uint8_t> &out) {
  const std::size_t want = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  out.assign(want, 0);
  if (want == 0) {
    return true;
  }
  if (compression == 0) {
    if (size < want) {
      return false;
    }
    std::copy(data, data + want, out.begin());
    return true;
  }
  if (compression == 1) {
    const std::size_t counts = static_cast<std::size_t>(h) * 4;
    if (size < counts) {
      return false;
    }
    std::size_t pos = counts;
    for (int y = 0; y < h; ++y) {
      const std::size_t n = load_be32(data + static_cast<std::size_t>(y) * 4);
      if (n > size - pos ||
          !packbits_decode(data + pos, n, out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w),
                           static_cast<std::size_t>(w))) {
        return false;
      }
      pos += n;
    }
    return true;
  }
  if (compression == 2 || compression == 3) {
    if (!inflate_fits(size, want) || !inflate_exact(data, size, out.data(), want)) {
      return false;
    }
    if (compression == 3) {
      for (int y = 0; y < h; ++y) {
        std::uint8_t *row = out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
        for (int x = 1; x < w; ++x) {
          row[x] = static_cast<std::uint8_t>(row[x] + row[x - 1]);
        }
      }
    }
    return true;
  }
  return false;
}

void put_rect(Writer &out, int width, int height) {
  out.u32(0);
  out.u32(0);
  out.u32(static_cast<std::uint32_t>(height));
  out.u32(static_cast<std::uint32_t>(width));
}

void put_plane(Writer &out, const std::vector<std::uint8_t> &plane) {
  out.u64(plane.size() + 2);
  out.u16(0);
  out.bytes(plane.data(), plane.size());
}

}

std::vector<PsdFilterEffect> psd_filter_effects(const std::vector<std::uint8_t> &block, bool decode_masks) {
  std::vector<PsdFilterEffect> out;
  try {
    ByteReader in(block.data(), block.size());
    const std::uint32_t version = in.u32();
    if (version < 1 || version > 3) {
      return out;
    }
    while (in.left() > 8) {
      const std::size_t len = take_length(in);
      const std::size_t start = in.pos();
      PsdFilterEffect e;
      e.entry = start;
      e.entry_size = len;
      ByteReader entry(block.data() + start, len);
      const std::size_t n = entry.u8();
      e.id = mac_roman_to_utf8(entry.raw(n));
      while (!e.id.empty() && e.id.back() == '\0') {
        e.id.pop_back();
      }
      if (entry.u32() != 1) {
        throw ParseError("filter effects entry version is not 1");
      }
      const std::size_t body = take_length(entry);
      const std::size_t channels_end = entry.pos() + body;
      read_rect(entry);
      const std::uint32_t depth = entry.u32();
      const std::uint32_t max_channels = entry.u32();
      if (max_channels > 64) {
        throw ParseError("filter effects entry has too many channels");
      }
      for (std::uint32_t c = 0; c < max_channels + 2; ++c) {
        if (entry.u32() != 0) {
          entry.skip(take_length(entry));
        }
      }
      entry.seek(channels_end);
      if (entry.left() > 0 && entry.u8() != 0) {
        e.mask_rect = read_rect(entry);
        const std::size_t size = take_length(entry);
        if (size < 2) {
          throw ParseError("filter mask data is empty");
        }
        const std::uint16_t compression = entry.u16();
        e.has_mask = true;
        if (decode_masks && depth == 8 &&
            !decode_plane(entry.here(), size - 2, compression, e.mask_rect.w, e.mask_rect.h, e.mask)) {
          e.has_mask = false;
        }
        if (depth != 8) {
          e.has_mask = false;
        }
      }
      out.push_back(std::move(e));
      std::size_t next = start + len;
      next += (4 - len % 4) % 4;
      if (next > block.size()) {
        break;
      }
      in.seek(next);
    }
  } catch (const std::exception &e) {
    if (!parse_failure(e)) {
      throw;
    }
  }
  return out;
}

std::vector<std::uint8_t> psd_filter_effect_entry(const std::string &id, int width, int height,
                                                  const std::uint8_t *rgba, const std::uint8_t *mask) {
  const std::size_t area = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  std::vector<std::uint8_t> bytes;
  Writer out(bytes);
  const std::string pascal = utf8_to_mac_roman(id).substr(0, 255);
  out.u8(static_cast<std::uint8_t>(pascal.size()));
  out.raw(pascal);
  out.u32(1);
  const std::size_t length_at = bytes.size();
  out.u64(0);
  const std::size_t body_at = bytes.size();
  put_rect(out, width, height);
  out.u32(8);
  out.u32(kChannelSlots - 2);
  std::vector<std::uint8_t> plane(area);
  for (int slot = 0; slot < kChannelSlots; ++slot) {
    const int source = slot < 3 ? slot : slot == kAlphaSlot ? 3 : -1;
    if (source < 0) {
      out.u32(0);
      continue;
    }
    out.u32(1);
    for (std::size_t i = 0; i < area; ++i) {
      plane[i] = rgba[i * 4 + static_cast<std::size_t>(source)];
    }
    put_plane(out, plane);
  }
  store_be32(bytes.data() + length_at + 4, static_cast<std::uint32_t>(bytes.size() - body_at));
  if (mask) {
    out.u8(1);
    put_rect(out, width, height);
    put_plane(out, std::vector<std::uint8_t>(mask, mask + area));
  } else {
    out.u8(0);
  }
  return bytes;
}

std::vector<std::uint8_t> psd_filter_effects_block() {
  std::vector<std::uint8_t> bytes;
  Writer out(bytes);
  out.u32(3);
  return bytes;
}

void append_filter_effect(std::vector<std::uint8_t> &block, const std::uint8_t *entry, std::size_t size) {
  Writer out(block);
  out.u64(size);
  out.bytes(entry, size);
  out.zeros((4 - size % 4) % 4);
}

}
