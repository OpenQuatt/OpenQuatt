#include <cassert>
#include <cmath>
#include <utility>
#include "../../components/openquatt_ble/ble_registry.cpp"

#include "../../components/openquatt_ble/switchbot.h"

using namespace esphome::openquatt_ble;

static void test_partial_dew_point_coverage() {
  const uint32_t start = UINT32_MAX - 25;
  BleConfig config{};
  config.enabled = true;
  config.count = 4;
  for (size_t i = 0; i < 3; ++i) config.paired[i].use_dew_point = true;
  Measurement paired[CAPACITY]{};
  assert(highest_dew_point(config, paired, start).required);
  assert(std::isnan(highest_dew_point(config, paired, start).value));

  paired[0].ingest({Protocol::BTHOME, 20.0f, 50.0f}, -60, start + 200);
  paired[1].ingest({Protocol::BTHOME, 24.0f, 50.0f}, -60, start);
  paired[2].ingest({Protocol::BTHOME, 22.0f, 50.0f}, -60, start + 100);
  paired[3].ingest({Protocol::BTHOME, 30.0f, 50.0f}, -60, start + 300);

  for (const uint32_t now : {start + 300, start + FRESH_MS}) {
    const auto full = highest_dew_point(config, paired, now);
    assert(full.required && full.value == paired[1].read(now).dew_point);
  }
  const auto two = highest_dew_point(config, paired, start + FRESH_MS + 1);
  assert(two.required && two.value == paired[2].read(start + FRESH_MS + 1).dew_point);
  const auto one = highest_dew_point(config, paired, start + FRESH_MS + 101);
  assert(one.required && one.value == paired[0].read(start + FRESH_MS + 101).dew_point);

  const uint32_t all_expired = start + FRESH_MS + 201;
  const auto none = highest_dew_point(config, paired, all_expired);
  assert(none.required && std::isnan(none.value));
  paired[1].ingest({Protocol::BTHOME, 23.0f, 50.0f}, -60, all_expired);
  assert(highest_dew_point(config, paired, all_expired).value == paired[1].read(all_expired).dew_point);
  config.enabled = false;
  const auto disabled = highest_dew_point(config, paired, all_expired);
  assert(disabled.required && std::isnan(disabled.value));
  config.count = 0;
  assert(!highest_dew_point(config, paired, all_expired).required);
}

static void test_discovery_lifecycle() {
  assert(!valid_address(0) && !valid_address(uint64_t{1} << 48) && valid_address(1));
  Measurement devices[CAPACITY]{};
  for (size_t i = 0; i < 3; ++i) {
    devices[i].mac = i + 1;
    devices[i].ingest({Protocol::BTHOME, 20.0f, 50.0f}, -63, i == 1 ? 0 : 20);
  }
  BleConfig config{};
  config.count = 1;
  config.paired[0].mac = 1;
  const auto left = retain_discoveries(devices, 3, config, FRESH_MS + 1);
  assert(left == 1 && devices[0].mac == 3 && devices[1].mac == 0 && devices[2].mac == 0);
  config.count = 0;
  assert(retain_discoveries(devices, left, config, FRESH_MS + 21) == 0);
}

static void test_radio_start_limit() {
  RadioStart start{};
  const uint32_t now = UINT32_MAX - 100;
  assert(!start.due(now));
  start.pending = true;
  assert(start.attempt(now, 32768));
  assert(!start.pending);
  start.pending = true;
  assert(!start.attempt(now + 29999, 65536));
  assert(start.pending);
  assert(!start.attempt(now + 30000, 32767));
  assert(start.pending && !start.due(now + 59999));
  assert(start.attempt(now + 60000, 32768));
  start.pending = false;
  assert(!start.due(now + 90000));
  start.pending = true;
  assert(start.attempt(now + 90000, 32768));
}

