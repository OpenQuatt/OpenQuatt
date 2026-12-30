#pragma once

#include "ble_registry.h"

namespace esphome::openquatt_ble {

// The model can arrive in a scan response, separate from the manufacturer
// data. Remember only identities, never a reading without a known model.
class SwitchBotDiscovery {
 public:
  void clear_models() {
    for (auto& entry : models_) entry = {};
  }

  bool decode(uint64_t mac, Protocol saved, const uint8_t* data, size_t length, Frame& out) {
    if (!valid_address(mac) || !data || length > 31) return false;
    const uint8_t* service = nullptr;
    const uint8_t* manufacturer = nullptr;
    size_t service_size = 0;
    for (size_t i = 0; i < length;) {
      const auto n = data[i++];
      if (n > length - i) return false;
      if (!n) {
        while (i < length)
          if (data[i++]) return false;
        break;
      }
      if (n >= 3) {
        const auto id = data[i + 1] | (data[i + 2] << 8);
        if (data[i] == 0x16 && (id == 0xFD3D || id == 0x0D00)) {
          if (service || n < 6) return false;
          service = data + i + 3;
          service_size = n - 3;
          if (service_size != 3 && service_size != 6) return false;
        } else if (data[i] == 0xFF && id == 0x0969) {
          if (manufacturer || n < 14) return false;
          manufacturer = data + i + 3;
          for (size_t j = 0; j < 6; ++j)
            if (manufacturer[j] != uint8_t(mac >> (8 * (5 - j)))) return false;
        }
      }
      i += n;
    }
    if (!service && !manufacturer) return false;
    auto model = saved;
    if (model == Protocol{}) {
      for (const auto& entry : models_)
        if (entry.mac == mac) model = entry.model;
    }
    if (service) {
      const auto reported = model_for(service[0]);
      if (!is_switchbot(reported) || (model != Protocol{} && reported != model)) return false;
      if (model == Protocol{}) {
        model = reported;
        for (auto& entry : models_) {
          if (entry.mac) continue;
          entry = {mac, model};
          break;
        }
      }
    }
    if (!is_switchbot(model)) return false;
    // Meter and Meter Plus also have a legacy service-data-only layout.
    const uint8_t* value = nullptr;
    if (manufacturer)
      value = manufacturer + 8;
    else if (service_size == 6 && (model == Protocol::SWITCHBOT_METER || model == Protocol::SWITCHBOT_PLUS))
      value = service + 3;
    if (!value) return false;
    const auto fraction = value[0] & 15;
    const float temp = ((value[1] & 127) + fraction * 0.1f) * ((value[1] & 128) ? 1 : -1);
    const auto humidity = value[2] & 127;
    // The outdoor sensor also covers 100% RH and temperatures down to -40 °C.
    const bool outdoor = model == Protocol::SWITCHBOT_OUTDOOR;
    if (fraction > 9 || temp < (outdoor ? -40 : -20) || temp > (outdoor ? 60 : 80) || humidity > (outdoor ? 100 : 99) ||
        (temp == 0 && humidity == 0))
      return false;
    out = {};
    out.protocol = model;
    out.temperature = temp;
    out.humidity = humidity;
    return true;
  }

  // One shared recovery window, even if several thermometers go silent.
  bool needs_scan(const BleConfig& config, const Measurement (&paired)[CAPACITY], uint32_t now) {
    bool missing = false;
    for (size_t i = 0; i < config.count; ++i) {
      if (is_switchbot(config.paired[i].protocol) &&
          (!paired[i].have_temperature || now - paired[i].temperature_ms >= RETRY_MS))
        missing = true;
    }
    if (waiting_ && now - since_ >= RETRY_MS) waiting_ = false;
    if (!config.enabled || !missing) return false;
    if (!waiting_) {
      waiting_ = true;
      since_ = now;
    }
    return now - since_ < WINDOW_MS;
  }

 private:
  static constexpr uint32_t RETRY_MS = 90000, WINDOW_MS = 15000;

  static Protocol model_for(uint8_t type) {
    // Device Type per SwitchBot BLE API. Bit 7 is not part of the type.
    switch (type & 0x7F) {
      case 'T':
      case 't':
        return Protocol::SWITCHBOT_METER;
      case 'i':
      case 'I':
        return Protocol::SWITCHBOT_PLUS;
      case 'w':
      case 'W':
        return Protocol::SWITCHBOT_OUTDOOR;
      case 0x34:
      case 0x14:
        return Protocol::SWITCHBOT_PRO;
      case 0x35:
      case 0x15:
        return Protocol::SWITCHBOT_PRO_CO2;
      default:
        return {};
    }
  }
  struct Identity {
    uint64_t mac{};
    Protocol model{};
  };
  Identity models_[CAPACITY]{};
  uint32_t since_{};
  bool waiting_{};
};

}  // namespace esphome::openquatt_ble
