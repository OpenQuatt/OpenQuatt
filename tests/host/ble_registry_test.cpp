#include <cassert>
#include <cmath>
#include <utility>
#include "../../components/openquatt_ble/ble_registry.cpp"

#include "../../components/openquatt_ble/switchbot.h"

using namespace esphome::openquatt_ble;

static void test_bthome_v1() {
  const uint64_t mac = 0xA4C138123456;
  Frame f{};
  // BTHome v1 type/length descriptors, with battery after humidity.
  uint8_t sample[]{17, 0x16, 0x1C, 0x18, 2, 0, 255, 0x23, 2, 0x7C, 0xFC, 3, 3, 0xBF, 0x13, 2, 1, 90};
  for (size_t n = 0; n < sizeof(sample); ++n) assert(!decode_advertisement(mac, sample, n, f));
  assert(decode_advertisement(mac, sample, sizeof(sample), f));
  assert(f.protocol == Protocol::BTHOME_V1 && f.counter == 255 && f.temperature == -9 && f.humidity == 50.55f);
  Measurement m{};
  m.ingest(f, -70, 10);
  m.ingest(f, -65, 50);
  assert(m.read(50).pair_age_ms == 40 && std::isfinite(m.read(50).dew_point));
  sample[6] = 0;
  assert(decode_advertisement(mac, sample, sizeof(sample), f));
  m.ingest(f, -60, 75);
  assert(m.read(75).pair_age_ms == 0);

  sample[2] = 0x1E;  // Encrypted service
  assert(!decode_advertisement(mac, sample, sizeof(sample), f));
  sample[2] = 0x1C;
  for (unsigned descriptor = 0; descriptor < 256; ++descriptor) {
    sample[7] = descriptor;
    assert(decode_advertisement(mac, sample, sizeof(sample), f) == (descriptor == 0x23));
  }
  sample[7] = 0x23;
  sample[11] = 0x23;  // Humidity must be unsigned.
  assert(!decode_advertisement(mac, sample, sizeof(sample), f));
  sample[11] = 3;
  for (uint8_t id : {0, 0x2E, 0x57, 0xFF}) {
    sample[16] = id;  // Duplicate packet ID or humidity, v2-only or unknown field.
    assert(!decode_advertisement(mac, sample, sizeof(sample), f));
  }
  // Truncate the last object while keeping the outer BLE length consistent.
  sample[16] = 1;
  for (size_t n : {16, 17}) {
    sample[0] = n - 1;
    assert(!decode_advertisement(mac, sample, n, f));
  }
  uint8_t simple[]{10, 0x16, 0x1C, 0x18, 0x23, 2, 0xC4, 9, 2, 0x2E, 35};
  assert(decode_advertisement(mac, simple, sizeof(simple), f));
  assert(f.counter == -1 && f.temperature == 25 && f.humidity == 35);
  simple[10] = 101;
  assert(!decode_advertisement(mac, simple, sizeof(simple), f));
  simple[0] = 7;
  assert(decode_advertisement(mac, simple, 8, f) && std::isnan(f.humidity));
  const uint8_t mixed[]{7, 0x16, 0x1C, 0x18, 0x23, 2, 1, 0, 7, 0x16, 0xD2, 0xFC, 0x40, 2, 1, 0};
  assert(!decode_advertisement(mac, mixed, sizeof(mixed), f));
}

