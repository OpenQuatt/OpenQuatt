#pragma once

#include "../boiler/oq_boiler_logic.h"
#include "../incidents/oq_hp_incident_catalog.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <type_traits>

namespace oq_ha_debug {

inline constexpr size_t MAX_STATE_LENGTH = 220;
inline constexpr char DISABLED[] = "disabled";

constexpr unsigned hold_mask(const std::array<bool, 7>& active) {
  unsigned mask = 0;
  for (size_t index = 0; index < active.size(); ++index) {
    if (active[index]) mask |= 1U << index;
  }
  return mask;
}

constexpr std::string_view cooling_block_token(std::string_view reason) {
  if (reason == "Cooling disabled") return "disabled";
  if (reason == "OpenQuatt paused") return "paused";
  if (reason == "Cooling minimum unavailable") return "no_minimum";
  if (reason == "Safe supply floor unavailable") return "no_safe_floor";
  if (reason.find("Cooling enabled, waiting") == 0) return "room_satisfied";
  if (reason == "Flow unavailable") return "no_flow";
  if (reason == "Flow too low") return "low_flow";
  if (reason == "No dew point source") return "no_dew_point";
  if (reason == "Fallback outside temperature unavailable") return "no_outdoor";
  if (reason.find("Fallback blocked below") == 0) return "fallback_too_cold";
  if (reason == "Fallback minimum unavailable") return "no_fallback_min";
  if (reason.find("Fallback active") == 0) return "fallback_active";
  if (reason == "Ready") return "ready";
  return "?";
}

constexpr std::string_view cooling_guard_token(std::string_view guard) {
  if (guard == "Dew point (HA)") return "dew_ha";
  if (guard == "Dew point (API input)") return "dew_api";
  if (guard == "Dew point (MQTT)") return "dew_mqtt";
  if (guard == "Dew point") return "dew";
  if (guard == "User responsibility") return "user";
  if (guard == "Fallback blocked") return "fallback_blocked";
  if (guard == "Fallback") return "fallback";
  if (guard == "Blocked") return "blocked";
  return "?";
}

constexpr std::string_view hp_mode(float mode) {
  if (mode == 0) return "Standby";
  if (mode == 1) return "Cooling";
  if (mode == 2) return "Heating";
  if (mode == 4) return "Defrost";
  return "?";
}

constexpr std::string_view before_colon(std::string_view value) { return value.substr(0, value.find(':')); }

constexpr std::string_view boiler_block_token(int reason) {
  using namespace oq_boiler;
  switch (reason) {
    case BLOCK_NONE:
      return "none";
    case BLOCK_ASSIST_DISABLED:
      return "assist_off";
    case BLOCK_COMMAND_INVALID:
      return "command_invalid";
    case BLOCK_COMMAND_STALE:
      return "command_stale";
    case BLOCK_SUPPLY_UNAVAILABLE:
      return "no_supply";
    case BLOCK_WATER_TEMP_INHIBIT:
      return "water_inhibit";
    case BLOCK_WATER_TEMP_HARD_TRIP:
      return "water_hard_trip";
    case BLOCK_COMMISSIONING_WAITING:
      return "commissioning_wait";
    case BLOCK_NO_HEAT_REQUEST:
      return "no_heat_request";
    case BLOCK_MIN_ON_TIME:
      return "min_on_time";
    case BLOCK_MIN_OFF_TIME:
      return "min_off_time";
    case BLOCK_TRANSPORT_UNAVAILABLE:
      return "no_transport";
    case BLOCK_TARGET_INVALID:
      return "target_invalid";
    case BLOCK_TRANSPORT_SETTLING:
      return "transport_settling";
    case BLOCK_AWAITING_FRESH_COMMAND:
      return "await_fresh_command";
    case BLOCK_CONNECTION_MISMATCH:
      return "connection_mismatch";
    case BLOCK_FALLBACK_DISABLED:
      return "fallback_off";
    case BLOCK_FLOW_UNAVAILABLE:
      return "no_flow";
    case BLOCK_FLOW_INSUFFICIENT:
      return "low_flow";
    case BLOCK_HP_STOP_UNCONFIRMED:
      return "hp_stop_unconfirmed";
    case BLOCK_SOURCE_NOT_CONNECTED:
      return "source_absent";
    case BLOCK_BOILER_TOO_HOT_FOR_START:
      return "boiler_too_hot";
    case BLOCK_BOILER_TEMPERATURE_UNAVAILABLE:
      return "no_boiler_temp";
    case BLOCK_OPENTHERM_NOT_VERIFIED:
      return "ot_not_verified";
    case BLOCK_OPENTHERM_LINK_LOST:
      return "ot_link_lost";
    case BLOCK_TARGET_SATISFIED:
      return "target_satisfied";
    case BLOCK_TARGET_HOLD_OFF:
      return "target_hold_off";
    default:
      return "?";
  }
}

// One formatter on the loop stack, reused serially across all states. A
// malformed or oversized field produces an explicit error for the whole state.
class State {
 public:
  void reset() {
    this->size_ = 0;
    this->valid_ = true;
  }

  template <size_t Width>
  void field(const char* key, std::string_view value) {
    static_assert(Width > 0);
    this->prefix_(key);
    constexpr std::string_view allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.?/() ";
    if (value.empty() || value.size() > Width || value.find_first_not_of(allowed) != std::string_view::npos) {
      this->append_("?");
      return;
    }
    for (char c : value) {
      const char encoded = c == ' ' ? '_' : c;
      this->append_(std::string_view(&encoded, 1));
    }
  }

