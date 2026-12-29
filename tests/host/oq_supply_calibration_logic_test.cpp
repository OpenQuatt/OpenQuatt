#include <assert.h>
#include <limits.h>
#include <math.h>

#include "../../openquatt/includes/control/oq_supply_calibration_logic.h"

int main() {
  using namespace oq_supply_calibration;

  const auto pt1000 = source_identity("Local", true, "PT1000", true, "sensor.supply");
  const auto ds18b20 = source_identity("Local", true, "DS18B20", true, "sensor.supply");
  const auto non_q_local = source_identity("Local", false, "", false, "sensor.supply");
  const auto ha_a = source_identity("HA input", false, "", false, "sensor.supply-a");
  const auto ha_b = source_identity("HA input", false, "", false, "sensor.supply-b");

  assert(pt1000.ready && pt1000.code == SOURCE_LOCAL_PT1000);
  assert(ds18b20.ready && ds18b20.code == SOURCE_LOCAL_DS18B20);
  assert(non_q_local.ready && non_q_local.code == SOURCE_LOCAL_DS18B20);
  assert(pt1000.fingerprint != ds18b20.fingerprint);
  assert(ha_a.fingerprint != ha_b.fingerprint);
  assert(!source_identity("CIC", false, "", false, "sensor.supply").ready);

  constexpr float offset = -0.37f;
  const uint32_t checksum = record_checksum(SOURCE_HA_INPUT, ha_a.fingerprint, offset);
  assert(record_matches(SOURCE_HA_INPUT, ha_a.fingerprint, checksum, offset, ha_a));
  assert(!record_matches(SOURCE_HA_INPUT, ha_a.fingerprint, checksum, offset + 0.01f, ha_a));
  assert(!record_matches(SOURCE_HA_INPUT, ha_a.fingerprint, checksum ^ 1U, offset, ha_a));
  assert(!record_matches(-SOURCE_HA_INPUT, ha_a.fingerprint, checksum, offset, ha_a));
  assert(!record_matches(SOURCE_HA_INPUT, ha_a.fingerprint, checksum, 2.01f, ha_a));

  uint32_t ha_storage[kRecordStorageWords]{};
  uint32_t pt1000_storage[kRecordStorageWords]{};
  assert(!calibration_required(load_record(ha_storage), ha_a));
  assert(store_record(ha_storage, ha_a, offset));
  assert(record_matches(load_record(ha_storage), ha_a));
  assert(record_matches(load_record(ha_storage), ha_a));
  assert(!calibration_required(load_record(ha_storage), ha_a));

  assert(store_record(pt1000_storage, pt1000, 0.21f));
  assert(record_matches(load_record(pt1000_storage), pt1000));
  assert(record_matches(load_record(ha_storage), ha_a));
  assert(store_record(ha_storage, ha_a, -0.18f));
  assert(record_matches(load_record(ha_storage), ha_a));
  assert(record_matches(load_record(ha_storage), ha_a));
  assert(record_matches(load_record(pt1000_storage), pt1000));
  const CalibrationRecord valid_ha_record = load_record(ha_storage);
  assert(!store_record(ha_storage, ha_a, 2.01f));
  assert(record_matches(load_record(ha_storage), ha_a));
  assert(load_record(ha_storage).fingerprint == valid_ha_record.fingerprint &&
         load_record(ha_storage).checksum == valid_ha_record.checksum &&
         load_record(ha_storage).offset_c == valid_ha_record.offset_c);
  bool offset_changed = true;
  assert(restore_record(ha_storage, ha_a, -0.18f, offset_changed) && !offset_changed);
  assert(!restore_record(ha_storage, ha_a, 2.01f, offset_changed) && !offset_changed);
  assert(restore_record(ha_storage, ha_a, 0.0f, offset_changed) && offset_changed);
  assert(restore_record(ha_storage, ha_a, 0.0f, offset_changed) && !offset_changed);

  const CalibrationRecord interrupted_record{ha_a.fingerprint, 0U, -0.22f};
  assert(record_present(interrupted_record));
  assert(!record_matches(interrupted_record, ha_a));
  assert(calibration_required(interrupted_record, ha_a));

  CalibrationRecord corrupt_record{ha_a.fingerprint, checksum ^ 1U, offset};
  assert(record_present(corrupt_record));
  assert(!record_matches(corrupt_record, ha_a));
  assert(rounded_offset(0.126f) == 0.13f);
  assert(!signbit(rounded_offset(-0.004f)));
  assert(strcmp(source_label(INT32_MIN), "Unknown") == 0);
  return 0;
}