static void test_bthome_v2_shelly() {
  const uint64_t mac = 0xA4C138123456;
  Frame f{};
  // Shelly BLU H&T with button event and BLU H&T ZB periodic measurement.
  const uint8_t button[]{15, 0x16, 0xD2, 0xFC, 0x40, 0, 46, 1, 90, 0x2E, 52, 0x3A, 1, 0x45, 0x16, 1};
  assert(decode_advertisement(mac, button, sizeof(button), f));
  assert(f.protocol == Protocol::BTHOME && f.counter == 46 && f.temperature == 27.8f && f.humidity == 52);
  const uint8_t zb[]{11, 0x16, 0xD2, 0xFC, 0x40, 1, 90, 0x2E, 52, 0x45, 0x16, 1};
  assert(decode_advertisement(mac, zb, sizeof(zb), f));
  assert(f.counter == -1 && f.temperature == 27.8f && f.humidity == 52);
  // SBHT-103C example from Bluetooth-Devices/bthome-ble (test_shelly_blu_ht_display_zb).
  const uint8_t light[]{15, 0x16, 0xD2, 0xFC, 0x40, 0, 46, 1, 100, 0x1E, 1, 0x2E, 52, 0x45, 0x16, 1};
  assert(decode_advertisement(mac, light, sizeof(light), f));
  assert(f.temperature == 27.8f && f.humidity == 52);
  // SBHT-103C display with low battery, light indication and light level.
  uint8_t display[]{19, 0x16, 0xD2, 0xFC, 0x40, 0, 46, 1, 10, 0x15, 1, 0x1E, 1, 0x2E, 52, 0x45, 0x16, 1, 0x64, 2};
  assert(decode_advertisement(mac, display, sizeof(display), f));
  assert(f.temperature == 27.8f && f.humidity == 52);
  Measurement m{};
  m.ingest(f, -60, 0);
  assert(std::abs(m.read(0).dew_point - 17.04f) < 0.01f);
  display[0]--;
  assert(!decode_advertisement(mac, display, sizeof(display) - 1, f));
  display[0]++;
  display[11] = 0x15;  // Duplicate status
  assert(!decode_advertisement(mac, display, sizeof(display), f));
  display[11] = 0x01;  // Out of order
  assert(!decode_advertisement(mac, display, sizeof(display), f));
  const uint8_t event[]{8, 0x16, 0xD2, 0xFC, 0x44, 1, 90, 0x3A, 1};
  assert(!decode_advertisement(mac, event, sizeof(event), f));
  const uint8_t info[]{16, 0x16, 0xD2, 0xFC, 0x40, 0xF0, 1, 0, 0xF1, 1, 2, 3, 4, 0xF2, 1, 2, 3};
  assert(!decode_advertisement(mac, info, sizeof(info), f));
  assert(std::isnan(m.read(FRESH_MS + 1).dew_point));
}

static void test_bthome_extra_fields() {
  const uint64_t mac = 0xA4C138123456;
  Frame f{};
  // Extra measurements must not supply a dew point when humidity is missing.
  const uint8_t climate[]{24,   0x16, 0xD2, 0xFC, 0x40, 2, 0xC4, 9,    4, 0x13, 0x8A, 1, 5,
                          0x13, 0x8A, 1,    8,    0xCA, 6, 0x12, 0xE2, 4, 0x13, 0x33, 1};
  assert(decode_advertisement(mac, climate, sizeof(climate), f));
  Measurement m{};
  m.ingest(f, -60, 10);
  assert(m.read(10).temperature == 25 && std::isnan(m.read(10).dew_point));
  uint8_t meta[]{19, 0x16, 0xD2, 0xFC, 0x40, 2, 0xC4, 9, 0xF0, 1, 0, 0xF1, 1, 2, 3, 4, 0xF2, 1, 2, 3};
  assert(decode_advertisement(mac, meta, sizeof(meta), f) && f.temperature == 25);
  for (size_t n = 9; n < sizeof(meta); ++n) {
    meta[0] = n - 1;
    assert(decode_advertisement(mac, meta, n, f) == (n == 11 || n == 16));
  }
}