static void test_stock_xiaomi() {
  constexpr uint64_t mac = 0xa4c138010203ULL;
  uint8_t adv[]{2, 1, 6, 14, 0x16, 0x95, 0xfe, 0x50, 0x20, 0x5b, 5, 1, 3, 2, 1, 0x38, 0xc1, 0xa4};
  assert(is_lywsd03mmc(mac, adv, sizeof(adv)));
  assert(!is_lywsd03mmc(mac + 1, adv, sizeof(adv)));
  for (size_t i = 0; i < sizeof(adv); ++i) assert(!is_lywsd03mmc(mac, adv, i));
  adv[9] = 0x5c;
  assert(!is_lywsd03mmc(mac, adv, sizeof(adv)));
  adv[9] = 0x5b;
  Frame f{};
  assert(!decode_advertisement(mac, adv, sizeof(adv), f));
  uint8_t bytes[]{0x01, 0x08, 52, 0x5f, 0x0b, 0};
  assert(decode_lywsd03mmc(bytes, 5, f));
  assert(f.protocol == Protocol::LYWSD03MMC && f.temperature == 20.49f && f.humidity == 52 && f.battery_mv == 2911);
  Measurement m{};
  m.ingest(f, -49, 100);
  m.ingest(f, -48, 120100);
  const auto current = m.read(120200);
  assert(current.temperature_age_ms == 100 && current.pair_age_ms == 100 && current.battery_mv == 2911);
  assert(std::isfinite(current.dew_point) && current.rssi_dbm == -48);
  for (size_t i = 0; i <= 6; ++i)
    if (i != 5) assert(!decode_lywsd03mmc(bytes, i, f));
  bytes[2] = 101;
  assert(!decode_lywsd03mmc(bytes, 5, f));
  bytes[2] = 42;
  bytes[1] = 0x7f;
  assert(!decode_lywsd03mmc(bytes, 5, f));
  bytes[0] = 0x0c;
  bytes[1] = 0xfe;
  assert(decode_lywsd03mmc(bytes, 5, f) && f.temperature == -5.0f);
  const auto stale = m.read(120101 + FRESH_MS);
  assert(std::isnan(stale.temperature) && std::isnan(stale.dew_point) && !stale.battery_mv);
}

