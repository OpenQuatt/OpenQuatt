#include "OpenQuattLocalTelemetry.h"

#include <cerrno>
#include <cmath>

#include "esphome/components/network/util.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::openquatt_local_telemetry {

namespace lt = oq_local_telemetry;

static const char* const TAG = "openquatt.local_telemetry";
static const uint32_t SOCKET_RETRY_MS = 10000U;
static const uint8_t MAX_FRAMES_PER_LOOP = 4U;

void OpenQuattLocalTelemetry::set_unit(
    uint8_t idx, globals::GlobalsComponent<bool>* online, sensor::Sensor* working_mode, sensor::Sensor* ac_voltage,
    sensor::Sensor* ac_current, sensor::Sensor* comp_freq_demand, sensor::Sensor* comp_freq,
    sensor::Sensor* fan_speed_max, sensor::Sensor* fan_speed, sensor::Sensor* eev_steps,
    binary_sensor::BinarySensor* bottom_plate_heater, binary_sensor::BinarySensor* crankcase_heater,
    binary_sensor::BinarySensor* four_way_valve, binary_sensor::BinarySensor* pump_relay,
    binary_sensor::BinarySensor* defrost, sensor::Sensor* outside_temp, sensor::Sensor* evap_coil_temp,
    sensor::Sensor* gas_discharge_temp, sensor::Sensor* gas_return_temp, sensor::Sensor* evap_pressure,
    sensor::Sensor* cond_pressure, sensor::Sensor* condensing_temp, sensor::Sensor* evaporating_temp,
    sensor::Sensor* water_in_temp, sensor::Sensor* water_out_temp, sensor::Sensor* inner_coil_temp,
    sensor::Sensor* pump_power, sensor::Sensor* flow) {
  if (idx >= 2U) return;
  UnitRefs& u = this->units_[idx];
  u.configured = true;
  u.online = online;
  u.working_mode = working_mode;
  u.ac_voltage = ac_voltage;
  u.ac_current = ac_current;
  u.comp_freq_demand = comp_freq_demand;
  u.comp_freq = comp_freq;
  u.fan_speed_max = fan_speed_max;
  u.fan_speed = fan_speed;
  u.eev_steps = eev_steps;
  u.bottom_plate_heater = bottom_plate_heater;
  u.crankcase_heater = crankcase_heater;
  u.four_way_valve = four_way_valve;
  u.pump_relay = pump_relay;
  u.defrost = defrost;
  u.outside_temp = outside_temp;
  u.evap_coil_temp = evap_coil_temp;
  u.gas_discharge_temp = gas_discharge_temp;
  u.gas_return_temp = gas_return_temp;
  u.evap_pressure = evap_pressure;
  u.cond_pressure = cond_pressure;
  u.condensing_temp = condensing_temp;
  u.evaporating_temp = evaporating_temp;
  u.water_in_temp = water_in_temp;
  u.water_out_temp = water_out_temp;
  u.inner_coil_temp = inner_coil_temp;
  u.pump_power = pump_power;
  u.flow = flow;
}

void OpenQuattLocalTelemetry::open_socket_() {
  auto sock = socket::socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (sock == nullptr) {
    ESP_LOGW(TAG, "Could not create local telemetry UDP socket");
    return;
  }
  int enable = 1;
  sock->setsockopt(SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));
  sock->setsockopt(SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable));
  if (sock->setblocking(false) < 0) {
    ESP_LOGW(TAG, "Could not make local telemetry socket non-blocking: errno %d", errno);
    return;
  }
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = ESPHOME_INADDR_ANY;
  addr.sin_port = htons(this->port_);
  if (sock->bind(reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    ESP_LOGW(TAG, "Could not bind local telemetry UDP port %u: errno %d", this->port_, errno);
    return;
  }
  this->socket_ = std::move(sock);
  ESP_LOGI(TAG, "Local UDP telemetry active on port %u", this->port_);
}

void OpenQuattLocalTelemetry::close_socket_() {
  if (this->socket_ == nullptr) return;
  this->socket_->close();
  this->socket_.reset();
  ESP_LOGI(TAG, "Local UDP telemetry closed");
}

void OpenQuattLocalTelemetry::poll_rx_() {
  uint8_t buf[32];
  for (uint8_t i = 0; i < MAX_FRAMES_PER_LOOP; i++) {
    struct sockaddr_storage from{};
    socklen_t from_len = sizeof(from);
    const ssize_t len = this->socket_->recvfrom(buf, sizeof(buf), reinterpret_cast<struct sockaddr*>(&from), &from_len);
    if (len <= 0) return;
    lt::ExternalSupplyInput supply{};
    if (lt::decode_supply_frame(buf, static_cast<size_t>(len), supply)) {
      if (this->supply_valid_out_ != nullptr) {
        this->supply_valid_out_->publish_state(supply.valid && std::isfinite(supply.water_supply_temp_c));
      }
      if (supply.valid && std::isfinite(supply.water_supply_temp_c) && this->supply_temp_out_ != nullptr) {
        this->supply_temp_out_->publish_state(supply.water_supply_temp_c);
      }
      if (supply.room_valid) {
        if (std::isfinite(supply.room_temp_c) && this->room_temp_out_ != nullptr) {
          this->room_temp_out_->publish_state(supply.room_temp_c);
        }
        if (std::isfinite(supply.room_setpoint_c) && this->room_setpoint_out_ != nullptr) {
          this->room_setpoint_out_->publish_state(supply.room_setpoint_c);
        }
        if (this->heating_enable_out_ != nullptr) {
          this->heating_enable_out_->publish_state(supply.heating_enable);
        }
      }
      if (std::isfinite(supply.flow_lph) && supply.flow_lph >= 0.0f && this->flow_out_ != nullptr) {
        this->flow_out_->publish_state(supply.flow_lph * 20.0f);
      }
      if (std::isfinite(supply.flow_lph) && supply.flow_lph >= 0.0f && this->flow_out_ != nullptr) {
        this->flow_out_->publish_state(supply.flow_lph * 20.0f);
      }
    }
  }
}

