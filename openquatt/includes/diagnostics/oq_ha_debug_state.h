#pragma once

#include "../incidents/oq_hp_incident_catalog.h"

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

inline std::string_view hp_status_token(const std::array<float, oq_incidents::kFaultRegisterCount>& values) {
  using namespace oq_incidents;
  std::array<std::uint16_t, kFaultRegisterCount> words{};
  bool has_bits = false;
  for (size_t index = 0; index < words.size(); ++index) {
    const float value = values[index];
    if (!std::isfinite(value) || value < 0 || value > UINT16_MAX) return "?";
    words[index] = static_cast<std::uint16_t>(value);
    has_bits |= words[index] != 0;
  }
  if (!has_bits) return "none";

  const IncidentDefinition* selected = nullptr;
  for (const IncidentDefinition& incident : kHpIncidentCatalog) {
    if (!has_effect(incident.effects, IncidentEffect::DISPLAY)) continue;
    const auto word = words[incident.register_address - kFirstFaultRegister];
    if ((word & (1U << incident.bit)) != 0 && (selected == nullptr || incident.severity > selected->severity)) {
      selected = &incident;
    }
  }
  return selected != nullptr ? selected->key : "raw_only";
}

// One formatter on the loop stack, reused serially across all states. A
// malformed or oversized field produces an explicit error for the whole state.
class State {
 public:
  void reset() {
    this->size_ = 0;
    this->valid_ = true;
  }

  void field(const char* key, std::string_view value, size_t max_length = 32) {
    this->prefix_(key);
    constexpr std::string_view allowed = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.?/ ";
    if (value.empty() || value.size() > max_length || value.find_first_not_of(allowed) != std::string_view::npos) {
      this->append_("?");
      return;
    }
    for (char c : value) {
      const char encoded = c == ' ' ? '_' : c;
      this->append_(std::string_view(&encoded, 1));
    }
  }

  template <typename Int, std::enable_if_t<std::is_integral_v<Int>, int> = 0>
  void field(const char* key, Int value) {
    this->prefix_(key);
    if constexpr (std::is_signed_v<Int>) {
      this->number_("%d", static_cast<int>(value));
    } else {
      this->number_("%u", static_cast<unsigned>(value));
    }
  }

  void decimal(const char* key, float value, int precision = 0) {
    this->prefix_(key);
    if (!std::isfinite(value) || std::abs(value) >= 1.0e9f) {
      this->append_("?");
      return;
    }
    this->number_("%.*f", precision, static_cast<double>(value));
  }

  void hex(const char* key, float value) {
    this->prefix_(key);
    if (!std::isfinite(value) || value < 0 || value > 65535) {
      this->append_("?");
      return;
    }
    this->number_("%04X", static_cast<unsigned>(value));
  }

  void hp_status(const std::array<float, oq_incidents::kFaultRegisterCount>& registers) {
    constexpr char key[] = "status";
    constexpr size_t max_status_length = 35;
    const auto status = hp_status_token(registers);
    const size_t prefix_size = sizeof(key) + (this->size_ == 0 ? 0 : 1);
    // A long label must not discard the measurements or the raw status registers.
    const bool fits =
        status.size() <= max_status_length && this->size_ + prefix_size + status.size() <= MAX_STATE_LENGTH;
    this->field(key, fits ? status : "see_raw", max_status_length);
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

  template <typename... Args>
  void number_(const char* format, Args... args) {
    if (!this->valid_) return;
    const size_t remaining = sizeof(this->buffer_) - this->size_;
    const int size = std::snprintf(this->buffer_ + this->size_, remaining, format, args...);
    if (size < 0 || static_cast<size_t>(size) >= remaining) {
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
