#pragma once

#include <math.h>

#include "oq_compressor_frequency_policy.h"
#include "oq_thermal_request_logic.h"

namespace oq_frequency_runtime {

struct Context {
  bool configured_v2{false};
  oq_odu::RuntimeFrequencySnapshot hp1_snapshot{};
  oq_odu::RuntimeFrequencySnapshot hp2_snapshot{};
  int cap_hz{-1};
  oq_frequency_policy::FrequencyRange hp1_excluded{};
  oq_frequency_policy::FrequencyRange hp2_excluded{};
  oq_odu::Variant hp1_variant{oq_odu::Variant::UNKNOWN};
  oq_odu::Variant hp2_variant{oq_odu::Variant::UNKNOWN};

  const oq_odu::RuntimeFrequencySnapshot& snapshot(bool is_hp1) const { return is_hp1 ? hp1_snapshot : hp2_snapshot; }

  const oq_frequency_policy::FrequencyRange& excluded_range(bool is_hp1) const {
    return is_hp1 ? hp1_excluded : hp2_excluded;
  }

  oq_odu::Variant performance_variant(bool is_hp1) const { return is_hp1 ? hp1_variant : hp2_variant; }

  int automatic_level_limit(bool is_hp1, int mode_code) const {
    return oq_odu::automatic_level_limit(configured_v2, snapshot(is_hp1), mode_code);
  }

  int automatic_frequency_hz(bool is_hp1, int mode_code, int level) const {
    return oq_frequency_policy::automatic_frequency_hz(configured_v2, snapshot(is_hp1), mode_code, level);
  }

  bool frequency_allowed(bool is_hp1, int mode_code, int level) const {
    return oq_frequency_policy::frequency_allowed(automatic_frequency_hz(is_hp1, mode_code, level), cap_hz,
                                                  excluded_range(is_hp1));
  }

  int pick_allowed_level(bool is_hp1, int mode_code, int requested_level, int min_level, int max_level) const {
    return oq_frequency_policy::pick_allowed_level(configured_v2, snapshot(is_hp1), mode_code, requested_level,
                                                   min_level, max_level, cap_hz, excluded_range(is_hp1));
  }

