#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

// OpenQuatt <-> Local Bridge / CiC-bridge binary UDP telemetry protocol ("OQT", version 1).
//
// Transport-agnostic frame encoding and decoding with zero ESPHome dependencies,
// matching the style of includes/control/oq_chill_link_logic.h so it can be
// verified directly by host unit tests.

namespace oq_local_telemetry {

constexpr uint8_t kVersion = 1U;
constexpr uint16_t kDefaultPort = 18531U;
constexpr size_t kHeaderLen = 6U;
constexpr size_t kOduFrameLen = 68U;
constexpr size_t kSupplyFrameLen = 14U;

enum class FrameType : uint8_t {
  ODU_TELEMETRY = 1U,
  EXTERNAL_SUPPLY = 2U,
};

enum StatusFlags : uint16_t {
  kFlagFanLow = 1U << 0,
  kFlagBottomPlateHeater = 1U << 2,
  kFlagCrankcaseHeater = 1U << 3,
  kFlagFanHigh = 1U << 5,
  kFlagFourWayValve = 1U << 6,
  kFlagPumpRelay = 1U << 11,
  kFlagDefrost = 1U << 12,
};

struct OduSnapshot {
  uint8_t unit_index{0U};  // 0 = HP1, 1 = HP2
  bool online{false};
  uint16_t working_mode{0U};
  float ac_voltage_v{NAN};
  float ac_current_a{NAN};
  uint16_t compressor_freq_demand_hz{0U};
  uint16_t compressor_freq_hz{0U};
  uint16_t fan_speed_max_rpm{0U};
  uint16_t fan_speed_rpm{0U};
  uint16_t eev_steps{0U};
  uint16_t status_flags{0U};
  float outside_temp_c{NAN};
  float evaporator_coil_temp_c{NAN};
  float gas_discharge_temp_c{NAN};
  float gas_return_temp_c{NAN};
  float evaporator_pressure_bar{NAN};
  float condenser_pressure_bar{NAN};
  float condensing_temp_c{NAN};
  float evaporating_temp_c{NAN};
  float water_in_temp_c{NAN};
  float water_out_temp_c{NAN};
  float inner_coil_temp_c{NAN};
  float pump_power_w{NAN};
  float flow_lph{NAN};
};

struct ExternalSupplyInput {
  bool valid{false};
  float water_supply_temp_c{NAN};
  bool room_valid{false};
  float room_temp_c{NAN};
  float room_setpoint_c{NAN};
  bool heating_enable{false};
  float flow_lph{NAN};
};

inline void write_u16_le(uint8_t* dst, uint16_t v) {
  dst[0] = static_cast<uint8_t>(v & 0xFFU);
  dst[1] = static_cast<uint8_t>((v >> 8U) & 0xFFU);
}

inline uint16_t read_u16_le(const uint8_t* src) {
  return static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8U);
}

inline void write_i16_le(uint8_t* dst, int16_t v) {
  write_u16_le(dst, static_cast<uint16_t>(v));
}

inline int16_t read_i16_le(const uint8_t* src) {
  return static_cast<int16_t>(read_u16_le(src));
}

inline int16_t encode_centi(float v) {
  if (!std::isfinite(v)) return INT16_MIN;
  const float scaled = std::lround(v * 100.0f);
  if (scaled <= static_cast<float>(INT16_MIN + 1)) return INT16_MIN + 1;
  if (scaled >= static_cast<float>(INT16_MAX)) return INT16_MAX;
  return static_cast<int16_t>(scaled);
}

inline float decode_centi(int16_t raw) {
  return raw == INT16_MIN ? NAN : static_cast<float>(raw) * 0.01f;
}

inline uint16_t encode_deci_u16(float v) {
  if (!std::isfinite(v) || v < 0.0f) return UINT16_MAX;
  const float scaled = std::lround(v * 10.0f);
  return scaled >= static_cast<float>(UINT16_MAX - 1) ? (UINT16_MAX - 1) : static_cast<uint16_t>(scaled);
}

inline float decode_deci_u16(uint16_t raw) {
  return raw == UINT16_MAX ? NAN : static_cast<float>(raw) * 0.1f;
}

inline size_t encode_odu_frame(const OduSnapshot& in, uint8_t* out, size_t cap) {
  if (out == nullptr || cap < kOduFrameLen) return 0U;
  std::memset(out, 0, kOduFrameLen);
  out[0] = 'O';
  out[1] = 'Q';
  out[2] = 'T';
  out[3] = kVersion;
  out[4] = static_cast<uint8_t>(FrameType::ODU_TELEMETRY);
  out[5] = in.unit_index;
  out[6] = in.online ? 1U : 0U;
  out[7] = 0U;
  write_u16_le(out + 8, in.working_mode);
  write_u16_le(out + 10, encode_deci_u16(in.ac_voltage_v));
  write_u16_le(out + 12, encode_deci_u16(in.ac_current_a));
  write_u16_le(out + 14, in.compressor_freq_demand_hz);
  write_u16_le(out + 16, in.compressor_freq_hz);
  write_u16_le(out + 18, in.fan_speed_max_rpm);
  write_u16_le(out + 20, in.fan_speed_rpm);
  write_u16_le(out + 22, in.eev_steps);
  write_u16_le(out + 24, in.status_flags);
  write_i16_le(out + 26, encode_centi(in.outside_temp_c));
  write_i16_le(out + 28, encode_centi(in.evaporator_coil_temp_c));
  write_i16_le(out + 30, encode_centi(in.gas_discharge_temp_c));
  write_i16_le(out + 32, encode_centi(in.gas_return_temp_c));
  write_u16_le(out + 34, encode_deci_u16(in.evaporator_pressure_bar));
  write_u16_le(out + 36, encode_deci_u16(in.condenser_pressure_bar));
  write_i16_le(out + 38, encode_centi(in.condensing_temp_c));
  write_i16_le(out + 40, encode_centi(in.evaporating_temp_c));
  write_i16_le(out + 42, encode_centi(in.water_in_temp_c));
  write_i16_le(out + 44, encode_centi(in.water_out_temp_c));
  write_i16_le(out + 46, encode_centi(in.inner_coil_temp_c));
  write_u16_le(out + 48, encode_deci_u16(in.pump_power_w));
  write_u16_le(out + 50, encode_deci_u16(in.flow_lph));
  return kOduFrameLen;
}