static void test_thermopro() {
  const uint64_t mac = 0x487E48F20C87;
  Frame f{};
  // TP359 capture from custom-components/ble_monitor#898. Temperature spans the manufacturer ID boundary.
  uint8_t adv[]{13,  9, 'T', 'P', '3', '5',  '9',  ' ',  '(', '0', 'C', '8', '7',
                ')', 2, 1,   5,   7,   0xFF, 0xC2, 0xFE, 0,   38,  1,   0x2C};
  auto decode = [&] { return decode_advertisement(mac, adv, sizeof(adv), f); };
  for (size_t n = 0; n < sizeof(adv); ++n) assert(!decode_advertisement(mac, adv, n, f));
  assert(decode() && f.protocol == Protocol::THERMOPRO && f.temperature == 25.4f && f.humidity == 38);
  assert(f.advertised_name.complete && std::string_view(f.advertised_name.text) == "TP359 (0C87)");
  assert(f.counter == -1 && f.battery_mv == 0);
  assert(!decode_advertisement(mac, adv + 17, 8, f));  // Manufacturer data alone is not an identifier.
  adv[20] = 0xFF;
  adv[22] = 53;
  assert(decode() && f.temperature == 25.5f && f.humidity == 53);
  adv[21] = 0xFF;
  assert(decode() && f.temperature == -0.1f);
  adv[22] = 0xFF;
  assert(!decode());  // FF FF FF is an invalid sample.
  adv[22] = 101;
  assert(!decode());
  adv[22] = 50;
  adv[21] = 4;
  assert(!decode());
  adv[21] = 0;
  adv[19] = 0x82;
  adv[6] = '7';
  assert(decode() && f.temperature == 25.5f);
  adv[19] = 0x81;
  assert(!decode());
  adv[19] = 0xC2;
  adv[6] = '6';
  assert(!decode());
  adv[6] = '8';
  assert(decode());
  adv[1] = 8;  // A shortened name could identify a different product.
  assert(!decode());
  adv[1] = 9;
  adv[9] = 'X';
  assert(!decode());

  // TP357S sample from thermopro-ble. The manufacturer block may precede the name.
  uint8_t extended[]{8, 0xFF, 0xC2, 0xEE, 0, 41, 0x22, 0x0B, 1, 7, 9, 'T', 'P', '3', '5', '7', 'S', 1, 0xFF};
  assert(decode_advertisement(mac, extended, 17, f) && f.temperature == 23.8f && f.humidity == 41);
  extended[15] = '8';
  assert(decode_advertisement(mac, extended, 17, f));
  assert(!decode_advertisement(mac, extended, sizeof(extended), f));
  extended[18] = 9;
  assert(!decode_advertisement(mac, extended, sizeof(extended), f));
  extended[16] = 'X';
  assert(!decode_advertisement(mac, extended, 17, f));
  extended[9] = 6;
  extended[14] = '9';
  extended[15] = '3';
  assert(decode_advertisement(mac, extended, 16, f));
}