void OpenQuattLocalTelemetry::send_unit_(uint8_t idx) {
  if (idx >= 2U || !this->units_[idx].configured || this->socket_ == nullptr || !network::is_connected()) return;
  const UnitRefs& u = this->units_[idx];
  const auto val = [](sensor::Sensor* s) -> float { return (s != nullptr && s->has_state()) ? s->state : NAN; };
  const auto u16 = [](sensor::Sensor* s) -> uint16_t {
    if (s == nullptr || !s->has_state() || !std::isfinite(s->state) || s->state < 0.0f) return 0U;
    return static_cast<uint16_t>(lroundf(s->state));
  };
  const auto bit = [](binary_sensor::BinarySensor* b) -> bool { return b != nullptr && b->has_state() && b->state; };

  lt::OduSnapshot snap{};
  snap.unit_index = idx;
  snap.online = u.online != nullptr && u.online->value();
  snap.working_mode = u16(u.working_mode);
  snap.ac_voltage_v = val(u.ac_voltage);
  snap.ac_current_a = val(u.ac_current);
  snap.compressor_freq_demand_hz = u16(u.comp_freq_demand);
  snap.compressor_freq_hz = u16(u.comp_freq);
  snap.fan_speed_max_rpm = u16(u.fan_speed_max);
  snap.fan_speed_rpm = u16(u.fan_speed);
  snap.eev_steps = u16(u.eev_steps);

  uint16_t flags = 0U;
  if (snap.fan_speed_rpm > 0U) {
    flags |= (snap.fan_speed_rpm >= 700U) ? lt::kFlagFanHigh : lt::kFlagFanLow;
  }
  if (bit(u.bottom_plate_heater)) flags |= lt::kFlagBottomPlateHeater;
  if (bit(u.crankcase_heater)) flags |= lt::kFlagCrankcaseHeater;
  if (bit(u.four_way_valve)) flags |= lt::kFlagFourWayValve;
  if (bit(u.pump_relay)) flags |= lt::kFlagPumpRelay;
  if (bit(u.defrost)) flags |= lt::kFlagDefrost;
  snap.status_flags = flags;

  snap.outside_temp_c = val(u.outside_temp);
  snap.evaporator_coil_temp_c = val(u.evap_coil_temp);
  snap.gas_discharge_temp_c = val(u.gas_discharge_temp);
  snap.gas_return_temp_c = val(u.gas_return_temp);
  snap.evaporator_pressure_bar = val(u.evap_pressure);
  snap.condenser_pressure_bar = val(u.cond_pressure);
  snap.condensing_temp_c = val(u.condensing_temp);
  snap.evaporating_temp_c = val(u.evaporating_temp);
  snap.water_in_temp_c = val(u.water_in_temp);
  snap.water_out_temp_c = val(u.water_out_temp);
  snap.inner_coil_temp_c = val(u.inner_coil_temp);
  snap.pump_power_w = val(u.pump_power);
  snap.flow_lph = val(u.flow);

  uint8_t frame[lt::kOduFrameLen];
  const size_t len = lt::encode_odu_frame(snap, frame, sizeof(frame));
  if (len == 0U) return;

  struct sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(this->port_);
  to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
  this->socket_->sendto(frame, len, 0, reinterpret_cast<struct sockaddr*>(&to), sizeof(to));
}

void OpenQuattLocalTelemetry::loop() {
  const uint32_t now = millis();
  const bool enabled = this->enable_switch_ != nullptr && this->enable_switch_->state;
  if (enabled && this->socket_ == nullptr &&
      (this->last_socket_retry_ms_ == 0U || static_cast<uint32_t>(now - this->last_socket_retry_ms_) >= SOCKET_RETRY_MS)) {
    this->last_socket_retry_ms_ = now == 0U ? 1U : now;
    this->open_socket_();
  } else if (!enabled && this->socket_ != nullptr) {
    this->close_socket_();
  }

  if (this->socket_ == nullptr) return;
  this->poll_rx_();

  if (static_cast<uint32_t>(now - this->last_tx_ms_) >= this->interval_ms_) {
    this->last_tx_ms_ = now;
    this->send_unit_(0U);
    if (this->units_[1].online != this->units_[0].online) this->send_unit_(1U);
  }
}

}  // namespace esphome::openquatt_local_telemetry