static void test_switchbot() {
  using P = Protocol;
  SwitchBotDiscovery scan;
  Frame frame{};
  constexpr uint64_t mac = 0xAABBCCDDEEFF;
  uint8_t id[]{6, 0x16, 0x3D, 0xFD, 'w', 0, 0xE4};
  uint8_t measurement[]{15, 0xFF, 0x69, 0x09, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0xE0, 15, 6, 0x98, 53, 0};
  auto read = [&](P saved = P{}) { return scan.decode(mac, saved, measurement, sizeof(measurement), frame); };
  assert(!read());
  assert(!scan.decode(mac + 1, {}, id, sizeof(id), frame) && !read());
  assert(!scan.decode(mac, {}, id, sizeof(id), frame));
  assert(read() && frame.protocol == P::SWITCHBOT_OUTDOOR && frame.temperature == 24.6f && frame.humidity == 53);
  assert(!scan.decode(mac + 1, {}, measurement, sizeof(measurement), frame));
  scan.clear_models();
  assert(!read());
  for (size_t n = 0; n < sizeof(measurement); ++n)
    assert(!scan.decode(mac, P::SWITCHBOT_OUTDOOR, measurement, n, frame));
  assert(!scan.decode(mac, P::BTHOME, id, sizeof(id), frame));
  assert(!scan.decode(mac, P::SWITCHBOT_PRO, id, sizeof(id), frame));
  assert(!read());
  // Split advertising and scan responses. No service data needed after pairing.
  for (const auto& model : {std::pair{'T', P::SWITCHBOT_METER},
                            {'i', P::SWITCHBOT_PLUS},
                            {'w', P::SWITCHBOT_OUTDOOR},
                            {char(0x34), P::SWITCHBOT_PRO},
                            {char(0x35), P::SWITCHBOT_PRO_CO2}}) {
    for (int mask : {0, 0x20, 0x80}) {
      scan.clear_models();
      id[4] = model.first ^ mask;
      assert(!scan.decode(mac, {}, id, sizeof(id), frame));
      assert(read() && frame.protocol == model.second);
      scan.clear_models();
      assert(read(model.second) && frame.protocol == model.second);
    }
  }
  id[4] = 'H';
  assert(!scan.decode(mac, {}, id, sizeof(id), frame) && !read());
  uint8_t legacy[]{9, 0x16, 13, 0, 'T', 0, 0xE4, 6, 0x98, 53};
  assert(scan.decode(mac, {}, legacy, sizeof(legacy), frame) && frame.protocol == P::SWITCHBOT_METER);
  assert(frame.temperature == 24.6f && frame.humidity == 53);
  legacy[4] = 'I';
  assert(!scan.decode(mac, {}, legacy, sizeof(legacy), frame));
  legacy[8] = 3;
  legacy[9] = 0xBF;
  scan.clear_models();
  assert(scan.decode(mac, {}, legacy, sizeof(legacy), frame) && frame.protocol == P::SWITCHBOT_PLUS);
  assert(frame.temperature == -3.6f && frame.humidity == 63);
  // Measured layouts from pySwitchbot's advertisement tests, using the embedded MAC.
  const uint8_t pro[]{16, 255, 0x69, 9, 0xB0, 0xE9, 0xFE, 0x52, 0xDD, 0x84, 6, 100, 8, 0x97, 44, 0, 5};
  assert(scan.decode(0xB0E9FE52DD84, P::SWITCHBOT_PRO, pro, sizeof(pro), frame));
  assert(frame.temperature == 23.8f && frame.humidity == 44);
  const uint8_t co2[]{19,   255,  0x69, 9,    0xB0, 0xE9, 0xFE, 0x54, 0x32, 0x15,
                      0xB7, 0xE4, 7,    0x9B, 0xA4, 0,    55,   2,    0xD5, 0};
  assert(scan.decode(0xB0E9FE543215, P::SWITCHBOT_PRO_CO2, co2, sizeof(co2), frame));
  assert(frame.temperature == 27.7f && frame.humidity == 36);
  measurement[12] = 10;
  assert(!read(P::SWITCHBOT_OUTDOOR));
  measurement[12] = 0;
  measurement[13] = 41;
  assert(!read(P::SWITCHBOT_OUTDOOR));
  measurement[13] = 0;
  measurement[14] = 101;
  assert(!read(P::SWITCHBOT_OUTDOOR));
  measurement[14] = 0;
  assert(!read(P::SWITCHBOT_OUTDOOR));
  measurement[14] = 100;
  assert(read(P::SWITCHBOT_OUTDOOR) && frame.temperature == 0 && frame.humidity == 100);
  assert(!read(P::SWITCHBOT_METER));
  measurement[14] = 99;
  assert(read(P::SWITCHBOT_METER));
  measurement[13] = 40;
  assert(read(P::SWITCHBOT_OUTDOOR) && !read(P::SWITCHBOT_METER));
  measurement[13] = 0x80 | 61;
  assert(!read(P::SWITCHBOT_OUTDOOR));
  measurement[13] = 0x80 | 81;
  assert(!read(P::SWITCHBOT_PLUS));
  measurement[13] = 0x80 | 80;
  assert(read(P::SWITCHBOT_METER));
  measurement[13] = 0x80 | 20;
  assert(read(P::SWITCHBOT_OUTDOOR));
  measurement[2] = 0;
  assert(!read(P::SWITCHBOT_OUTDOOR));

  BleConfig c{};
  c.enabled = true;
  c.count = 1;
  c.paired[0] = {mac, "Meter", P::SWITCHBOT_METER, true};
  assert(valid_config(c));
  Measurement paired[CAPACITY]{};
  const uint32_t t = UINT32_MAX - 4000;
  assert(scan.needs_scan(c, paired, t));
  assert(scan.needs_scan(c, paired, t + 14999) && !scan.needs_scan(c, paired, t + 15000));
  assert(!scan.needs_scan(c, paired, t + 89999) && scan.needs_scan(c, paired, t + 90000));
  paired[0].ingest({P::SWITCHBOT_METER, 20.0f, 50.0f}, -60, t + 90001);
  assert(!scan.needs_scan(c, paired, t + 90001) && !scan.needs_scan(c, paired, t + 180000));
  assert(scan.needs_scan(c, paired, t + 180001));
  c.enabled = false;
  assert(!scan.needs_scan(c, paired, t + 180002));
  c.enabled = true;
  c.paired[0].protocol = P::PVVX;
  assert(!scan.needs_scan(c, paired, t + 180003));
  c.paired[0].protocol = P(12);
  assert(!valid_config(c));
}