  int limit_heating_slew(bool is_hp1, int requested, int previous, uint32_t now_ms, uint32_t last_change_ms,
                         uint32_t up_hold_ms, uint32_t down_hold_ms) const {
    const int maximum = this->automatic_level_limit(is_hp1, 2);
    if (previous > 0 && !this->frequency_allowed(is_hp1, 2, previous)) {
      // Keep positive heat demand on an allowed stand, preferring a lower one.
      const int fallback_maximum = requested > 0 ? maximum : std::min(maximum, previous);
      return this->pick_allowed_level(is_hp1, 2, previous, 1, fallback_maximum);
    }
    // Slew one allowed entry at a time. Excluded intermediate entries must
    // neither strand a running HP nor bypass an upward/downward wait window.
    std::array<uint8_t, oq_odu::EXTENDED_PHYSICAL_LEVEL_MAX + 1> entries{};
    int count = 0, previous_rank = 0, requested_rank = 0;
    const int target = this->pick_allowed_level(is_hp1, 2, requested, 1, maximum);
    for (int physical = 1; physical <= maximum; ++physical) {
      if (!this->frequency_allowed(is_hp1, 2, physical)) continue;
      entries[++count] = static_cast<uint8_t>(physical);
      if (physical == previous) previous_rank = count;
      if (physical == target) requested_rank = count;
    }
    const int rank = oq_request::limit_level_slew(requested_rank, previous_rank, false, now_ms, last_change_ms,
                                                  up_hold_ms, down_hold_ms);
    return rank >= 0 && rank <= count ? entries[rank] : 0;
  }
};

// Correct a rejected downstep or hold from a stand above 90 Hz. The curve has
// already selected a lower target. Preserve guarded commands and prefer a
// correction that moves only one compressor.
template <typename CaptureModel>
inline std::array<int, 2> correct_heating_downshift(const Context& frequency, const std::array<int, 2>& previous,
                                                    const std::array<int, 2>& requested,
                                                    const std::array<int, 2>& slewed, const std::array<int, 2>& command,
                                                    CaptureModel capture_model) {
  auto target = command;
  std::array<bool, 2> high_downshift{};
  for (size_t hp = 0; hp < target.size(); ++hp) {
    if (requested[hp] > 0 && requested[hp] < command[hp] && command[hp] <= previous[hp] &&
        frequency.frequency_allowed(hp == 0, 2, requested[hp])) {
      target[hp] = requested[hp];
      high_downshift[hp] = frequency.automatic_frequency_hz(hp == 0, 2, previous[hp]) >
                           oq_odu::MAX_LEGACY_AUTOMATIC_HEATING_FREQUENCY_HZ;
    }
  }
  if (!high_downshift[0] && !high_downshift[1]) return command;

  const auto model = capture_model();
  const auto valid = [&](const std::array<int, 2>& pair) { return model.pair(pair[0], pair[1]).valid(); };
  if (valid(command)) return command;

  const std::array<size_t, 2> order =
      high_downshift[1] && !high_downshift[0] ? std::array<size_t, 2>{1, 0} : std::array<size_t, 2>{0, 1};
  std::array<bool, 2> can_defer{};
  for (size_t hp = 0; hp < can_defer.size(); ++hp) {
    // Only defer ordinary motion. A stop, minimum-runtime hold or change
    // away from a now disallowed frequency must still go through.
    can_defer[hp] = command[hp] > 0 && command[hp] == slewed[hp] && command[hp] != previous[hp] &&
                    (previous[hp] == 0 || frequency.frequency_allowed(hp == 0, 2, previous[hp]));
  }
  for (bool defer_peer : {true, false}) {
    for (size_t hp : order) {
      const size_t peer = 1 - hp;
      if (target[hp] == command[hp] || (!defer_peer && !can_defer[peer])) continue;
      auto pair = command;
      pair[hp] = target[hp];
      if (defer_peer && can_defer[peer]) pair[peer] = previous[peer];
      if (valid(pair)) return pair;
    }
  }
  if (target[0] != command[0] && target[1] != command[1] && valid(target)) return target;
  return command;
}

#if defined(OQ_TOPOLOGY_DUO)
template <typename Number>
inline int read_hz(const Number& number) {
  return number.has_state() && !isnan(number.state) ? static_cast<int>(lroundf(number.state)) : -1;
}

inline int active_cap_hz(bool silent) {
  return read_hz(silent ? id(oq_silent_max_frequency_hz) : id(oq_day_max_frequency_hz));
}

inline oq_frequency_policy::FrequencyRange effective_excluded_range(bool is_hp1, bool silent) {
#if OQ_TOPOLOGY_DUO
  if (!is_hp1) {
    const auto scope = id(hp2_excluded_frequency_scope).current_option();
    if (scope == "Off" || (scope == "Quiet hours" && !silent)) return {};
    return {read_hz(id(hp2_excluded_frequency_min_hz)), read_hz(id(hp2_excluded_frequency_max_hz))};
  }
#else
  if (!is_hp1) return {};
#endif
  const auto scope = id(hp1_excluded_frequency_scope).current_option();
  if (scope == "Off" || (scope == "Quiet hours" && !silent)) return {};
  return {read_hz(id(hp1_excluded_frequency_min_hz)), read_hz(id(hp1_excluded_frequency_max_hz))};
}

inline Context capture(bool silent) {
  const bool configured_v2 = id(hp_generation).has_state() && id(hp_generation).current_option() == "V2";
  const auto hp1_snapshot = oq_odu::decode_runtime_frequency_snapshot(id(hp1_runtime_frequency_snapshot_storage));
  const auto hp1_variant =
      oq_odu::confirmed_variant(id(hp1_odu_generation_detection_complete), id(hp1_generation_variant_code));
#if OQ_TOPOLOGY_DUO
  const auto hp2_snapshot = oq_odu::decode_runtime_frequency_snapshot(id(hp2_runtime_frequency_snapshot_storage));
  const auto hp2_variant =
      oq_odu::confirmed_variant(id(hp2_odu_generation_detection_complete), id(hp2_generation_variant_code));
#else
  const auto hp2_snapshot = hp1_snapshot;
  const auto hp2_variant = oq_odu::Variant::UNKNOWN;
#endif
  return {
      configured_v2,
      hp1_snapshot,
      hp2_snapshot,
      active_cap_hz(silent),
      effective_excluded_range(true, silent),
      effective_excluded_range(false, silent),
      hp1_variant,
      hp2_variant,
  };
}

inline Context capture() { return capture(id(oq_silent_active).state); }
#endif

}  // namespace oq_frequency_runtime
