#pragma once

#include <algorithm>
#include <cmath>

#include "oq_heat_intent_logic.h"

namespace oq_power_house_warmup_policy {

inline bool normal_heat_demand_eligible(const oq_heat_intent::Decision& decision, bool compressor_active) {
  return decision.fast_start || decision.room_recovery_active || (compressor_active && decision.room_condition);
}

inline bool zero_trigger_pending(bool warming, float trigger_c, int applied_total) {
  return warming && trigger_c == 0.0f && applied_total == 0;
}

inline bool recovery_floor_active(const oq_heat_intent::Decision& intent, float minimum_viable_w,
                                  float water_limit_factor) {
  return (intent.fast_start || intent.room_recovery_active) && std::isfinite(minimum_viable_w) &&
         water_limit_factor >= 0.999f;
}

struct RecoveryFloorInput {
  float requested_w;
  float house_requested_w;
  float next_last_w;
  float fast_floor_w;
  float warmup_request_w;
  float minimum_viable_w;
  bool active;
  bool compressor_off;
};

struct RecoveryFloorOutput {
  float requested_w;
  float house_requested_w;
  float next_last_w;
  float fast_floor_w;
  float warmup_request_w;
};

inline RecoveryFloorOutput apply_recovery_floor(const RecoveryFloorInput& input) {
  auto output = RecoveryFloorOutput{input.requested_w, input.house_requested_w, input.next_last_w, input.fast_floor_w,
                                    input.warmup_request_w};
  if (input.active) {
    output.requested_w = std::max(output.requested_w, input.minimum_viable_w);
    output.house_requested_w = std::max(output.house_requested_w, input.minimum_viable_w);
    output.next_last_w = std::max(output.next_last_w, output.house_requested_w);
    output.fast_floor_w = output.house_requested_w;
    if (std::isfinite(output.warmup_request_w)) output.warmup_request_w = output.requested_w;
  } else if (input.compressor_off) {
    output.fast_floor_w = 0.0f;
  }
  return output;
}

}  // namespace oq_power_house_warmup_policy
