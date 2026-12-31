#include "ble_registry.h"

namespace esphome::openquatt_ble {
namespace {
uint16_t le16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }

bool valid_protocol(Protocol protocol) {
  switch (protocol) {
    case Protocol::BTHOME:
    case Protocol::BTHOME_V1:
    case Protocol::ATC1441:
    case Protocol::PVVX:
    case Protocol::LYWSD03MMC:
    case Protocol::THERMOBEACON:
    case Protocol::THERMOPRO:
    case Protocol::SWITCHBOT_METER:
    case Protocol::SWITCHBOT_PLUS:
    case Protocol::SWITCHBOT_OUTDOOR:
    case Protocol::SWITCHBOT_PRO:
    case Protocol::SWITCHBOT_PRO_CO2:
      return true;
  }
  return false;
}

bool decode_bthome(const uint8_t* data, size_t n, bool v1, Frame& f) {
  if (!v1 && (n == 0 || (data[0] != 0x40 && data[0] != 0x44))) return false;
  f.protocol = v1 ? Protocol::BTHOME_V1 : Protocol::BTHOME;
  int previous = -1;
  uint64_t seen = 0;
  for (size_t i = v1 ? 0 : 1; i < n;) {
    if (v1 && n - i < 2) return false;
    const uint8_t descriptor = v1 ? data[i++] : 0;
    const uint8_t id = data[i++];
    size_t width;
    switch (id) {
      case 0x00:
      case 0x01:
      case 0x15:  // Low battery
      case 0x1E:  // Light detected
      case 0x2E:
      case 0x3A:  // Button
      case 0x57:
      case 0x58:
      case 0x64:  // Light level
        width = 1;
        break;
      case 0x02:
      case 0x03:
      case 0x08:  // Reported dew point, never used for control
      case 0x0C:
      case 0x12:  // CO2
      case 0x13:  // TVOC
      case 0x45:
      case 0xF0:  // Device type
        width = 2;
        break;
      case 0x04:  // Pressure
      case 0x05:  // Illuminance
      case 0xF2:  // Firmware version (24 bits)
        width = 3;
        break;
      case 0xF1:  // Firmware version (32 bits)
        width = 4;
        break;
      default:
        return false;  // Unknown widths cannot be skipped safely.
    }
    if (width > n - i) return false;
    if (v1) {
      // v1 allows arbitrary order. Validate type and length (including the ID)
      // against the supported v1 subset before consuming any value.
      const uint8_t type = id == 0x02 || id == 0x08 ? 0x20 : 0;
      if (id > 0x3A || descriptor != (type | (width + 1))) return false;
      const auto bit = uint64_t{1} << id;
      if (seen & bit) return false;
      seen |= bit;
    } else {
      if (id <= previous) return false;
      previous = id;
    }
    switch (id) {
      case 0x00:
        f.counter = data[i];
        break;
      case 0x02:
      case 0x45:
      case 0x57:
      case 0x58:
        if (std::isfinite(f.temperature)) return false;
        f.temperature = width == 1 ? int8_t(data[i]) * (id == 0x58 ? 0.35f : 1.0f)
                                   : int16_t(le16(data + i)) / (id == 0x02 ? 100.0f : 10.0f);
        break;
      case 0x03:
      case 0x2E:
        if (std::isfinite(f.humidity)) return false;
        f.humidity = id == 0x03 ? le16(data + i) / 100.0f : float(data[i]);
        break;
      default:
        break;
    }
    i += width;
  }
  return true;
}

bool decode_thermobeacon(uint64_t mac, const uint8_t* p, size_t n, Frame& f) {
  // Length includes the manufacturer ID. The 22-byte variant reports historical extrema.
  if (n != 20 || !valid_address(mac)) return false;
  switch (le16(p)) {
    case 0x0010:
    case 0x0011:
    case 0x0014:
    case 0x0015:
    case 0x0018:
    case 0x001B:
    case 0x0030:
      break;
    default:
      return false;
  }
  // Bytes 2 and 3 vary between models and button events. Match the embedded address instead.
  for (size_t i = 0; i < 6; ++i)
    if (p[4 + i] != uint8_t(mac >> (8 * i))) return false;
  f.protocol = Protocol::THERMOBEACON;
  f.battery_mv = le16(p + 10);
  f.temperature = int16_t(le16(p + 12)) / 16.0f;
  f.humidity = le16(p + 14) / 16.0f;
  // Deduplicate by uptime in seconds. Keep the sign bit free for the no-counter sentinel.
  const uint32_t uptime = le16(p + 16) | (uint32_t(le16(p + 18)) << 16);
  f.counter = int(uptime & INT32_MAX);
  return true;
}

bool decode_thermopro(const uint8_t* p, size_t n, Frame& f) {
  // The high byte of the manufacturer ID is already the low byte of the temperature.
  if ((n != 6 && n != 7) || (p[0] != 0xC2 && p[0] != 0x82) || !f.advertised_name.complete) return false;
  std::string_view model(f.advertised_name.text);
  const auto suffix = model.find(" (");
  if (suffix != std::string_view::npos) {
    // Example: TP357S (3C62).
    if (model.size() != suffix + 7 || model.back() != ')' ||
        model.substr(suffix + 2, 4).find_first_not_of("0123456789ABCDEFabcdef") != std::string_view::npos)
      return false;
    model = model.substr(0, suffix);
  }
  if (model != "TP357" && model != "TP357S" && model != "TP358" && model != "TP358S" && model != "TP359" &&
      model != "TP393")
    return false;
  f.protocol = Protocol::THERMOPRO;
  f.temperature = int16_t(le16(p + 1)) / 10.0f;
  f.humidity = p[3];  // The common range check also rejects the TP357S invalid sample FF FF FF.
  return true;
}

bool decode_atc(uint64_t mac, const uint8_t* p, size_t n, Frame& f) {
  if (n != 13 && n != 15) return false;
  const bool custom = n == 15;
  uint64_t embedded = 0;
  for (size_t i = 0; i < 6; ++i) embedded = (embedded << 8) | p[custom ? 5 - i : i];
  if (embedded != mac) return false;
  f.protocol = custom ? Protocol::PVVX : Protocol::ATC1441;
  f.temperature = custom ? int16_t(le16(p + 6)) / 100.0f : int16_t((uint16_t(p[6]) << 8) | p[7]) / 10.0f;
  f.humidity = custom ? le16(p + 8) / 100.0f : float(p[8]);
  f.counter = p[custom ? 13 : 12];
  return true;
}
}  // namespace