int main() {
  test_switchbot();
  test_radio_start_limit();
  test_stock_xiaomi();
  test_discovery_lifecycle();
  test_partial_dew_point_coverage();
  const uint64_t mac = 0xA4C138123456;
  Frame f{};
  uint8_t both[]{12, 0x16, 0xD2, 0xFC, 0x40, 0, 255, 2, 0xC4, 9, 3, 0x88, 0x13};
  for (size_t n = 0; n < sizeof(both); ++n) assert(!decode_advertisement(mac, both, n, f));
  assert(decode_advertisement(mac, both, sizeof(both), f));
  assert(f.counter == 255 && f.temperature == 25 && f.humidity == 50);
  const uint32_t start = UINT32_MAX - 50;
  Measurement m{};
  m.ingest(f, -60, start);
  const auto pair = m.read(start);
  assert(std::abs(pair.dew_point - 13.85f) < 0.05f);
  m.ingest(f, -55, start + 100);
  assert(m.read(start + 100).temperature_age_ms == 100);
  assert(m.read(start + 100).rssi_dbm == -55);
  uint8_t room[]{9, 0x16, 0xD2, 0xFC, 0x44, 0, 0, 2, 0x7C, 0xFC};
  assert(decode_advertisement(mac, room, sizeof(room), f));
  assert(f.temperature == -9.0f && std::isnan(f.humidity) && f.counter == 0);
  m.ingest(f, -55, start + 150);
  auto current = m.read(start + 151);
  assert(current.temperature == -9 && current.temperature_age_ms == 1 && current.pair_age_ms == 151);
  assert(current.dew_point == pair.dew_point);
  m.expire(start + FRESH_MS + 1);
  current = m.read(start + FRESH_MS + 1);
  assert(std::isnan(current.dew_point) && current.temperature == -9 && current.pair_age_ms == FRESH_MS + 1);
  m.expire(start + FRESH_MS + 151);
  m.ingest(f, -52, start + FRESH_MS + 152);
  assert(std::isnan(m.read(start + FRESH_MS + 152).temperature));
  assert(std::isnan(m.read(start + 200).temperature));  // Long uptime cannot resurrect expired data.

  both[4] = 0x41;
  assert(!decode_advertisement(mac, both, sizeof(both), f));
  both[4] = 0x40;
  both[12] = 0xFF;
  assert(!decode_advertisement(mac, both, sizeof(both), f));
  uint8_t unknown[]{8, 0x16, 0xD2, 0xFC, 0x40, 2, 0, 0, 0xFF};
  assert(!decode_advertisement(mac, unknown, sizeof(unknown), f));
  uint8_t duplicate[]{10, 0x16, 0xD2, 0xFC, 0x40, 2, 0, 0, 2, 0, 0};
  assert(!decode_advertisement(mac, duplicate, sizeof(duplicate), f));
  uint8_t atc[]{16, 0x16, 0x1A, 0x18, 0xA4, 0xC1, 0x38, 0x12, 0x34, 0x56, 0xFF, 0xCE, 60, 85, 0x0B, 0xAF, 17};
  assert(decode_advertisement(mac, atc, sizeof(atc), f));
  assert(f.protocol == Protocol::ATC1441 && f.temperature == -5 && f.humidity == 60 && f.counter == 17);
  atc[4] = 0;
  assert(!decode_advertisement(mac, atc, sizeof(atc), f));
  uint8_t pvvx[]{18, 0x16, 0x1A, 0x18, 0x56, 0x34, 0x12, 0x38, 0xC1, 0xA4, 0xF4, 1, 0x70, 0x17, 0xB0, 0x0B, 75, 7, 0};
  assert(decode_advertisement(mac, pvvx, sizeof(pvvx), f));
  assert(f.protocol == Protocol::PVVX && f.temperature == 5 && f.humidity == 60 && f.counter == 7);
  assert(!decode_advertisement(mac, pvvx, sizeof(pvvx) - 1, f));

  const uint8_t named[]{9,    0x16, 0xD2, 0xFC, 0x44, 0,    0,   2,   0x7C, 0xFC, 4,
                        0x08, 'A',  'T',  'C',  6,    0x09, 'K', 'a', 'm',  'e',  'r'};
  assert(decode_advertisement(mac, named, sizeof(named), f));
  assert(f.advertised_name.complete && std::strcmp(f.advertised_name.text, "Kamer") == 0);
  Measurement named_reading{};
  named_reading.ingest(f, -60, 10);
  assert(decode_advertisement(mac, named, sizeof(named) - 7, f));
  assert(!f.advertised_name.complete && std::strcmp(f.advertised_name.text, "ATC") == 0);
  named_reading.ingest(f, -60, 25);
  assert(std::strcmp(named_reading.read(25).advertised_name, "Kamer") == 0);
  assert(named_reading.read(25).temperature_age_ms == 15);
  const uint8_t invalid_name[]{3, 0x09, 0xC0, 0xAF, 9, 0x16, 0xD2, 0xFC, 0x44, 0, 0, 2, 0x7C, 0xFC};
  assert(decode_advertisement(mac, invalid_name, sizeof(invalid_name), f));
  assert(!f.advertised_name.text[0] && f.temperature == -9.0f);

  BleConfig c{};
  assert(valid_config(c));
  c.room_mac = mac;
  assert(!valid_config(c));
  c.count = 1;
  c.paired[0].mac = mac;
  std::strcpy(c.paired[0].name, "Woonkamer");
  c.paired[0].protocol = Protocol::PVVX;
  assert(valid_config(c));
  c.paired[0].protocol = Protocol::LYWSD03MMC;
  assert(valid_config(c));
  c.count = 2;
  c.paired[1] = c.paired[0];
  assert(!valid_config(c));
  c.count = 1;
  std::memset(c.paired[0].name, 'A', sizeof(c.paired[0].name));
  assert(!valid_config(c));

  BleConfig old{}, candidate{};
  old.revision = 9;
  candidate.revision = 10;
  auto disk_revision = old.revision;
  for (bool candidate_ack : {false, true}) {
    for (bool recovery : {false, true}) {
      for (bool rollback_ack : {false, true}) {
        int writes = 0;
        auto write = [&](const BleConfig& value) {
          ++writes;
          disk_revision = value.revision;  // Model a lost ack after an NVS write.
          return writes == 1 ? candidate_ack : rollback_ack;
        };
        const auto result = persist_config(old, candidate, write, [&] { return !recovery; });
        if (candidate_ack && !recovery) {
          assert(result == Persist::APPLIED && disk_revision == 10 && writes == 1);
        } else {
          assert(result == (rollback_ack ? Persist::ROLLED_BACK : Persist::UNKNOWN));
          assert(disk_revision == 9 && writes == 2);
        }
      }
    }
  }
}
