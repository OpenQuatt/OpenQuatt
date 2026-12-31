#include <cassert>
#include <cmath>
#include <cstdio>

#include "openquatt/includes/telemetry/oq_local_telemetry_logic.h"

namespace {

using namespace oq_local_telemetry;

bool near(float a, float b, float eps = 0.02f) {
  return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

void test_odu_roundtrip() {
  OduSnapshot in{};
  in.unit_index = 1U;
  in.online = true;
  in.working_mode = 2U;
  in.ac_voltage_v = 231.4f;
  in.ac_current_a = 1.8f;
  in.compressor_freq_demand_hz = 42U;
  in.compressor_freq_hz = 40U;
  in.fan_speed_max_rpm = 850U;
  in.fan_speed_rpm = 720U;
  in.eev_steps = 210U;
  in.status_flags = kFlagFanHigh | kFlagFourWayValve | kFlagPumpRelay;
  in.outside_temp_c = -3.45f;
  in.evaporator_coil_temp_c = -6.12f;
  in.gas_discharge_temp_c = 58.30f;
  in.gas_return_temp_c = 2.15f;
  in.evaporator_pressure_bar = 4.2f;
  in.condenser_pressure_bar = 18.7f;
  in.condensing_temp_c = 36.40f;
  in.evaporating_temp_c = -7.80f;
  in.water_in_temp_c = 29.10f;
  in.water_out_temp_c = 33.65f;
  in.inner_coil_temp_c = 31.05f;
  in.pump_power_w = 22.4f;
  in.flow_lph = 540.0f;

  uint8_t buf[kOduFrameLen]{};
  assert(encode_odu_frame(in, buf, sizeof(buf)) == kOduFrameLen);
  assert(buf[0] == 'O' && buf[1] == 'Q' && buf[2] == 'T' && buf[3] == kVersion);

  OduSnapshot out{};
  assert(decode_odu_frame(buf, sizeof(buf), out));
  assert(out.unit_index == 1U);
  assert(out.online);
  assert(out.working_mode == 2U);
  assert(near(out.ac_voltage_v, 231.4f, 0.1f));
  assert(near(out.ac_current_a, 1.8f, 0.1f));
  assert(out.compressor_freq_demand_hz == 42U);
  assert(out.compressor_freq_hz == 40U);
  assert(out.fan_speed_max_rpm == 850U);
  assert(out.fan_speed_rpm == 720U);
  assert(out.eev_steps == 210U);
  assert(out.status_flags == (kFlagFanHigh | kFlagFourWayValve | kFlagPumpRelay));
  assert(near(out.outside_temp_c, -3.45f));
  assert(near(out.evaporator_coil_temp_c, -6.12f));
  assert(near(out.gas_discharge_temp_c, 58.30f));
  assert(near(out.gas_return_temp_c, 2.15f));
  assert(near(out.evaporator_pressure_bar, 4.2f, 0.1f));
  assert(near(out.condenser_pressure_bar, 18.7f, 0.1f));
  assert(near(out.condensing_temp_c, 36.40f));
  assert(near(out.evaporating_temp_c, -7.80f));
  assert(near(out.water_in_temp_c, 29.10f));
  assert(near(out.water_out_temp_c, 33.65f));
  assert(near(out.inner_coil_temp_c, 31.05f));
  assert(near(out.pump_power_w, 22.4f, 0.1f));
  assert(near(out.flow_lph, 540.0f, 0.1f));
}

void test_nan_and_supply_frame() {
  OduSnapshot empty{};
  uint8_t buf[kOduFrameLen]{};
  assert(encode_odu_frame(empty, buf, sizeof(buf)) == kOduFrameLen);
  OduSnapshot out{};
  assert(decode_odu_frame(buf, sizeof(buf), out));
  assert(!out.online);
  assert(std::isnan(out.ac_voltage_v));
  assert(std::isnan(out.outside_temp_c));
  assert(std::isnan(out.flow_lph));

  ExternalSupplyInput sup_in{true, 34.85f};
  uint8_t sbuf[kSupplyFrameLen]{};
  assert(encode_supply_frame(sup_in, sbuf, sizeof(sbuf)) == kSupplyFrameLen);
  ExternalSupplyInput sup_out{};
  assert(decode_supply_frame(sbuf, sizeof(sbuf), sup_out));
  assert(sup_out.valid);
  assert(near(sup_out.water_supply_temp_c, 34.85f));

  sbuf[0] = 'X';
  assert(!decode_supply_frame(sbuf, sizeof(sbuf), sup_out));
  assert(!decode_odu_frame(buf, kOduFrameLen - 1U, out));
}

}  // namespace

int main() {
  test_odu_roundtrip();
  test_nan_and_supply_frame();
  std::puts("oq_local_telemetry_logic_test: OK");
  return 0;
}