bool is_lywsd03mmc(uint64_t mac, const uint8_t* data, size_t length) {
  if (!data || !valid_address(mac)) return false;
  bool found = false;
  for (size_t i = 0; i < length;) {
    const size_t size = data[i++];
    if (size > length - i) return false;
    if (!size) {
      while (i < length)
        if (data[i++] != 0) return false;
      break;
    }
    if (size >= 3 && data[i] == 0x16 && le16(data + i + 1) == 0xfe95) {
      // MiBeacon header: frame control, product id, counter, optional little-endian address.
      if (found || size < 8 || le16(data + i + 5) != 0x055b) return false;
      if (data[i + 3] & 0x10) {
        if (size < 14) return false;
        for (size_t j = 0; j < 6; ++j)
          if (data[i + 8 + j] != uint8_t(mac >> (8 * j))) return false;
      }
      found = true;
    }
    i += size;
  }
  return found;
}

bool decode_lywsd03mmc(const uint8_t* data, size_t length, Frame& frame) {
  if (!data || length != 5) return false;
  const auto raw = int16_t(le16(data));
  if (raw < -4000 || raw > 8500 || data[2] > 100) return false;
  frame = {};
  frame.protocol = Protocol::LYWSD03MMC;
  frame.temperature = raw / 100.0f;
  frame.humidity = data[2];
  frame.battery_mv = le16(data + 3);
  return true;
}

bool decode_advertisement(uint64_t mac, const uint8_t* data, size_t length, Frame& frame) {
  Frame result{};
  bool found = false;
  bool thermobeacon_service = false;
  size_t name_count = 0;
  const uint8_t* manufacturer = nullptr;
  size_t manufacturer_size = 0;
  for (size_t i = 0; i < length;) {
    const size_t size = data[i++];
    if (size == 0) {
      while (i < length)
        if (data[i++] != 0) return false;
      break;
    }
    if (size > length - i) return false;
    if (size >= 3 && data[i] == 0x16) {
      const auto uuid = le16(data + i + 1);
      if (uuid == 0x181E) return false;  // Encrypted BTHome v1.
      if (uuid == 0xFCD2 || uuid == 0x181C || uuid == 0x181A) {
        if (found) return false;
        found = uuid == 0x181A ? decode_atc(mac, data + i + 3, size - 3, result)
                               : decode_bthome(data + i + 3, size - 3, uuid == 0x181C, result);
        if (!found) return false;
      }
    } else if ((data[i] == 0x02 || data[i] == 0x03) && (size - 1) % 2 == 0) {
      // Incomplete or complete list of 16-bit service UUIDs.
      for (size_t j = 1; j < size; j += 2)
        if (le16(data + i + j) == 0xFFF0) thermobeacon_service = true;
    } else if (data[i] == 0xFF) {
      // Multiple manufacturer blocks cannot identify a unique measurement.
      manufacturer_size = manufacturer ? 0 : size - 1;
      manufacturer = data + i + 1;
    } else if (data[i] == 0x08 || data[i] == 0x09) {
      ++name_count;
      // A name is optional metadata. A malformed name must not discard a valid measurement.
      const bool complete = data[i] == 0x09;
      auto& name = result.advertised_name;
      const std::string_view text(reinterpret_cast<const char*>(data + i + 1), size - 1);
      if ((complete || !name.complete) && valid_sensor_name(text)) {
        std::memcpy(name.text, text.data(), text.size());
        name.text[text.size()] = '\0';
        name.complete = complete;
      }
    }
    i += size;
  }
  if (!found && manufacturer) {
    if (thermobeacon_service)
      found = decode_thermobeacon(mac, manufacturer, manufacturer_size, result);
    else if (name_count == 1 && valid_address(mac))
      found = decode_thermopro(manufacturer, manufacturer_size, result);
  }
  if (!found || !std::isfinite(result.temperature) || result.temperature < -40 || result.temperature > 85 ||
      (std::isfinite(result.humidity) && result.humidity > 100))
    return false;
  frame = result;
  return true;
}