  template <size_t Width, typename Int, std::enable_if_t<std::is_integral_v<Int>, int> = 0>
  void field(const char* key, Int value) {
    this->prefix_(key);
    if constexpr (std::is_signed_v<Int>) {
      this->number_<Width>("%lld", static_cast<long long>(value));
    } else {
      this->number_<Width>("%llu", static_cast<unsigned long long>(value));
    }
  }

  template <size_t Width>
  void decimal(const char* key, float value, int precision = 0) {
    this->prefix_(key);
    this->decimal_value_<Width>(value, precision);
  }

  // Width 11: three 3-digit frequencies and two slashes.
  void hp_frequencies(float table, float demand, float measured) {
    this->prefix_("Hz");
    this->decimal_value_<3>(table, 0);
    this->append_("/");
    this->decimal_value_<3>(demand, 0);
    this->append_("/");
    this->decimal_value_<3>(measured, 0);
  }

  // Width 14: three 4-digit registers and two slashes. Preserve partial data.
  void hp_registers(const std::array<float, oq_incidents::kFaultRegisterCount>& registers) {
    this->prefix_("regs");
    this->hex_value_(registers[0]);
    this->append_("/");
    this->hex_value_(registers[1]);
    this->append_("/");
    this->hex_value_(registers[2]);
  }

  template <size_t Width>
  void hp_status(const std::array<float, oq_incidents::kFaultRegisterCount>& registers) {
    static_assert(Width >= 8);
    using namespace oq_incidents;
    this->prefix_("status");
    const size_t start = this->size_;
    std::array<std::uint16_t, kFaultRegisterCount> words{};
    bool has_bits = false;
    for (size_t index = 0; index < words.size(); ++index) {
      if (!valid_register_(registers[index])) {
        this->append_("?");
        return;
      }
      words[index] = static_cast<std::uint16_t>(registers[index]);
      has_bits |= words[index] != 0;
    }
    if (!has_bits) {
      this->append_("none");
      return;
    }

    // Reserve room for '+' if a later label cannot fit. The registers always
    // contain the full simultaneous status, including bits with no label.
    for (const auto severity : {IncidentSeverity::FAULT, IncidentSeverity::WARNING, IncidentSeverity::INFO}) {
      for (const auto& incident : kHpIncidentCatalog) {
        if (incident.severity != severity || !has_effect(incident.effects, IncidentEffect::DISPLAY)) continue;
        if ((words[incident.register_address - kFirstFaultRegister] & (1U << incident.bit)) == 0) continue;
        const std::string_view name = incident.key;
        const bool separator = this->size_ != start;
        if (this->size_ - start + separator + name.size() >= Width) {
          this->append_("+");
          return;
        }
        if (separator) this->append_(",");
        this->append_(name);
      }
    }
    if (this->size_ == start) this->append_("raw_only");
  }

  std::string_view view() const {
    return this->valid_ ? std::string_view(this->buffer_, this->size_) : std::string_view("error=overflow");
  }

 private:
  void prefix_(const char* key) {
    if (this->size_ != 0) this->append_(" ");
    this->append_(key);
    this->append_("=");
  }

  void append_(std::string_view value) {
    if (!this->valid_ || value.size() > MAX_STATE_LENGTH - this->size_) {
      this->valid_ = false;
      return;
    }
    std::memcpy(this->buffer_ + this->size_, value.data(), value.size());
    this->size_ += value.size();
  }

  static bool valid_register_(float value) { return std::isfinite(value) && value >= 0 && value <= UINT16_MAX; }

  void hex_value_(float value) {
    if (!valid_register_(value)) {
      this->append_("?");
      return;
    }
    this->number_<4>("%04X", static_cast<unsigned>(value));
  }

  template <size_t Width>
  void decimal_value_(float value, int precision) {
    if (!std::isfinite(value)) {
      this->append_("?");
      return;
    }
    this->number_<Width>("%.*f", precision, static_cast<double>(value));
  }

  template <size_t Width, typename... Args>
  void number_(const char* format, Args... args) {
    if (!this->valid_) return;
    const size_t remaining = sizeof(this->buffer_) - this->size_;
    static_assert(Width > 0);
    const int size = std::snprintf(this->buffer_ + this->size_, std::min(remaining, Width + 1), format, args...);
    if (size < 0 || static_cast<size_t>(size) > Width) {
      this->append_("?");
      return;
    }
    if (static_cast<size_t>(size) >= remaining) {
      this->valid_ = false;
      return;
    }
    this->size_ += static_cast<size_t>(size);
  }

  char buffer_[MAX_STATE_LENGTH + 1];
  size_t size_{0};
  bool valid_{true};
};

template <typename Output>
void publish_if_changed(Output* output, std::string_view value) {
  if (!output->has_state() || output->get_state() != value) output->publish_state(value.data(), value.size());
}

template <typename Entity>
float reading(const Entity* entity) {
  return entity->has_state() ? entity->state : NAN;
}

template <typename Entity>
float selected_index(const Entity* entity) {
  const auto index = entity->active_index();
  return index.has_value() ? static_cast<float>(*index) : NAN;
}

template <typename Entity>
std::string_view label(const Entity* entity) {
  return entity->has_state() ? std::string_view(entity->get_state()) : std::string_view("?");
}

template <typename Receipt>
float fresh(const Receipt& receipt, std::uint64_t now_ms, std::uint64_t max_age_ms) {
  return receipt.fresh(now_ms, max_age_ms) ? receipt.value : NAN;
}

}  // namespace oq_ha_debug
