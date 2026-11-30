#include <assert.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "../../openquatt/includes/odu/oq_odu_compressor_levels.h"

namespace {

template <size_t N>
std::array<uint8_t, N * 2U> encode_words(const std::array<uint16_t, N>& words) {
  std::array<uint8_t, N * 2U> data{};
  for (size_t index = 0; index < words.size(); ++index) {
    data[index * 2U] = static_cast<uint8_t>(words[index] >> 8U);
    data[index * 2U + 1U] = static_cast<uint8_t>(words[index] & 0xFFU);
  }
  return data;
}

oq_odu::RuntimeFrequencySnapshot extended_v2_snapshot() {
  constexpr std::array<uint16_t, 22> base = {
      0, 20, 26, 30, 34, 36, 38, 40, 42, 44, 46, 0, 20, 26, 30, 36, 40, 45, 48, 52, 55, 60,
  };
  constexpr std::array<uint16_t, 20> extension = {
      65, 68, 72, 76, 82, 85, 90, 95, 102, 110, 48, 52, 54, 56, 58, 60, 64, 66, 68, 71,
  };
  const auto base_response = encode_words(base);
  const auto extension_response = encode_words(extension);
  auto snapshot = oq_odu::parse_base_frequency_table_response(base_response.data(), base_response.size(),
                                                              oq_odu::Variant::V2_NEW_MODEL);
  const auto result = oq_odu::apply_v2_extension_frequency_table_response(snapshot, extension_response.data(),
                                                                          extension_response.size());
  assert(result.heating_valid && result.cooling_valid);
  return snapshot;
}

oq_odu::RuntimeFrequencySnapshot old_v2_snapshot() {
  constexpr std::array<uint16_t, 22> base = {
      0, 30, 36, 42, 46, 48, 52, 56, 61, 66, 71, 0, 20, 26, 30, 48, 55, 61, 72, 80, 85, 90,
  };
  const auto response = encode_words(base);
  return oq_odu::parse_base_frequency_table_response(response.data(), response.size(), oq_odu::Variant::V2_OLD_MODEL);
}

}  // namespace