void Measurement::ingest(const Frame& f, int rssi, uint32_t now) {
  rssi_dbm = rssi;
  if (f.advertised_name.text[0] && (f.advertised_name.complete || !advertised_name.complete))
    advertised_name = f.advertised_name;
  if (counter >= 0 && counter == f.counter) return;
  counter = f.counter;
  battery_mv = f.battery_mv;
  temperature = f.temperature;
  temperature_ms = now;
  have_temperature = true;
  if (std::isfinite(f.humidity)) {
    humidity = f.humidity;
    pair_dew_point = NAN;
    if (humidity > 0) {
      const float gamma = std::log(humidity / 100.0f) + (17.62f * temperature) / (243.12f + temperature);
      pair_dew_point = 243.12f * gamma / (17.62f - gamma);
    }
    pair_ms = now;
    have_pair = true;
  }
}

void Measurement::expire(uint32_t now) {
  // Latch expiry before the 32-bit millisecond clock rolls over again.
  if (now - temperature_ms > FRESH_MS) temperature = NAN;
  if (now - pair_ms > FRESH_MS) humidity = pair_dew_point = NAN;
  if (now - temperature_ms > INT32_MAX) have_temperature = false;
  if (now - pair_ms > INT32_MAX) have_pair = false;
}

Reading Measurement::read(uint32_t now) const {
  Reading r{};
  r.mac = mac;
  r.protocol = protocol;
  r.rssi_dbm = rssi_dbm;
  std::memcpy(r.advertised_name, advertised_name.text, sizeof(r.advertised_name));
  if (have_temperature) r.temperature_age_ms = now - temperature_ms;
  if (have_pair) r.pair_age_ms = now - pair_ms;
  if (std::isfinite(temperature) && r.temperature_age_ms <= FRESH_MS) {
    r.temperature = temperature;
    r.battery_mv = battery_mv;
  }
  if (std::isfinite(humidity) && r.pair_age_ms <= FRESH_MS) {
    r.humidity = humidity;
    r.dew_point = pair_dew_point;
  }
  return r;
}

DewPointInput highest_dew_point(const BleConfig& config, const Measurement (&paired)[CAPACITY], uint32_t now) {
  DewPointInput result{NAN, false};
  for (size_t i = 0; i < config.count; ++i) {
    if (!config.paired[i].use_dew_point) continue;
    result.required = true;
    if (!config.enabled) break;
    const float value = paired[i].read(now).dew_point;
    if (std::isfinite(value)) result.value = std::fmax(result.value, value);
  }
  return result;
}

size_t retain_discoveries(Measurement (&devices)[CAPACITY], size_t count, const BleConfig& config, uint32_t now) {
  size_t kept = 0;
  for (size_t i = 0; i < count; ++i) {
    const auto& device = devices[i];
    if (!std::isfinite(device.read(now).temperature)) continue;
    size_t j = 0;
    while (j < config.count && config.paired[j].mac != device.mac) ++j;
    if (j == config.count) devices[kept++] = device;
  }
  for (size_t i = kept; i < count; ++i) devices[i] = {};
  return kept;
}

bool valid_config(const BleConfig& c) {
  if (c.count > CAPACITY) return false;
  bool room_found = c.room_mac == 0;
  for (uint8_t i = 0; i < c.count; ++i) {
    const auto& s = c.paired[i];
    if (!valid_address(s.mac) || !std::memchr(s.name, 0, sizeof(s.name)) || !valid_sensor_name(s.name) ||
        !valid_protocol(s.protocol))
      return false;
    for (uint8_t j = 0; j < i; ++j)
      if (c.paired[j].mac == s.mac) return false;
    room_found |= s.mac == c.room_mac;
  }
  return room_found;
}
}  // namespace esphome::openquatt_ble