inline bool decode_odu_frame(const uint8_t* buf, size_t len, OduSnapshot& out) {
  if (buf == nullptr || len < kOduFrameLen) return false;
  if (buf[0] != 'O' || buf[1] != 'Q' || buf[2] != 'T' || buf[3] != kVersion) return false;
  if (buf[4] != static_cast<uint8_t>(FrameType::ODU_TELEMETRY)) return false;
  out.unit_index = buf[5];
  out.online = buf[6] != 0U;
  out.working_mode = read_u16_le(buf + 8);
  out.ac_voltage_v = decode_deci_u16(read_u16_le(buf + 10));
  out.ac_current_a = decode_deci_u16(read_u16_le(buf + 12));
  out.compressor_freq_demand_hz = read_u16_le(buf + 14);
  out.compressor_freq_hz = read_u16_le(buf + 16);
  out.fan_speed_max_rpm = read_u16_le(buf + 18);
  out.fan_speed_rpm = read_u16_le(buf + 20);
  out.eev_steps = read_u16_le(buf + 22);
  out.status_flags = read_u16_le(buf + 24);
  out.outside_temp_c = decode_centi(read_i16_le(buf + 26));
  out.evaporator_coil_temp_c = decode_centi(read_i16_le(buf + 28));
  out.gas_discharge_temp_c = decode_centi(read_i16_le(buf + 30));
  out.gas_return_temp_c = decode_centi(read_i16_le(buf + 32));
  out.evaporator_pressure_bar = decode_deci_u16(read_u16_le(buf + 34));
  out.condenser_pressure_bar = decode_deci_u16(read_u16_le(buf + 36));
  out.condensing_temp_c = decode_centi(read_i16_le(buf + 38));
  out.evaporating_temp_c = decode_centi(read_i16_le(buf + 40));
  out.water_in_temp_c = decode_centi(read_i16_le(buf + 42));
  out.water_out_temp_c = decode_centi(read_i16_le(buf + 44));
  out.inner_coil_temp_c = decode_centi(read_i16_le(buf + 46));
  out.pump_power_w = decode_deci_u16(read_u16_le(buf + 48));
  out.flow_lph = decode_deci_u16(read_u16_le(buf + 50));
  return true;
}

inline size_t encode_supply_frame(const ExternalSupplyInput& in, uint8_t* out, size_t cap) {
  if (out == nullptr || cap < kSupplyFrameLen) return 0U;
  std::memset(out, 0, kSupplyFrameLen);
  out[0] = 'O';
  out[1] = 'Q';
  out[2] = 'T';
  out[3] = kVersion;
  out[4] = static_cast<uint8_t>(FrameType::EXTERNAL_SUPPLY);
  out[5] = (in.valid ? 1U : 0U) | (in.room_valid ? 2U : 0U) | (in.heating_enable ? 4U : 0U);
  write_i16_le(out + 6, encode_centi(in.water_supply_temp_c));
  write_i16_le(out + 8, encode_centi(in.room_temp_c));
  write_i16_le(out + 10, encode_centi(in.room_setpoint_c));
  write_u16_le(out + 12, encode_deci_u16(in.flow_lph));
  return kSupplyFrameLen;
}

inline bool decode_supply_frame(const uint8_t* buf, size_t len, ExternalSupplyInput& out) {
  if (buf == nullptr || len < kSupplyFrameLen) return false;
  if (buf[0] != 'O' || buf[1] != 'Q' || buf[2] != 'T' || buf[3] != kVersion) return false;
  if (buf[4] != static_cast<uint8_t>(FrameType::EXTERNAL_SUPPLY)) return false;
  out.valid = (buf[5] & 1U) != 0U;
  out.room_valid = (buf[5] & 2U) != 0U;
  out.heating_enable = (buf[5] & 4U) != 0U;
  out.water_supply_temp_c = decode_centi(read_i16_le(buf + 6));
  out.room_temp_c = decode_centi(read_i16_le(buf + 8));
  out.room_setpoint_c = decode_centi(read_i16_le(buf + 10));
  out.flow_lph = decode_deci_u16(read_u16_le(buf + 12));
  return true;
}

}  // namespace oq_local_telemetry
