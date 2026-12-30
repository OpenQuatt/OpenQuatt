#include <assert.h>
#include <math.h>

#include "openquatt/includes/control/oq_power_house_demand_logic.h"

namespace {
using namespace oq_power_house;

bool near(float actual, float expected) { return fabsf(actual - expected) < 0.01f; }

void test_presets_start_with_custom_ramp_times() {
  const ResponseProfileTimes presets[] = {{12.0f, 5.0f}, {8.0f, 3.0f}, {5.0f, 2.0f}};
  for (const auto& preset : presets) {
    const auto custom = custom_response_profile_times(preset.rise_time_min, preset.fall_time_min);
    assert(near(custom.rise_time_min, 8.0f) && near(custom.fall_time_min, 4.0f));
  }
}

void test_existing_custom_ramp_times_are_preserved() {
  const auto custom = custom_response_profile_times(9.0f, 6.0f);
  assert(near(custom.rise_time_min, 9.0f) && near(custom.fall_time_min, 6.0f));
}
}  // namespace

int main() {
  test_presets_start_with_custom_ramp_times();
  test_existing_custom_ramp_times_are_preserved();
}