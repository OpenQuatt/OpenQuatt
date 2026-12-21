#pragma once

#include <cstring>
#include <string_view>

#include "oq_flow_calibration_curve.h"

namespace oq_flow_calibration {

// This version applies only to exports. The local curve and its NVS format are unchanged.
constexpr std::string_view BACKUP_VERSION = "2-";
constexpr size_t BACKUP_DEVICE_ID_LENGTH = 32;
constexpr size_t BACKUP_HEX_WIDTH = 8;
constexpr size_t BACKUP_CURVE_LENGTH =
    BACKUP_VERSION.size() + BACKUP_DEVICE_ID_LENGTH + (1 + POINT_COUNT) * BACKUP_HEX_WIDTH;
constexpr size_t BACKUP_REQUEST_ID_LENGTH = 16;
using BackupDeviceId = std::array<char, BACKUP_DEVICE_ID_LENGTH>;
enum class BackupDecode { VALID, INVALID, DEVICE_MISMATCH };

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

inline std::array<char, BACKUP_CURVE_LENGTH + 1> encode_curve_backup(const Curve& curve,
                                                                     const BackupDeviceId& device_id) {
  if (!device_id.front()) return {'-'};
  std::array<char, BACKUP_CURVE_LENGTH + 1> encoded{};
  std::memcpy(encoded.data(), BACKUP_VERSION.data(), BACKUP_VERSION.size());
  std::memcpy(encoded.data() + BACKUP_VERSION.size(), device_id.data(), device_id.size());
  size_t offset = BACKUP_VERSION.size() + device_id.size();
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

inline BackupDecode decode_curve_backup(std::string_view encoded, const BackupDeviceId& device_id, Curve& curve) {
  if (encoded.size() != BACKUP_CURVE_LENGTH || encoded.substr(0, BACKUP_VERSION.size()) != BACKUP_VERSION)
    return BackupDecode::INVALID;
  encoded.remove_prefix(BACKUP_VERSION.size());
  if (!device_id.front() || encoded.substr(0, device_id.size()) != std::string_view(device_id.data(), device_id.size()))
    return BackupDecode::DEVICE_MISMATCH;
  encoded.remove_prefix(device_id.size());
  if (!read_backup_hex(encoded.substr(0, BACKUP_HEX_WIDTH), curve.context)) return BackupDecode::INVALID;
  for (auto& flow : curve.lph) {
    encoded.remove_prefix(BACKUP_HEX_WIDTH);
    uint32_t word;
    if (!read_backup_hex(encoded.substr(0, BACKUP_HEX_WIDTH), word)) return BackupDecode::INVALID;
    std::memcpy(&flow, &word, sizeof(flow));
  }
  return curve.valid() ? BackupDecode::VALID : BackupDecode::INVALID;
}

}  // namespace oq_flow_calibration