int main() {
  const auto extended = extended_v2_snapshot();
  const auto old_v2 = old_v2_snapshot();
  const oq_odu::RuntimeFrequencySnapshot unknown{};

  using oq_odu::Variant;
  assert(oq_odu::known_odu_silent_level(Variant::V1, 0x0119U) == 7);
  assert(oq_odu::known_odu_silent_level(Variant::V1_5, 0x011EU) == 7);
  const int old_silent = oq_odu::known_odu_silent_level(old_v2.variant, 0x0122U);
  assert(old_silent == 7);
  assert(oq_odu::frequency_for_physical_level(old_v2.heating, old_silent) == 72);
  assert(oq_odu::frequency_for_physical_level(old_v2.cooling, old_silent) == 56);
  const int extended_silent = oq_odu::known_odu_silent_level(extended.variant, 0x0201U);
  assert(extended_silent == 14);
  assert(oq_odu::known_odu_silent_level(extended.variant, 0x0202U) == extended_silent);
  assert(oq_odu::frequency_for_physical_level(extended.heating, extended_silent) == 76);
  assert(oq_odu::frequency_for_physical_level(extended.cooling, extended_silent) == 56);
  assert(oq_odu::known_odu_silent_level(extended.variant, 0x0203U) == 0);
  assert(oq_odu::known_odu_silent_level(Variant::UNKNOWN, 0x011EU) == 0);

  assert(oq_odu::automatic_level_limit(true, extended, 2) == 20);
  for (int physical = 0; physical <= 20; ++physical) {
    const auto command = oq_odu::resolve_automatic_level(true, extended, 2, physical);
    assert(command.control_level == physical && command.physical_level == physical);
  }
  for (int physical : {21, 99, -1})
    assert(oq_odu::resolve_automatic_level(true, extended, 2, physical).physical_level == 0);
  // Detection and validated table length, rather than a generation setting,
  // determine available entries. A future verified V1 table needs no optimizer branch.
  auto future_v1 = extended;
  future_v1.variant = oq_odu::Variant::V1;
  for (int physical = 1; physical <= 20; ++physical) future_v1.heating.hz[physical] = 30 + physical * 3;
  assert(oq_odu::validate_frequency_table(future_v1.heating));
  assert(oq_odu::automatic_level_limit(false, future_v1, 2) == 20);
  assert(oq_odu::resolve_automatic_level(false, future_v1, 2, 20).physical_level == 20);
  assert(oq_odu::automatic_level_limit(true, extended, 1) == 10);

  // Only the extended V2-new heating table may use the 110 Hz ceiling. V1,
  // V1.5 and the legacy V2 table keep the 90 Hz automatic limit.
  auto legacy_variants_high = extended;
  for (size_t level = 1; level < legacy_variants_high.heating.level_count; ++level) {
    legacy_variants_high.heating.hz[level] = static_cast<uint8_t>(30U + level * 4U);
  }
  assert(oq_odu::validate_frequency_table(legacy_variants_high.heating));
  for (const auto variant : {oq_odu::Variant::V1, oq_odu::Variant::V1_5, oq_odu::Variant::V2_OLD_MODEL}) {
    legacy_variants_high.variant = variant;
    assert(oq_odu::automatic_level_limit(false, legacy_variants_high, 2) == 15);
    assert(oq_odu::resolve_automatic_level(false, legacy_variants_high, 2, 15).physical_level == 15);
    assert(oq_odu::resolve_automatic_level(false, legacy_variants_high, 2, 16).physical_level == 0);
  }

  // Known V2-old factory data and cooling retain their current physical outcomes.
  assert(oq_odu::resolve_automatic_level(true, old_v2, 2, 10).physical_level == 10);
  auto modified_old_v2 = old_v2;
  modified_old_v2.heating.hz = {0, 20, 26, 30, 36, 40, 48, 55, 61, 72, 80};
  assert(oq_odu::validate_frequency_table(modified_old_v2.heating));
  assert(oq_odu::resolve_automatic_level(true, modified_old_v2, 2, 4).physical_level == 4);
  assert(oq_odu::resolve_automatic_level(false, extended, 2, 10).physical_level == 10);
  assert(oq_odu::resolve_automatic_level(true, extended, 1, 10).physical_level == 10);
  assert(oq_odu::resolve_automatic_level(true, extended, 2, 99).physical_level == 0);
  assert(oq_odu::resolve_automatic_level(true, extended, 2, -1).physical_level == 0);
  auto above_extended_ceiling = extended;
  for (size_t level = 1; level < above_extended_ceiling.heating.level_count; ++level) {
    above_extended_ceiling.heating.hz[level] = 120U;
  }
  assert(oq_odu::validate_frequency_table(above_extended_ceiling.heating));
  const auto unmappable = oq_odu::resolve_automatic_level(true, above_extended_ceiling, 2, 10);
  assert(unmappable.control_level == 0);
  assert(unmappable.physical_level == 0);

  // Missing runtime data never invents an automatic heating command.
  auto invalid_new_v2 = unknown;
  invalid_new_v2.variant = oq_odu::Variant::V2_NEW_MODEL;
  assert(oq_odu::resolve_automatic_level(true, invalid_new_v2, 2, 10).physical_level == 0);
  assert(oq_odu::resolve_automatic_level(false, unknown, 2, 10).physical_level == 0);
  assert(oq_odu::resolve_automatic_level(false, unknown, 1, 10).physical_level == 10);

  assert(oq_odu::physical_level_limit(true, extended, 1) == 20);
  assert(oq_odu::physical_level_limit(true, extended, 2) == 20);
  assert(oq_odu::physical_level_limit(true, old_v2, 2) == 10);
  assert(oq_odu::physical_level_limit(false, extended, 2) == 20);
  assert(oq_odu::resolve_manual_level(true, extended, 2, 20).physical_level == 20);
  assert(oq_odu::resolve_manual_level(true, extended, 2, 20).control_level == 20);
  assert(oq_odu::resolve_manual_level(false, extended, 2, 20).physical_level == 20);
  assert(oq_odu::resolve_manual_level(true, unknown, 2, 20).physical_level == 10);

  assert(oq_odu::compressor_level_profile(extended) == oq_odu::CompressorLevelProfile::V2_EXTENDED);
  assert(oq_odu::compressor_level_profile(old_v2) == oq_odu::CompressorLevelProfile::V2_LEGACY);
  assert(!oq_odu::has_extended_compressor_levels(oq_odu::compressor_level_profile(old_v2), 1));
  assert(!oq_odu::has_extended_compressor_levels(oq_odu::compressor_level_profile(old_v2), 2));
  assert(oq_odu::compressor_level_profile(unknown) == oq_odu::CompressorLevelProfile::UNKNOWN);
  assert(oq_odu::compressor_level_profile(invalid_new_v2) == oq_odu::CompressorLevelProfile::UNKNOWN);
  auto invalid_old_v2 = unknown;
  invalid_old_v2.variant = oq_odu::Variant::V2_OLD_MODEL;
  assert(oq_odu::compressor_level_profile(invalid_old_v2) == oq_odu::CompressorLevelProfile::UNKNOWN);
  for (int mode = 1; mode <= 2; ++mode) {
    auto incomplete_old_v2 = old_v2;
    auto& table = mode == 1 ? incomplete_old_v2.cooling : incomplete_old_v2.heating;
    table.valid = false;
    assert(oq_odu::compressor_level_profile(incomplete_old_v2) == oq_odu::CompressorLevelProfile::UNKNOWN);
    table.valid = true;
    table.level_count = oq_odu::EXTENDED_FREQUENCY_LEVEL_COUNT;
    assert(oq_odu::compressor_level_profile(incomplete_old_v2) == oq_odu::CompressorLevelProfile::UNKNOWN);
  }
  for (const auto variant :
       {oq_odu::Variant::UNKNOWN, oq_odu::Variant::V1, oq_odu::Variant::V1_5, oq_odu::Variant::V2_NEW_MODEL}) {
    auto legacy_other_variant = old_v2;
    legacy_other_variant.variant = variant;
    assert(oq_odu::compressor_level_profile(legacy_other_variant) == oq_odu::CompressorLevelProfile::UNKNOWN);
  }
  auto heating_extended = extended;
  heating_extended.cooling.level_count = oq_odu::LEGACY_FREQUENCY_LEVEL_COUNT;
  assert(oq_odu::compressor_level_profile(heating_extended) == oq_odu::CompressorLevelProfile::V2_HEATING_EXTENDED);
  assert(oq_odu::has_extended_compressor_levels(oq_odu::compressor_level_profile(heating_extended), 2));
  assert(!oq_odu::has_extended_compressor_levels(oq_odu::compressor_level_profile(heating_extended), 1));
  auto cooling_extended = extended;
  cooling_extended.heating.level_count = oq_odu::LEGACY_FREQUENCY_LEVEL_COUNT;
  assert(oq_odu::compressor_level_profile(cooling_extended) == oq_odu::CompressorLevelProfile::V2_COOLING_EXTENDED);
  assert(oq_odu::has_extended_compressor_levels(oq_odu::compressor_level_profile(cooling_extended), 1));
  assert(!oq_odu::has_extended_compressor_levels(oq_odu::compressor_level_profile(cooling_extended), 2));
  assert(oq_odu::physical_level_limit(true, heating_extended, 2) == 20);
  assert(oq_odu::physical_level_limit(true, heating_extended, 1) == 10);
  assert(oq_odu::physical_level_limit(true, cooling_extended, 1) == 20);
  assert(oq_odu::physical_level_limit(true, cooling_extended, 2) == 10);

  const auto retained = oq_odu::resolve_retained_level(true, false, 17, 10, 17, true, extended);
  assert(retained.control_level == 17);
  assert(retained.physical_level == 17);
  const auto retained_from_readback = oq_odu::resolve_retained_level(true, false, 17, 0, 0, true, extended);
  assert(retained_from_readback.control_level == 17);
  assert(retained_from_readback.physical_level == 17);
  const auto retained_after_runtime_floor = oq_odu::resolve_retained_level(true, false, 17, 1, 1, true, extended);
  assert(retained_after_runtime_floor.control_level == 17);
  assert(retained_after_runtime_floor.physical_level == 17);
  const auto retained_snapshot = oq_odu::update_retained_level_snapshot({}, true, false, 17, 10, 17, true, extended);
  const auto retained_snapshot_during_floor =
      oq_odu::update_retained_level_snapshot(retained_snapshot, true, false, 1, 1, 1, true, extended);
  assert(retained_snapshot_during_floor.control_level == 17);
  assert(retained_snapshot_during_floor.physical_level == 17);
  assert(oq_odu::retained_level_should_override_request(retained_snapshot, 0));
  assert(oq_odu::retained_level_should_override_request(retained_snapshot, 1));
  assert(oq_odu::retained_level_should_override_request(retained_snapshot, 10));
  assert(!oq_odu::retained_level_should_override_request(retained_snapshot, 17));
  assert(oq_odu::retained_level_should_override_request(retained_snapshot, 15, true));
  assert(!oq_odu::retained_level_should_override_request(retained_snapshot, 17, true));
  const auto cleared_retained_snapshot =
      oq_odu::update_retained_level_snapshot(retained_snapshot, false, false, 17, 10, 17, true, extended);
  assert(cleared_retained_snapshot.control_level == 0);
  assert(cleared_retained_snapshot.physical_level == 0);
  const auto cooling_retained_snapshot =
      oq_odu::update_retained_level_snapshot(retained_snapshot, true, true, 17, 10, 17, true, extended);
  assert(cooling_retained_snapshot.control_level == 0);
  assert(cooling_retained_snapshot.physical_level == 0);
  const auto fail_closed_retained_snapshot =
      oq_odu::update_retained_level_snapshot(retained_snapshot, true, false, 17, 10, 17, false, extended);
  assert(fail_closed_retained_snapshot.control_level == 17);
  assert(fail_closed_retained_snapshot.physical_level == 17);
  const auto retained_from_off_anchor_readback = oq_odu::resolve_retained_level(true, false, 11, 0, 0, true, extended);
  assert(retained_from_off_anchor_readback.control_level == 11);
  assert(retained_from_off_anchor_readback.physical_level == 11);
  const auto retained_from_f20_readback = oq_odu::resolve_retained_level(true, false, 20, 0, 0, true, extended);
  assert(retained_from_f20_readback.control_level == 20);
  assert(retained_from_f20_readback.physical_level == 20);
  const auto retained_fail_closed = oq_odu::resolve_retained_level(true, false, 17, 10, 17, false, extended);
  assert(retained_fail_closed.control_level == 17);
  assert(retained_fail_closed.physical_level == 17);
  const auto no_cooling_hold = oq_odu::resolve_retained_level(true, true, 17, 10, 17, true, extended);
  assert(no_cooling_hold.control_level == 0);
  assert(no_cooling_hold.physical_level == 0);

  return 0;
}