static void test_thermobeacon() {
  // WS08 manufacturer data from https://github.com/theengs/decoder/issues/296.
  const uint64_t mac = 0x63D000001DCF;
  uint8_t adv[]{2, 1, 6,    3,    2,    0xF0, 0xFF, 21, 0xFF, 0x1B, 0,    0x25, 0, 0xCF, 0x1D,
                0, 0, 0xD0, 0x63, 0xA4, 0x0C, 0xDC, 0,  0xBF, 3,    0x32, 0x27, 0, 0};
  Frame f{};
  auto decode = [&] { return decode_advertisement(mac, adv, sizeof(adv), f); };
  assert(decode());
  assert(f.protocol == Protocol::THERMOBEACON && f.battery_mv == 3236 && f.counter == 0x2732);
  assert(f.temperature == 13.75f && f.humidity == 59.9375f);
  Measurement m{};
  m.ingest(f, -65, 50);
  assert(std::isfinite(m.read(50).dew_point));
  m.ingest(f, -70, 1050);
  assert(m.read(1050).temperature_age_ms == 1000 && m.read(1050).pair_age_ms == 1000);
  for (size_t n = 0; n < sizeof(adv); ++n) assert(!decode_advertisement(mac, adv, n, f));
  assert(!decode_advertisement(mac + 1, adv, sizeof(adv), f));
  assert(!decode_advertisement(mac, adv + 7, sizeof(adv) - 7, f));  // No service list
  adv[5] = 0xF1;
  assert(!decode());
  adv[5] = 0xF0;
  adv[4] = 0x16;  // Service data is not a service UUID list.
  assert(!decode());
  adv[4] = 3;
  uint8_t* p = adv + 9;
  p[1] = 1;
  assert(!decode());
  p[1] = 0;
  p[0] = 0x12;
  assert(!decode());
  for (uint8_t id : {0x10, 0x11, 0x14, 0x15, 0x18, 0x1B, 0x30}) {
    p[0] = id;
    assert(decode());
  }
  p[3] = 0x80;  // Button pressed
  p[12] = 0xB0;
  p[13] = 0xFF;
  ++p[16];
  assert(decode() && f.temperature == -5);
  m.ingest(f, -65, 2050);
  assert(m.read(2050).pair_age_ms == 0);

  // Service list after the measurement and FFF0 second in that list.
  uint8_t reordered[28]{};
  const uint8_t services[]{5, 3, 0x0F, 0x18, 0xF0, 0xFF};
  std::memcpy(reordered, adv + 7, 22);
  std::memcpy(reordered + 22, services, sizeof(services));
  assert(decode_advertisement(mac, reordered, sizeof(reordered), f));
  reordered[22] = 4;
  assert(!decode_advertisement(mac, reordered, sizeof(reordered) - 1, f));
  uint8_t history[31]{};
  std::memcpy(history, adv, sizeof(adv));
  history[7] = 23;  // Historical extrema, not a current reading.
  assert(!decode_advertisement(mac, history, sizeof(history), f));
  history[7] = 21;
  history[29] = 1;
  history[30] = 0xFF;
  assert(!decode_advertisement(mac, history, sizeof(history), f));
  p[12] = 0x7F;
  p[13] = 0xFD;  // Below -40 °C
  assert(!decode());
  p[12] = 0x51;
  p[13] = 5;  // Above 85 °C
  assert(!decode());
  p[12] = 0x50;
  p[14] = 0x41;
  p[15] = 6;  // Above 100% humidity
  assert(!decode());
  p[14] = 0x40;
  assert(decode() && f.temperature == 85 && f.humidity == 100);
}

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
  // Legacy Meter scan response: service UUID 0x0D00, least significant byte first.
  uint8_t legacy[]{9, 0x16, 0x00, 0x0D, 'T', 0, 0xE4, 6, 0x98, 53};
  assert(scan.decode(mac, {}, legacy, sizeof(legacy), frame) && frame.protocol == P::SWITCHBOT_METER);
  assert(frame.temperature == 24.6f && frame.humidity == 53);
  const uint8_t reversed[]{9, 0x16, 0x0D, 0x00, 'T', 0, 0xE4, 6, 0x98, 53};
  assert(!scan.decode(mac, {}, reversed, sizeof(reversed), frame));
  assert(!scan.decode(mac, P::SWITCHBOT_METER, reversed, sizeof(reversed), frame));
  legacy[4] = 'I';
  assert(!scan.decode(mac, {}, legacy, sizeof(legacy), frame));
  legacy[8] = 3;
  legacy[9] = 0xBF;
  scan.clear_models();
  assert(scan.decode(mac, {}, legacy, sizeof(legacy), frame) && frame.protocol == P::SWITCHBOT_PLUS);
  assert(frame.temperature == -3.6f && frame.humidity == 63);
  scan.clear_models();
  assert(scan.decode(mac, P::SWITCHBOT_PLUS, legacy, sizeof(legacy), frame));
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
  c.paired[0].protocol = P::THERMOPRO;
  assert(valid_config(c) && !scan.needs_scan(c, paired, t + 180004));
  c.paired[0].protocol = P(13);
  assert(!valid_config(c));
}

int main() {
  test_bthome_v1();
  test_bthome_v2_shelly();
  test_bthome_extra_fields();
  test_thermobeacon();
  test_thermopro();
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
  c.paired[0].protocol = Protocol::BTHOME_V1;
  assert(valid_config(c));
  c.paired[0].protocol = static_cast<Protocol>(255);
  assert(!valid_config(c));
  c.paired[0].protocol = Protocol::LYWSD03MMC;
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
