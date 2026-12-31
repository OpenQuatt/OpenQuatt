#pragma once

#include <cstdint>
#include <memory>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/globals/globals_component.h"
#include "esphome/components/number/number.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/socket/socket.h"
#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"
#include "includes/telemetry/oq_local_telemetry_logic.h"

namespace esphome::openquatt_local_telemetry {

class OpenQuattLocalTelemetry : public Component {
 public:
  void set_port(uint16_t port) { this->port_ = port; }
  void set_interval_ms(uint32_t interval_ms) { this->interval_ms_ = interval_ms; }
  void set_enable_switch(switch_::Switch* sw) { this->enable_switch_ = sw; }
  void set_supply_outputs(sensor::Sensor* temp_out, binary_sensor::BinarySensor* valid_out) {
    this->supply_temp_out_ = temp_out;
    this->supply_valid_out_ = valid_out;
  }
  void set_thermostat_outputs(number::Number* room_temp, number::Number* room_setpoint, switch_::Switch* heat_en) {
    this->room_temp_out_ = room_temp;
    this->room_setpoint_out_ = room_setpoint;
    this->heating_enable_out_ = heat_en;
  }
  void set_flow_output(sensor::Sensor* flow_out) { this->flow_out_ = flow_out; }
  void set_flow_output(sensor::Sensor* flow_out) { this->flow_out_ = flow_out; }

  void set_unit(uint8_t idx, globals::GlobalsComponent<bool>* online, sensor::Sensor* working_mode,
                sensor::Sensor* ac_voltage, sensor::Sensor* ac_current, sensor::Sensor* comp_freq_demand,
                sensor::Sensor* comp_freq, sensor::Sensor* fan_speed_max, sensor::Sensor* fan_speed,
                sensor::Sensor* eev_steps, binary_sensor::BinarySensor* bottom_plate_heater,
                binary_sensor::BinarySensor* crankcase_heater, binary_sensor::BinarySensor* four_way_valve,
                binary_sensor::BinarySensor* pump_relay, binary_sensor::BinarySensor* defrost,
                sensor::Sensor* outside_temp, sensor::Sensor* evap_coil_temp, sensor::Sensor* gas_discharge_temp,
                sensor::Sensor* gas_return_temp, sensor::Sensor* evap_pressure, sensor::Sensor* cond_pressure,
                sensor::Sensor* condensing_temp, sensor::Sensor* evaporating_temp, sensor::Sensor* water_in_temp,
                sensor::Sensor* water_out_temp, sensor::Sensor* inner_coil_temp, sensor::Sensor* pump_power,
                sensor::Sensor* flow);

  void loop() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 private:
  struct UnitRefs {
    bool configured{false};
    globals::GlobalsComponent<bool>* online{nullptr};
    sensor::Sensor* working_mode{nullptr};
    sensor::Sensor* ac_voltage{nullptr};
    sensor::Sensor* ac_current{nullptr};
    sensor::Sensor* comp_freq_demand{nullptr};
    sensor::Sensor* comp_freq{nullptr};
    sensor::Sensor* fan_speed_max{nullptr};
    sensor::Sensor* fan_speed{nullptr};
    sensor::Sensor* eev_steps{nullptr};
    binary_sensor::BinarySensor* bottom_plate_heater{nullptr};
    binary_sensor::BinarySensor* crankcase_heater{nullptr};
    binary_sensor::BinarySensor* four_way_valve{nullptr};
    binary_sensor::BinarySensor* pump_relay{nullptr};
    binary_sensor::BinarySensor* defrost{nullptr};
    sensor::Sensor* outside_temp{nullptr};
    sensor::Sensor* evap_coil_temp{nullptr};
    sensor::Sensor* gas_discharge_temp{nullptr};
    sensor::Sensor* gas_return_temp{nullptr};
    sensor::Sensor* evap_pressure{nullptr};
    sensor::Sensor* cond_pressure{nullptr};
    sensor::Sensor* condensing_temp{nullptr};
    sensor::Sensor* evaporating_temp{nullptr};
    sensor::Sensor* water_in_temp{nullptr};
    sensor::Sensor* water_out_temp{nullptr};
    sensor::Sensor* inner_coil_temp{nullptr};
    sensor::Sensor* pump_power{nullptr};
    sensor::Sensor* flow{nullptr};
  };

  void open_socket_();
  void close_socket_();
  void poll_rx_();
  void send_unit_(uint8_t idx);

  uint16_t port_{oq_local_telemetry::kDefaultPort};
  uint32_t interval_ms_{2000U};
  switch_::Switch* enable_switch_{nullptr};
  sensor::Sensor* supply_temp_out_{nullptr};
  binary_sensor::BinarySensor* supply_valid_out_{nullptr};
  number::Number* room_temp_out_{nullptr};
  number::Number* room_setpoint_out_{nullptr};
  switch_::Switch* heating_enable_out_{nullptr};
  sensor::Sensor* flow_out_{nullptr};
  sensor::Sensor* flow_out_{nullptr};
  UnitRefs units_[2]{};
  std::unique_ptr<socket::Socket> socket_{nullptr};
  uint32_t last_tx_ms_{0U};
  uint32_t last_socket_retry_ms_{0U};
};

}  // namespace esphome::openquatt_local_telemetry
