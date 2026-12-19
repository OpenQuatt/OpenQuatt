#pragma once

#include <cstring>
#include <string_view>

#include "oq_flow_calibration_curve.h"

namespace oq_flow_calibration {

// Curve format 1 preserves the exact stored floats. The point order is fixed by Curve.
constexpr std::string_view BACKUP_VERSION = "1-";
constexpr size_t BACKUP_HEX_WIDTH = 8;
constexpr size_t BACKUP_CURVE_LENGTH = BACKUP_VERSION.size() + (1 + POINT_COUNT) * BACKUP_HEX_WIDTH;
constexpr size_t BACKUP_REQUEST_ID_LENGTH = 16;

inline bool read_backup_hex(std::string_view digits, uint32_t& word) {
  word = 0;
  for (const char digit : digits) {
    if (digit >= '0' && digit <= '9') {
      word = (word << 4) | static_cast<uint32_t>(digit - '0');
    } else if (digit >= 'a' && digit <= 'f') {
      word = (word << 4) | static_cast<uint32_t>(digit - 'a' + 10);
    } else {
      return false;
    }
  }
  return true;
}

inline std::array<char, BACKUP_CURVE_LENGTH + 1> encode_curve_backup(const Curve& curve) {
  std::array<char, BACKUP_CURVE_LENGTH + 1> encoded{};
  std::memcpy(encoded.data(), BACKUP_VERSION.data(), BACKUP_VERSION.size());
  size_t offset = BACKUP_VERSION.size();
  const auto append_hex = [&](uint32_t word) {
    constexpr char digits[] = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4) encoded[offset++] = digits[(word >> shift) & 15];
  };
  append_hex(curve.context);
  for (const auto& flow : curve.lph) {
    uint32_t word;
    static_assert(sizeof(flow) == sizeof(word));
    std::memcpy(&word, &flow, sizeof(word));
    append_hex(word);
  }
  return encoded;
}

inline bool decode_curve_backup(std::string_view encoded, Curve& curve) {
  if (encoded.size() != BACKUP_CURVE_LENGTH || encoded.substr(0, BACKUP_VERSION.size()) != BACKUP_VERSION) return false;
  encoded.remove_prefix(BACKUP_VERSION.size());
  if (!read_backup_hex(encoded.substr(0, BACKUP_HEX_WIDTH), curve.context)) return false;
  for (auto& flow : curve.lph) {
    encoded.remove_prefix(BACKUP_HEX_WIDTH);
    uint32_t word;
    if (!read_backup_hex(encoded.substr(0, BACKUP_HEX_WIDTH), word)) return false;
    std::memcpy(&flow, &word, sizeof(flow));
  }
  return curve.valid();
}

}  // namespace oq_flow_calibration
