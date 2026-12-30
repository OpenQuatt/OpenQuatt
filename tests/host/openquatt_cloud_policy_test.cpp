#include <cassert>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

// On the controller mktime ignores the time zone (ESPHome sets no TZ there; it only replaces
// localtime_r), so the policy must not use it: a call does not compile here. <ctime> comes first
// (above), so the standard library keeps its own declaration.
#define mktime mktime_ignores_the_time_zone_on_the_controller
#include "components/openquatt_cloud/OpenQuattCloudPolicy.h"
#undef mktime

namespace policy = esphome::openquatt_cloud::policy;

namespace {

bool host_allowed(const char* host) { return policy::host_header_allowed(host, std::strlen(host)); }

policy::Record valid_record() {
  policy::Record record{};
  record.magic = policy::kRecordMagic;
  record.version = policy::kRecordVersion;
  record.enabled = 1;
  std::strcpy(record.device_id, "019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a");
  std::strcpy(record.secret, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV");
  std::strcpy(record.mqtt_host, "mqtt.openquatt.nl");
  record.mqtt_port = 8883;
  return record;
}

// The incidents of one Chill at `now_ms`, as "key:severity" joined by spaces; "?" while the list is incomplete.
std::string chill_incidents(const policy::ChillSnapshot& chill, policy::ChillProblemMemory& memory, uint32_t now_ms,
                            bool network_up = true) {
  policy::IncidentList list{};
  policy::clear_incidents(list);
  policy::add_chill_incidents(list, chill, network_up, memory, now_ms);
  std::string text = list.complete ? "" : "?";
  for (uint8_t index = 0; index < list.count; ++index) {
    assert(list.items[index].hp == 0);
    if (!text.empty()) text += ' ';
    text += std::string(list.items[index].key) + ":" + policy::severity_name(list.items[index].severity);
  }
  return text;
}

policy::ChillSnapshot healthy_chill() {
  policy::ChillSnapshot chill;
  chill.slot = 1;
  chill.enabled = chill.commissioned = 1;
  chill.link = "connected";
  chill.mode = "off";
  chill.fault = chill.hookup_reversed = 0;
  chill.attention = "none";
  chill.water_tank = "ok";
  return chill;
}

// What a Chill that was fine reports once `chill` has lasted.
std::string lasting_chill_incidents(const policy::ChillSnapshot& chill) {
  policy::ChillProblemMemory memory;
  chill_incidents(healthy_chill(), memory, 0);
  assert(chill_incidents(healthy_chill(), memory, policy::kChillProblemHoldMs).empty());
  chill_incidents(chill, memory, 100000);
  return chill_incidents(chill, memory, 100000 + policy::kChillLongHoldMs);
}

bool parse(std::string& raw, policy::HttpResponse& response) {
  return policy::parse_response(raw.data(), raw.size(), response);
}

}  // namespace

int main() {
  // --- Validation -----------------------------------------------------------
  assert(policy::valid_device_id("019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a"));
  assert(!policy::valid_device_id("019B0C5E-7C1A-7D3E-9F00-2B6F1C0D4E5A"));  // Only the canonical form.
  assert(!policy::valid_device_id("019b0c5e7c1a7d3e9f002b6f1c0d4e5a"));
  assert(!policy::valid_device_id("019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5"));

  assert(policy::valid_secret("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV"));
  assert(!policy::valid_secret("short"));
  assert(!policy::valid_secret("abcdefghijklmnopqrstuvwxyzABCDEF:HIJKLMNOPQRSTUV"));  // Breaks Basic auth.
  assert(!policy::valid_secret("abcdefghijklmnopqrstuvwxyzABCDEF\"HIJKLMNOPQRSTUV"));

  assert(policy::valid_pair_code("AB23-CD45"));
  assert(!policy::valid_pair_code("AB23CD45"));
  assert(!policy::valid_pair_code("AB2O-CD45"));  // O is not in the alphabet.
  assert(!policy::valid_pair_code("ab23-cd45"));

  assert(policy::valid_hostname("mqtt.openquatt.nl"));
  assert(!policy::valid_hostname(""));
  assert(!policy::valid_hostname("mqtt.openquatt.nl."));
  assert(!policy::valid_hostname("mqtt/openquatt"));

  policy::Record record = valid_record();
  assert(policy::valid_record(record));
  record.magic = 0;
  assert(!policy::valid_record(record));
  record = valid_record();
  record.version = 2;
  assert(!policy::valid_record(record));
  record = valid_record();
  record.mqtt_port = 0;
  assert(!policy::valid_record(record));
  record = valid_record();
  std::memset(record.secret, 'a', sizeof(record.secret));  // Not terminated.
  assert(!policy::valid_record(record));

  // --- Host header (DNS rebinding) --------------------------------------------
  assert(host_allowed("192.168.1.85"));
  assert(host_allowed("192.168.1.85:8080"));
  assert(host_allowed("openquatt.local"));
  assert(host_allowed("OpenQuatt.LOCAL:80"));
  assert(host_allowed("openquatt"));
  assert(host_allowed("[fe80::1]"));
  assert(host_allowed("[fe80::1]:80"));
  assert(!host_allowed("evil.example.com"));
  assert(!host_allowed("openquatt.local.evil.com"));
  assert(!host_allowed(".local"));
  assert(!host_allowed("192.168.1"));
  assert(!host_allowed("192.168.1.85:"));
  assert(!host_allowed("192.168.1.85:80x"));
  assert(!host_allowed("[fe80::1]x"));
  assert(!host_allowed("[]"));
  assert(!host_allowed(""));
  assert(!host_allowed("open quatt"));

  // --- Requests -----------------------------------------------------------------
  char request_data[768];
  policy::Buffer request(request_data, sizeof(request_data));
  assert(policy::build_request(request, policy::kRegister, "cloud.openquatt.nl", "v0.64.0",
                               R"({"firmware_version":"v0.64.0","hardware_profile":"heatpump_controller_q"})"));
  const std::string registration = request.c_str();
  assert(registration.rfind("POST /api/v1/device/registration HTTP/1.1\r\nHost: cloud.openquatt.nl\r\n", 0) == 0);
  assert(registration.find("Authorization") == std::string::npos);
  assert(registration.find("Content-Type: application/json\r\nContent-Length: 73\r\nConnection: close\r\n\r\n{") !=
         std::string::npos);

  policy::Buffer authed(request_data, sizeof(request_data));
  assert(policy::build_request(authed, policy::kUnregister, "cloud.openquatt.nl", "v0.64.0", nullptr,
                               "019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a",
                               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV"));
  const std::string unregister = authed.c_str();
  assert(unregister.rfind("DELETE /api/v1/device/registration HTTP/1.1\r\n", 0) == 0);
  // base64("019b0c5e-...:abc...") starts like this.
  assert(unregister.find("Authorization: Basic MDE5YjBjNWUtN2MxYS03ZDNlLTlmMDAtMmI2ZjFjMGQ0ZTVhOmFi") !=
         std::string::npos);
  assert(unregister.find("Content-Length: 0\r\nConnection: close\r\n\r\n") != std::string::npos);
  assert(unregister.find("Content-Type") == std::string::npos);

  char tiny_data[32];
  policy::Buffer tiny(tiny_data, sizeof(tiny_data));
  assert(!policy::build_request(tiny, policy::kRegister, "cloud.openquatt.nl", "v0.64.0", "{}"));

  char base64_data[16];
  policy::Buffer base64(base64_data, sizeof(base64_data));
  policy::append_base64(base64, reinterpret_cast<const uint8_t*>("Man"), 3);
  policy::append_base64(base64, reinterpret_cast<const uint8_t*>("Ma"), 2);
  policy::append_base64(base64, reinterpret_cast<const uint8_t*>("M"), 1);
  assert(std::string(base64.c_str()) == "TWFuTWE=TQ==");

  // --- Responses ----------------------------------------------------------------
  policy::HttpResponse response;
  std::string plain =
      "HTTP/1.1 201 Created\r\nContent-Type: application/json\r\nContent-Length: 11\r\n\r\n{\"a\":\"bc\"}X";
  assert(parse(plain, response));
  assert(response.status == 201);
  assert(std::string(response.body, response.body_length) == "{\"a\":\"bc\"}X");

  std::string chunked =
      "HTTP/1.1 201 Created\r\nTransfer-Encoding: chunked\r\n\r\n4\r\n{\"a\"\r\n6;ext\r\n:\"bc\"}\r\n0\r\n\r\n";
  assert(parse(chunked, response));
  assert(response.status == 201);
  assert(std::string(response.body, response.body_length) == "{\"a\":\"bc\"}");

  std::string until_close = "HTTP/1.1 204 No Content\r\nServer: x\r\n\r\n";
  assert(parse(until_close, response));
  assert(response.status == 204 && response.body_length == 0);

  // Completeness while reading.
  assert(policy::response_complete(plain.data(), plain.size()));
  assert(!policy::response_complete(plain.data(), plain.size() - 1));
  const std::string chunked_raw =
      "HTTP/1.1 201 Created\r\nTransfer-Encoding: chunked\r\n\r\n4\r\n{\"a\"\r\n6\r\n:\"bc\"}\r\n0\r\n\r\n";
  assert(policy::response_complete(chunked_raw.data(), chunked_raw.size()));
  assert(!policy::response_complete(chunked_raw.data(), chunked_raw.size() - 2));
  const std::string no_content = "HTTP/1.1 204 No Content\r\nServer: x\r\n\r\n";
  assert(policy::response_complete(no_content.data(), no_content.size()));
  const std::string no_length = "HTTP/1.1 200 OK\r\nServer: x\r\n\r\n{}";
  assert(!policy::response_complete(no_length.data(), no_length.size()));  // Wait for close.
  const std::string headers_only = "HTTP/1.1 201 Created\r\nContent-Length: 2\r\n";
  assert(!policy::response_complete(headers_only.data(), headers_only.size()));

  std::string truncated_headers = "HTTP/1.1 201 Created\r\nContent-Length: 5\r\n";
  assert(!parse(truncated_headers, response));
  std::string short_body = "HTTP/1.1 201 Created\r\nContent-Length: 50\r\n\r\n{}";
  assert(!parse(short_body, response));
  std::string bad_chunk = "HTTP/1.1 201 Created\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n";
  assert(!parse(bad_chunk, response));
  std::string chunk_overflow = "HTTP/1.1 201 Created\r\nTransfer-Encoding: chunked\r\n\r\nff\r\n{}\r\n0\r\n\r\n";
  assert(!parse(chunk_overflow, response));
  std::string not_http = "SSH-2.0-OpenSSH\r\n\r\n";
  assert(!parse(not_http, response));

  // --- JSON -----------------------------------------------------------------
  const std::string body = R"({
    "device_id": "019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a",
    "secret": "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV",
    "mqtt": {"host": "mqtt.openquatt.nl", "port": 8883, "username": "x", "topic_prefix": "oq/v1/x"},
    "pairing_code": {"code": "AB23-CD45", "expires_at": "2026-12-09T15:14:05Z"},
    "extra": [{"host": "decoy"}, 1, true, null, -2.5e3]
  })";
  policy::Registration parsed;
  assert(policy::parse_registration(body.data(), body.size(), parsed));
  assert(std::string(parsed.device_id) == "019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a");
  assert(std::string(parsed.secret) == "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV");
  assert(std::string(parsed.mqtt_host) == "mqtt.openquatt.nl");
  assert(parsed.mqtt_port == 8883);
  assert(std::string(parsed.pairing_code) == "AB23-CD45");

  // A nested "host" elsewhere is not the broker host.
  const std::string decoy =
      R"({"device_id":"019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a","secret":"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV","other":{"host":"evil.example.com","port":1},"mqtt":{"port":8883}})";
  assert(!policy::parse_registration(decoy.data(), decoy.size(), parsed));
  assert(parsed.device_id[0] == '\0' && parsed.secret[0] == '\0');  // Wiped on failure.

  const std::string bad_code =
      R"({"device_id":"019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a","secret":"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV","mqtt":{"host":"mqtt.openquatt.nl","port":8883},"pairing_code":{"code":"nope"}})";
  assert(policy::parse_registration(bad_code.data(), bad_code.size(), parsed));
  assert(parsed.pairing_code[0] == '\0');  // Optional; requested again later.

  const std::string escaped =
      R"({"device_id":"019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a","secret":"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMN\"OPQRSTUV","mqtt":{"host":"mqtt.openquatt.nl","port":8883}})";
  assert(!policy::parse_registration(escaped.data(), escaped.size(), parsed));

  const std::string broken = R"({"device_id":"019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a",)";
  assert(!policy::parse_registration(broken.data(), broken.size(), parsed));
  const std::string trailing = R"({"code":"AB23-CD45"} garbage)";
  char code[12];
  assert(!policy::parse_pairing_code(trailing.data(), trailing.size(), code, sizeof(code)));
  const std::string bad_port =
      R"({"device_id":"019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a","secret":"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV","mqtt":{"host":"mqtt.openquatt.nl","port":70000}})";
  assert(!policy::parse_registration(bad_port.data(), bad_port.size(), parsed));

  std::string deep = "{\"a\":";
  for (int index = 0; index < 20; ++index) deep += "[";
  for (int index = 0; index < 20; ++index) deep += "]";
  deep += "}";
  policy::JsonReader deep_reader(deep.data(), deep.size());
  policy::JsonValue value;
  assert(!deep_reader.find("a", value));  // Depth limit.

  const std::string code_body = R"({"code":"ZZ99-AB23","expires_at":"2026-12-09T15:14:05Z"})";
  assert(policy::parse_pairing_code(code_body.data(), code_body.size(), code, sizeof(code)));
  assert(std::string(code) == "ZZ99-AB23");

  // --- Pairing code lifetime ------------------------------------------------
  assert(policy::pair_code_remaining_s(1000U, 1000U) == 570U);
  assert(policy::pair_code_remaining_s(1000U, 1000U + 569000U) == 1U);
  assert(policy::pair_code_remaining_s(1000U, 1000U + 570000U) == 0U);
  assert(policy::pair_code_remaining_s(UINT32_MAX - 1000U, 5000U) == 563U);  // millis() wrap.

  // --- JSON output ------------------------------------------------------------
  char json_data[64];
  policy::Buffer json(json_data, sizeof(json_data));
  policy::append_json_string(json, "a\"b\\c\n");
  assert(std::string(json.c_str()) == R"("a\"b\\c\u000a")");

  // --- Check-in request -------------------------------------------------------
  char head_data[512];
  policy::Buffer head(head_data, sizeof(head_data));
  assert(policy::build_request_head(head, policy::kCheckIn, "cloud.openquatt.nl", "v0.64.0", 42,
                                    "019b0c5e-7c1a-7d3e-9f00-2b6f1c0d4e5a",
                                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUV", true));
  const std::string head_text(head.c_str());
  assert(head_text.rfind("POST /api/v1/device/check-in HTTP/1.1\r\n", 0) == 0);
  assert(head_text.find("Authorization: Basic ") != std::string::npos);
  assert(head_text.find("Content-Type: application/json\r\n") != std::string::npos);
  assert(head_text.find("Content-Length: 42\r\nConnection: keep-alive\r\n\r\n") != std::string::npos);
  assert(head_text.substr(head_text.size() - 4) == "\r\n\r\n");

  std::string keep = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}";
  assert(!policy::response_closes(keep.data(), keep.size()));
  std::string closing = "HTTP/1.1 200 OK\r\nConnection: Close\r\nContent-Length: 2\r\n\r\n{}";
  assert(policy::response_closes(closing.data(), closing.size()));

  // --- State ------------------------------------------------------------------
  assert(policy::heat_pump_defrosting(true, "Heating", false));
  assert(policy::heat_pump_defrosting(true, "Standby", true));
  assert(!policy::heat_pump_defrosting(true, "Cooling", true));
  assert(!policy::heat_pump_defrosting(false, "Defrost", true));

  assert(std::string(policy::mode_name(false, 2, false)) == "standby");
  assert(std::string(policy::mode_name(true, 1, false)) == "idle");
  assert(std::string(policy::mode_name(true, 3, false)) == "heating");
  assert(std::string(policy::mode_name(true, 4, true)) == "defrost");
  assert(std::string(policy::mode_name(true, 5, true)) == "cooling");
  assert(std::string(policy::mode_name(true, 98, false)) == "frost_protection");
  assert(std::string(policy::mode_name(true, 100, false)) == "standby");
  assert(policy::mode_name(true, 7, false) == nullptr);

  // Protocol names for control and installation; anything unexpected becomes null.
  assert(std::string(policy::strategy_name("Power House")) == "power_house");
  assert(std::string(policy::strategy_name("Water Temperature Control (heating curve)")) == "heating_curve");
  assert(policy::strategy_name("Something else") == nullptr && policy::strategy_name(nullptr) == nullptr);
  assert(std::string(policy::boiler_name(0, "OpenTherm")) == "none");
  assert(std::string(policy::boiler_name(1, "OpenTherm")) == "opentherm");
  assert(std::string(policy::boiler_name(1, "R1")) == "relay");
  assert(policy::boiler_name(1, nullptr) == nullptr && policy::boiler_name(1, "R2") == nullptr);
  assert(policy::boiler_name(-1, "R1") == nullptr);
  assert(std::string(policy::connection_name("WiFi")) == "wifi");
  assert(std::string(policy::connection_name("Ethernet")) == "ethernet");
  assert(policy::connection_name("auto") == nullptr && policy::connection_name(nullptr) == nullptr);

  policy::StateSnapshot snapshot;
  snapshot.mode = "heating";
  snapshot.room_temp = 20.44F;
  snapshot.flow_lph = 780.4F;
  snapshot.cop = 4.256F;
  snapshot.boiler_active = 0;
  snapshot.heat_pump_count = 2;
  snapshot.heat_pumps[0].running = 1;
  snapshot.heat_pumps[0].compressor_hz = 48.2F;
  snapshot.heat_pumps[0].defrost = 0;
  snapshot.heat_pumps[0].power_el_w = 820.0F;
  snapshot.heat_pumps[0].power_th_w = 3550.0F;
  snapshot.heat_pumps[0].compressor_hz_demand = 50.4F;
  snapshot.heat_pumps[0].water_in_temp = 30.04F;
  snapshot.heat_pumps[0].water_out_temp = 35.06F;
  snapshot.heat_pumps[0].flow_lph = 780.4F;
  snapshot.heat_pumps[0].outside_temp = 4.94F;
  snapshot.heat_pumps[0].fan_rpm = 512.4F;
  snapshot.heat_pumps[0].condenser_pressure_bar = 24.567F;
  snapshot.heat_pumps[0].evaporator_pressure_bar = 7.891F;
  snapshot.heat_pumps[0].discharge_temp = 70.04F;
  snapshot.heat_pumps[0].suction_temp = 2.36F;
  snapshot.heat_pumps[0].inner_coil_temp = 36.24F;
  snapshot.heat_pumps[0].evaporator_coil_temp = -1.26F;
  snapshot.heat_pumps[0].eev_steps = 312.0F;
  snapshot.heat_pumps[0].four_way_valve = 0;
  snapshot.heat_pumps[0].crankcase_heater = 0;
  snapshot.heat_pumps[0].bottom_plate_heater = 1;
  snapshot.strategy = policy::strategy_name("Power House");
  snapshot.supply_target = 34.56F;
  snapshot.boiler = policy::boiler_name(1, "OpenTherm");
  snapshot.cooling_enabled = 0;
  snapshot.connection = policy::connection_name("WiFi");
  snapshot.wifi_rssi_dbm = -61.4F;
  const policy::Answer answers[2] = {
      {"019b0c61-0000-7000-8000-000000000001", policy::RequestKind::UNSUPPORTED},
      {"019b0c61-0000-7000-8000-000000000002", policy::RequestKind::HISTORY_DAY},
  };
  char check_in_data[4096];
  policy::Buffer check_in(check_in_data, sizeof(check_in_data));
  assert(policy::build_check_in_body(check_in, "v0.64.0", &snapshot, 1765292645, answers, 2, nullptr));
  assert(
      std::string(check_in.c_str()) ==
      R"({"v":1,"fw":"v0.64.0","state":{"v":1,"ts":1765292645,"mode":"heating","room_temp":20.4,)"
      R"("room_setpoint":null,"outside_temp":null,"supply_temp":null,"return_temp":null,"flow_lph":780,)"
      R"("power_el_w":null,"power_th_w":null,"cop":4.26,"boiler_active":false,"silent_active":null,"remote_control":null,)"
      R"("supply_target":34.6,"power_demand_w":null,"installation":{"topology":"duo","boiler":"opentherm",)"
      R"("cooling_enabled":false,"strategy":"power_house","connection":"wifi","wifi_rssi_dbm":-61,)"
      R"("chill_support":null},"chill_help":null,"heat_pumps":[{"id":1,"running":true,"compressor_hz":48,"defrost":false,"power_el_w":820,"power_th_w":3550,)"
      R"("compressor_hz_demand":50,"water_in_temp":30.0,"water_out_temp":35.1,"flow_lph":780,"outside_temp":4.9,)"
      R"("fan_rpm":512,"condenser_pressure_bar":24.57,"evaporator_pressure_bar":7.89,"discharge_temp":70.0,)"
      R"("suction_temp":2.4,"inner_coil_temp":36.2,"evaporator_coil_temp":-1.3,"eev_steps":312,)"
      R"("four_way_valve":false,"crankcase_heater":false,"bottom_plate_heater":true},)"
      R"({"id":2,"running":null,"compressor_hz":null,"defrost":null,"power_el_w":null,"power_th_w":null,)"
      R"("compressor_hz_demand":null,"water_in_temp":null,"water_out_temp":null,"flow_lph":null,)"
      R"("outside_temp":null,"fan_rpm":null,"condenser_pressure_bar":null,"evaporator_pressure_bar":null,)"
      R"("discharge_temp":null,"suction_temp":null,"inner_coil_temp":null,"evaporator_coil_temp":null,)"
      R"("eev_steps":null,"four_way_valve":null,"crankcase_heater":null,"bottom_plate_heater":null}],)"
      R"("chills":[],"incidents_active":null},"responses":[)"
      R"({"v":1,"id":"019b0c61-0000-7000-8000-000000000001","status":"error","reason":"unsupported"},)"
      R"({"v":1,"id":"019b0c61-0000-7000-8000-000000000002","status":"error","reason":"history_unavailable"}]})");

  // Chills: protocol names for what the firmware publishes; anything unexpected becomes null.
  assert(std::string(policy::chill_help_name("alleen chill")) == "chill_only");
  assert(std::string(policy::chill_help_name("met huis")) == "with_house");
  assert(std::string(policy::chill_help_name("geen")) == "none");
  assert(policy::chill_help_name("iets") == nullptr && policy::chill_help_name(nullptr) == nullptr);
  assert(std::string(policy::chill_mode_name(0.0F)) == "off");
  assert(std::string(policy::chill_mode_name(1.0F)) == "cooling");
  assert(std::string(policy::chill_mode_name(2.0F)) == "heating");
  assert(policy::chill_mode_name(3.0F) == nullptr && policy::chill_mode_name(NAN) == nullptr);
  assert(std::string(policy::chill_manual_mode_name("uit")) == "off");
  assert(std::string(policy::chill_manual_mode_name("koelen")) == "cool");
  assert(std::string(policy::chill_manual_mode_name("verwarmen")) == "heat");
  assert(std::string(policy::chill_manual_mode_name("auto")) == "auto");
  assert(policy::chill_manual_mode_name("Auto") == nullptr);
  assert(std::string(policy::chill_fan_name("hoog")) == "high" && policy::chill_fan_name("max") == nullptr);
  assert(std::string(policy::chill_link_name("connected")) == "connected");
  assert(policy::chill_link_name("verbonden") == nullptr && policy::chill_link_name(nullptr) == nullptr);
  assert(std::string(policy::chill_water_tank_name("full")) == "full" && policy::chill_water_tank_name("") == nullptr);
  assert(std::string(policy::chill_attention_name(0)) == "none");
  assert(std::string(policy::chill_attention_name(4)) == "frost_wait");
  assert(std::string(policy::chill_attention_name(6)) == "unit_protection");
  assert(std::string(policy::chill_attention_name(7)) == "other");
  // The label: whole UTF-8 characters only, cut to the room there is.
  char chill_name[policy::kChillNameMax + 1];
  policy::copy_chill_name(chill_name, sizeof(chill_name), "Zolder \xc3\xa9\xc3\xa9n");
  assert(std::string(chill_name) == "Zolder \xc3\xa9\xc3\xa9n");
  policy::copy_chill_name(chill_name, sizeof(chill_name), "123456789012345678901234567");
  assert(std::strlen(chill_name) == policy::kChillNameMax);
  policy::copy_chill_name(chill_name, sizeof(chill_name), "12345678901234567890123\xc3\xa9");
  assert(std::string(chill_name) == "12345678901234567890123");  // The two-byte é no longer fits.
  policy::copy_chill_name(chill_name, sizeof(chill_name),
                          "ab\xff"
                          "cd");
  assert(std::string(chill_name) == "ab");
  policy::copy_chill_name(chill_name, sizeof(chill_name),
                          "ab\xc3"
                          "cd");
  assert(std::string(chill_name) == "ab");
  // Overlong forms, surrogates and code points above U+10FFFF end the name too.
  policy::copy_chill_name(chill_name, sizeof(chill_name),
                          "ab\xed\xa0\x80"
                          "cd");  // Surrogate U+D800.
  assert(std::string(chill_name) == "ab");
  policy::copy_chill_name(chill_name, sizeof(chill_name),
                          "ab\xe0\x80\xaf"
                          "cd");  // Overlong "/".
  assert(std::string(chill_name) == "ab");
  policy::copy_chill_name(chill_name, sizeof(chill_name),
                          "ab\xf0\x80\x80\xaf"
                          "cd");
  assert(std::string(chill_name) == "ab");
  policy::copy_chill_name(chill_name, sizeof(chill_name),
                          "ab\xf4\x90\x80\x80"
                          "cd");  // Above U+10FFFF.
  assert(std::string(chill_name) == "ab");
  policy::copy_chill_name(chill_name, sizeof(chill_name), "\xe2\x82\xac \xf0\x9f\x8f\xa0");  // € and a house.
  assert(std::string(chill_name) == "\xe2\x82\xac \xf0\x9f\x8f\xa0");
  policy::copy_chill_name(chill_name, sizeof(chill_name), nullptr);
  assert(chill_name[0] == '\0');

  policy::StateSnapshot chill_state;
  chill_state.mode = "heating";
  chill_state.heat_pump_count = 1;
  chill_state.chill_support = 1;
  chill_state.chill_help = policy::chill_help_name("alleen chill");
  chill_state.chill_count = 2;
  auto& zolder = chill_state.chills[0];
  zolder.slot = 1;
  policy::copy_chill_name(zolder.name, sizeof(zolder.name), "Zolder \"boven\"");
  zolder.enabled = zolder.commissioned = zolder.running = zolder.flow_ok = 1;
  zolder.fault = zolder.hookup_reversed = 0;
  zolder.link = policy::chill_link_name("connected");
  zolder.mode = policy::chill_mode_name(2.0F);
  zolder.manual_mode = policy::chill_manual_mode_name("auto");
  zolder.setpoint = 22.0F;
  zolder.fan = policy::chill_fan_name("normaal");
  zolder.room_temp = 16.34F;
  zolder.humidity = 54.6F;
  zolder.water_in_temp = 29.04F;
  zolder.water_out_temp = 24.96F;
  zolder.attention = policy::chill_attention_name(0);
  zolder.attention_min = 3;
  zolder.water_tank = policy::chill_water_tank_name("ok");
  zolder.on_mode = policy::chill_manual_mode_name("verwarmen");
  zolder.blocked = policy::chill_blocked_name("water te koud");
  chill_state.remote_control = 1;
  // A paired unit without a label or any reading yet.
  chill_state.chills[1].slot = 2;
  chill_state.chills[1].enabled = 0;
  chill_state.chills[1].commissioned = 0;
  chill_state.chills[1].link = policy::chill_link_name("disabled");
  char chill_data[4096];
  policy::Buffer chill_json(chill_data, sizeof(chill_data));
  policy::append_state(chill_json, chill_state, 1765292645);
  const std::string chill_text(chill_json.c_str());
  assert(chill_text.find(R"("chill_support":true},"chill_help":"chill_only","heat_pumps":[)") != std::string::npos);
  assert(chill_text.find(
             R"("chills":[{"slot":1,"name":"Zolder \"boven\"","enabled":true,"commissioned":true,)"
             R"("link":"connected","mode":"heating","running":true,"manual_mode":"auto","setpoint":22.0,)"
             R"("fan":"normal","room_temp":16.3,"humidity":55,"water_in_temp":29.0,"water_out_temp":25.0,)"
             R"("flow_ok":true,"fault":false,"attention":"none","attention_min":3,"water_tank":"ok",)"
             R"("hookup_reversed":false,"on_mode":"heat","blocked":"water_too_cold"},)"
             R"({"slot":2,"name":null,"enabled":false,"commissioned":false,"link":"disabled","mode":null,)"
             R"("running":null,"manual_mode":null,"setpoint":null,"fan":null,"room_temp":null,"humidity":null,)"
             R"("water_in_temp":null,"water_out_temp":null,"flow_ok":null,"fault":null,"attention":null,)"
             R"("attention_min":null,"water_tank":null,"hookup_reversed":null,"on_mode":null,"blocked":null}],)"
             R"("incidents_active":null})") != std::string::npos);
  assert(chill_text.find(R"(,"remote_control":true,)") != std::string::npos);
  assert(std::strcmp(policy::chill_blocked_name("geen"), "none") == 0);
  assert(std::strcmp(policy::chill_blocked_name("niet in bedrijf gesteld"), "not_commissioned") == 0);
  assert(std::strcmp(policy::chill_blocked_name("storing"), "fault") == 0);
  assert(std::strcmp(policy::chill_blocked_name("water te warm"), "water_too_warm") == 0);
  assert(std::strcmp(policy::chill_blocked_name("geen watertemp"), "water_unknown") == 0);
  assert(policy::chill_blocked_name("iets anders") == nullptr && policy::chill_blocked_name(nullptr) == nullptr);

  char small_data[64];
  policy::Buffer small(small_data, sizeof(small_data));
  assert(!policy::build_check_in_body(small, "v0.64.0", &snapshot, 1765292645, nullptr, 0, nullptr));

  char heartbeat_data[64];
  policy::Buffer heartbeat(heartbeat_data, sizeof(heartbeat_data));
  assert(policy::build_check_in_body(heartbeat, "v0.64.0", nullptr, 0, nullptr, 0, nullptr));
  assert(std::string(heartbeat.c_str()) == R"({"v":1,"fw":"v0.64.0"})");

  // --- Incidents ------------------------------------------------------------------
  policy::IncidentList before{};
  policy::IncidentList after{};
  policy::IncidentQueue queue{};
  policy::clear_incidents(before);
  policy::clear_incidents(after);
  policy::add_incident(before, "low_flow", 1, policy::IncidentSeverity::WARNING);
  policy::add_incident(before, "hp_link_loss", 2, policy::IncidentSeverity::CRITICAL);
  // The same key on the same heat pump counts once; empty keys and unknown heat pumps are skipped.
  policy::add_incident(before, "low_flow", 1, policy::IncidentSeverity::WARNING);
  policy::add_incident(before, "", 1, policy::IncidentSeverity::INFO);
  policy::add_incident(before, "eeprom", 3, policy::IncidentSeverity::CRITICAL);
  assert(before.count == 2 && before.complete);
  policy::add_incident(after, "low_flow", 1, policy::IncidentSeverity::WARNING);
  policy::add_incident(after, "low_flow", 2, policy::IncidentSeverity::WARNING);
  // What cleared goes first, then what started.
  assert(policy::queue_incident_changes(before, after, 1765292645, queue) == 2);
  assert(queue.count == 2);
  assert(std::strcmp(queue.items[0].incident.key, "hp_link_loss") == 0 && !queue.items[0].active);
  assert(queue.items[1].incident.hp == 2 && queue.items[1].active && queue.items[1].sequence == 2);
  assert(policy::queue_incident_changes(after, after, 1765292650, queue) == 0);

  // An incomplete list resolves nothing: what is missing may only not have fit.
  policy::IncidentList full{};
  policy::clear_incidents(full);
  static const char* const keys[] = {"k00", "k01", "k02", "k03", "k04", "k05", "k06", "k07", "k08",
                                     "k09", "k10", "k11", "k12", "k13", "k14", "k15", "k16", "k17",
                                     "k18", "k19", "k20", "k21", "k22", "k23", "k24", "k25"};
  for (const char* key : keys) policy::add_incident(full, key, 1, policy::IncidentSeverity::INFO);
  assert(full.count == policy::kIncidentsMax && !full.complete);
  policy::IncidentQueue incomplete_queue{};
  assert(policy::queue_incident_changes(after, full, 0, incomplete_queue) == policy::kIncidentsMax);
  for (uint8_t index = 0; index < incomplete_queue.count; ++index) assert(incomplete_queue.items[index].active);

  // A full queue keeps the newest changes; delivered ones are dropped by sequence.
  policy::IncidentQueue overflow{};
  for (int round = 0; round < 20; ++round) {
    policy::push_incident_change(overflow, before.items[0], round % 2 == 0, 1765292645 + round);
  }
  assert(overflow.count == policy::kIncidentQueueMax);
  assert(overflow.items[0].sequence == 5 && overflow.items[policy::kIncidentQueueMax - 1].sequence == 20);
  policy::drop_incident_changes(overflow, 8);
  assert(overflow.count == 12 && overflow.items[0].sequence == 9);
  policy::drop_incident_changes(overflow, 0);
  assert(overflow.count == 12);
  policy::drop_incident_changes(overflow, 20);
  assert(overflow.count == 0);

  // Changes and the current list ride along as events; a change without a clock has no ts.
  queue.items[1].ts = 0;
  const policy::IncidentReport report{queue.items, queue.count, &after};
  char incidents_data[1024];
  policy::Buffer incidents_json(incidents_data, sizeof(incidents_data));
  assert(policy::build_check_in_body(incidents_json, "v0.64.0", nullptr, 1765292660, nullptr, 0, nullptr, &report));
  assert(
      std::string(incidents_json.c_str()) ==
      R"({"v":1,"fw":"v0.64.0","events":[)"
      R"({"v":1,"ts":1765292645,"type":"incident","id":"hp_link_loss","severity":"critical","hp":2,"state":"resolved"},)"
      R"({"v":1,"type":"incident","id":"low_flow","severity":"warning","hp":2,"state":"active"},)"
      R"({"v":1,"ts":1765292660,"type":"incidents","active":[)"
      R"({"id":"low_flow","severity":"warning","hp":1},{"id":"low_flow","severity":"warning","hp":2}]}]})");
  // Without changes the list still goes; an empty report adds nothing.
  policy::IncidentList none{};
  policy::clear_incidents(none);
  const policy::IncidentReport list_only{queue.items, 0, &none};
  policy::Buffer list_json(incidents_data, sizeof(incidents_data));
  assert(policy::build_check_in_body(list_json, "v0.64.0", nullptr, 1765292660, nullptr, 0, nullptr, &list_only));
  assert(std::string(list_json.c_str()) ==
         R"({"v":1,"fw":"v0.64.0","events":[{"v":1,"ts":1765292660,"type":"incidents","active":[]}]})");
  // Heat pump 0 is the installation as a whole, apart from the same key on a heat pump.
  policy::IncidentList installation{};
  policy::clear_incidents(installation);
  policy::add_incident(installation, "installation.pt1000_read_problem", 0, policy::IncidentSeverity::CRITICAL);
  policy::add_incident(installation, "installation.pt1000_read_problem", 0, policy::IncidentSeverity::CRITICAL);
  policy::add_incident(installation, "installation.pt1000_read_problem", 1, policy::IncidentSeverity::CRITICAL);
  assert(installation.count == 2 && installation.complete);
  policy::IncidentQueue installation_queue{};
  assert(policy::queue_incident_changes(none, installation, 1765292660, installation_queue) == 2);
  const policy::IncidentReport installation_report{installation_queue.items, 1, &installation};
  policy::Buffer installation_json(incidents_data, sizeof(incidents_data));
  assert(policy::build_check_in_body(installation_json, "v0.66.0", nullptr, 1765292660, nullptr, 0, nullptr,
                                     &installation_report));
  assert(std::string(installation_json.c_str()) ==
         R"({"v":1,"fw":"v0.66.0","events":[)"
         R"({"v":1,"ts":1765292660,"type":"incident","id":"installation.pt1000_read_problem","severity":"critical",)"
         R"("hp":0,"state":"active"},)"
         R"({"v":1,"ts":1765292660,"type":"incidents","active":[)"
         R"({"id":"installation.pt1000_read_problem","severity":"critical","hp":0},)"
         R"({"id":"installation.pt1000_read_problem","severity":"critical","hp":1}]}]})");
  // --- Chill problems -------------------------------------------------------------
  {
    // The same choice as the web app's card (getChillTrouble in features/chill-trouble.js).
    struct Case {
      const char* link;
      int8_t fault;
      const char* attention;
      int32_t minutes;
      const char* mode;
      const char* expected;
    };
    static const Case cases[] = {
        {"connected", 0, "none", -1, "heating", ""},
        {"connecting", 0, nullptr, -1, "off", "chill_1.no_contact:critical"},
        {"waiting", 0, nullptr, -1, "off", "chill_1.no_contact:critical"},
        {nullptr, 0, nullptr, -1, "off", "chill_1.no_contact:critical"},
        {"auth_failed", 0, nullptr, -1, "off", "chill_1.pairing_mismatch:critical"},
        {"connected", 1, "unit_silent", 2, "off", "chill_1.unit_silent:critical"},
        {"connected", 1, "unit_fault", 2, "off", "chill_1.unit_fault:critical"},
        {"connected", 1, "unit_locked", 2, "off", "chill_1.unit_locked:critical"},
        {"connected", 1, "frost_wait", 14, "off", "chill_1.frost_wait:warning"},
        {"connected", 1, "frost_wait", -1, "off", "chill_1.frost_wait:warning"},
        {"connected", 1, "frost_wait", 15, "off", "chill_1.frost_wait_long:critical"},
        {"connected", 1, "frost_pause", 2, "off", "chill_1.frost_pause:critical"},
        // A fault without a reason (older controller), or with one that does not explain it.
        {"connected", 1, nullptr, -1, "off", "chill_1.unit_fault:critical"},
        {"connected", 1, "none", -1, "off", "chill_1.unit_fault:critical"},
        {"connected", 1, "unit_protection", 2, "off", "chill_1.unit_fault:critical"},
        {"connected", 1, "other", 2, "off", "chill_1.unit_fault:critical"},
        // A protection is no fault: only when it keeps a unit that was asked to run from starting.
        {"connected", 0, "unit_protection", 14, "cooling", ""},
        {"connected", 0, "unit_protection", 15, "off", ""},
        {"connected", 0, "unit_protection", 15, nullptr, ""},
        {"connected", 0, "unit_protection", 15, "cooling", "chill_1.protection_long:warning"},
        {"connected", 0, "unit_protection", 15, "heating", "chill_1.protection_long:warning"},
    };
    for (const auto& item : cases) {
      auto chill = healthy_chill();
      chill.link = item.link;
      chill.fault = item.fault;
      chill.attention = item.attention;
      chill.attention_min = item.minutes;
      chill.mode = item.mode;
      assert(lasting_chill_incidents(chill) == item.expected);
    }
    auto tank = healthy_chill();
    tank.water_tank = "half";
    assert(lasting_chill_incidents(tank).empty());
    tank.water_tank = "full";
    assert(lasting_chill_incidents(tank) == "chill_1.water_tank_full:critical");
    tank.water_tank = "missing";
    tank.hookup_reversed = 1;
    tank.slot = 2;
    assert(lasting_chill_incidents(tank) == "chill_2.water_tank_missing:warning chill_2.hookup_reversed:warning");
    tank.slot = 3;  // No such slot.
    assert(lasting_chill_incidents(tank).empty());

    // Emptying the tank is no incident and ends the one for a full tank; forgetting to put it back is one.
    policy::ChillProblemMemory emptying;
    auto filled = healthy_chill();
    filled.water_tank = "full";
    chill_incidents(filled, emptying, 0);
    assert(chill_incidents(filled, emptying, 30000) == "chill_1.water_tank_full:critical");
    auto taken_out = healthy_chill();
    taken_out.water_tank = "missing";
    chill_incidents(taken_out, emptying, 40000);
    assert(chill_incidents(taken_out, emptying, 160000) == "chill_1.water_tank_full:critical");
    chill_incidents(healthy_chill(), emptying, 170000);
    assert(chill_incidents(healthy_chill(), emptying, 200000).empty());
    chill_incidents(taken_out, emptying, 210000);
    assert(chill_incidents(taken_out, emptying, 509999).empty());
    assert(chill_incidents(taken_out, emptying, 510000) == "chill_1.water_tank_missing:warning");

    // A short link loss is no incident, a lasting one is. A tank that was full still is.
    policy::ChillProblemMemory memory;
    auto full = healthy_chill();
    full.water_tank = "full";
    chill_incidents(full, memory, 0);
    assert(chill_incidents(full, memory, 30000) == "chill_1.water_tank_full:critical");
    auto lost = healthy_chill();
    lost.link = "waiting";
    lost.water_tank = "unknown";
    assert(chill_incidents(lost, memory, 40000) == "chill_1.water_tank_full:critical");
    assert(chill_incidents(lost, memory, 339999) == "chill_1.water_tank_full:critical");
    assert(chill_incidents(full, memory, 340000) == "chill_1.water_tank_full:critical");
    chill_incidents(lost, memory, 350000);
    assert(chill_incidents(lost, memory, 650000) == "chill_1.no_contact:critical chill_1.water_tank_full:critical");
    // Back again: the problems clear once that lasted too.
    assert(chill_incidents(healthy_chill(), memory, 660000) ==
           "chill_1.no_contact:critical chill_1.water_tank_full:critical");
    assert(chill_incidents(healthy_chill(), memory, 690000).empty());
    // A fault whose reason arrives a little later is never reported as an unexplained one.
    auto fault = healthy_chill();
    fault.fault = 1;
    assert(chill_incidents(fault, memory, 700000).empty());
    fault.attention = "frost_wait";
    fault.attention_min = 0;
    assert(chill_incidents(fault, memory, 702000).empty());
    assert(chill_incidents(fault, memory, 731999).empty());
    assert(chill_incidents(fault, memory, 732000) == "chill_1.frost_wait:warning");

    // An older controller gives no reason: a short frost protection there is no incident, a lasting fault is.
    policy::ChillProblemMemory older;
    auto unexplained = healthy_chill();
    unexplained.attention = nullptr;
    chill_incidents(unexplained, older, 0);
    assert(chill_incidents(unexplained, older, 30000).empty());
    unexplained.fault = 1;
    chill_incidents(unexplained, older, 40000);
    assert(chill_incidents(unexplained, older, 339999).empty());
    assert(chill_incidents(unexplained, older, 340000) == "chill_1.unit_fault:critical");

    // Without a network of its own OpenQuatt hears no Chill: no problem, and what was current stays.
    policy::ChillProblemMemory offline;
    chill_incidents(full, offline, 0);
    assert(chill_incidents(full, offline, 30000) == "chill_1.water_tank_full:critical");
    chill_incidents(lost, offline, 40000);
    for (uint32_t now = 50000; now <= 2000000; now += 50000)
      assert(chill_incidents(lost, offline, now, false) == "chill_1.water_tank_full:critical");
    assert(chill_incidents(lost, offline, 2001000) == "chill_1.water_tank_full:critical");
    assert(chill_incidents(lost, offline, 2300999) == "chill_1.water_tank_full:critical");
    assert(chill_incidents(lost, offline, 2301000) == "chill_1.no_contact:critical chill_1.water_tank_full:critical");
    policy::ChillProblemMemory late_network;
    assert(chill_incidents(lost, late_network, 0, false) == "?");
    assert(chill_incidents(lost, late_network, 900000, false) == "?");
    assert(chill_incidents(lost, late_network, 901000) == "?");
    assert(chill_incidents(healthy_chill(), late_network, 905000) == "?");
    assert(chill_incidents(healthy_chill(), late_network, 935000).empty());

    // A Chill that keeps coming and going after boot holds the list back for six minutes at most.
    policy::ChillProblemMemory flapping;
    for (uint32_t now = 0; now < policy::kChillSettleMaxMs; now += 20000)
      assert(chill_incidents(now % 40000 == 0 ? lost : healthy_chill(), flapping, now) == "?");
    assert(chill_incidents(lost, flapping, policy::kChillSettleMaxMs).empty());

    // After boot the list is incomplete until the first value lasted, so the cloud resolves nothing yet;
    // also when the clock of the controller wraps meanwhile.
    policy::ChillProblemMemory boot;
    const uint32_t start = 0xFFFFF000U;
    assert(chill_incidents(lost, boot, start) == "?");
    assert(chill_incidents(healthy_chill(), boot, start + 5000U) == "?");
    assert(chill_incidents(healthy_chill(), boot, start + 34999U) == "?");
    assert(chill_incidents(healthy_chill(), boot, start + 35000U).empty());
    policy::ChillProblemMemory unreachable;
    chill_incidents(lost, unreachable, 0);
    assert(chill_incidents(lost, unreachable, policy::kChillLongHoldMs - 1U) == "?");
    assert(chill_incidents(lost, unreachable, policy::kChillLongHoldMs) == "chill_1.no_contact:critical");

    // The same for a tank that was already out before the restart, although the Chill itself is fine.
    policy::ChillProblemMemory tank_out;
    chill_incidents(taken_out, tank_out, 0);
    assert(chill_incidents(taken_out, tank_out, 30000) == "?");
    assert(chill_incidents(taken_out, tank_out, 299999) == "?");
    assert(chill_incidents(taken_out, tank_out, 300000) == "chill_1.water_tank_missing:warning");

    // Switching the Chill off ends its problems at once and never holds the list back. The same for one
    // that is not commissioned, an empty slot and Chill support that is off.
    lost.enabled = 0;
    assert(chill_incidents(lost, unreachable, 400000).empty());
    lost.enabled = 1;
    assert(chill_incidents(lost, unreachable, 401000).empty());
    auto unused = lost;
    for (int round = 0; round < 4; ++round) {
      unused = lost;
      if (round == 0) unused.enabled = 0;
      if (round == 1) unused.commissioned = 0;
      if (round == 2) unused.link = "unpaired";
      if (round == 3) unused.link = "disabled";
      policy::ChillProblemMemory fresh;
      assert(chill_incidents(unused, fresh, 0).empty());
      assert(chill_incidents(unused, fresh, 900000).empty());
    }
  }

  const policy::IncidentReport empty{queue.items, 0, nullptr};
  policy::Buffer empty_json(incidents_data, sizeof(incidents_data));
  assert(policy::build_check_in_body(empty_json, "v0.64.0", nullptr, 0, nullptr, 0, nullptr, &empty));
  assert(std::string(empty_json.c_str()) == R"({"v":1,"fw":"v0.64.0"})");
  // At most four changes per check-in.
  policy::IncidentQueue six{};
  for (int round = 0; round < 6; ++round) policy::push_incident_change(six, before.items[0], true, 0);
  const policy::IncidentReport capped{six.items, six.count, nullptr};
  policy::Buffer capped_json(incidents_data, sizeof(incidents_data));
  assert(policy::build_check_in_body(capped_json, "v0.64.0", nullptr, 0, nullptr, 0, nullptr, &capped));
  size_t change_events = 0;
  for (const char* cursor = capped_json.c_str(); (cursor = std::strstr(cursor, R"("type":"incident",)")) != nullptr;
       ++cursor)
    ++change_events;
  assert(change_events == policy::kIncidentChangesPerCheckIn);
  // The state reports the count of current incidents.
  snapshot.incidents_active = 2;
  policy::Buffer counted(check_in_data, sizeof(check_in_data));
  assert(policy::build_check_in_body(counted, "v0.64.0", &snapshot, 1765292645, nullptr, 0, nullptr));
  assert(std::strstr(counted.c_str(), R"("incidents_active":2})") != nullptr);

  // --- Check-in reply -----------------------------------------------------------
  policy::CheckInReply reply;
  const std::string quiet = R"({"v":1,"requests":[],"next_check_in_s":30})";
  assert(policy::parse_check_in_reply(quiet.data(), quiet.size(), reply));
  assert(reply.next_check_in_s == 30 && reply.new_secret[0] == '\0' && reply.request_count == 0);

  const std::string busy =
      R"({"v":1,"requests":[)"
      R"({"v":1,"ts":1,"exp":2,"id":"019b0c61-0000-7000-8000-00000000000a","type":"rotate_secret",)"
      R"("params":{"secret":"ZYXWVUTSRQPONMLKJIHGFEDCBAzyxwvutsrqponmlkjihgfe"}},)"
      R"({"v":1,"ts":1,"exp":2,"id":"019b0c61-0000-7000-8000-00000000000b","type":"history",)"
      R"("params":{"range":"day","tz":"Europe/Amsterdam"}},)"
      R"({"v":1,"id":"NOT-A-UUID","type":"history"},"junk"],"next_check_in_s":5})";
  assert(policy::parse_check_in_reply(busy.data(), busy.size(), reply));
  assert(reply.next_check_in_s == 5);
  assert(std::string(reply.new_secret) == "ZYXWVUTSRQPONMLKJIHGFEDCBAzyxwvutsrqponmlkjihgfe");
  for (size_t index = std::strlen(reply.new_secret); index < sizeof(reply.new_secret); ++index) {
    assert(reply.new_secret[index] == '\0');  // A copied record must pass valid_record.
  }
  policy::Record rotated = valid_record();
  std::memcpy(rotated.secret, reply.new_secret, sizeof(rotated.secret));
  assert(policy::valid_record(rotated));
  assert(reply.request_count == 1);
  assert(std::string(reply.requests[0].id) == "019b0c61-0000-7000-8000-00000000000b");
  assert(reply.requests[0].kind == policy::RequestKind::HISTORY_DAY);

  const std::string kinds =
      R"({"requests":[{"id":"019b0c61-0000-7000-8000-00000000000c","type":"history","params":{"range":"week"}},)"
      R"({"id":"019b0c61-0000-7000-8000-00000000000d","type":"history","params":{"range":"year"}},)"
      R"({"id":"019b0c61-0000-7000-8000-00000000000e","type":"diagnostics"}]})";
  assert(policy::parse_check_in_reply(kinds.data(), kinds.size(), reply));
  assert(reply.request_count == 3);
  assert(reply.requests[0].kind == policy::RequestKind::HISTORY_WEEK);
  assert(reply.requests[1].kind == policy::RequestKind::UNSUPPORTED);
  assert(reply.requests[2].kind == policy::RequestKind::UNSUPPORTED);

  const std::string bad_secret =
      R"({"requests":[{"type":"rotate_secret","params":{"secret":"has space in it which is not allowed at all"}}],)"
      R"("next_check_in_s":1})";
  assert(policy::parse_check_in_reply(bad_secret.data(), bad_secret.size(), reply));
  assert(reply.new_secret[0] == '\0');
  assert(reply.next_check_in_s == policy::kCheckInMinS);

  // Commands: a cloud without them sends none (above); an unknown or unreadable one stays, to be
  // rejected; one without a usable ID cannot be answered and is skipped.
  assert(reply.command_count == 0);
  const std::string commands =
      R"({"v":1,"requests":[],"commands":[)"
      R"({"v":1,"id":"019b0c61-0000-7000-8000-000000000021","type":"set_chill",)"
      R"("params":{"slot":2,"mode":"on","setpoint":21.5},"exp":1765292700},)"
      R"({"v":1,"id":"NOT-A-UUID","type":"set_chill","params":{"slot":1,"mode":"off"},"exp":1765292700},)"
      R"({"v":1,"id":"019b0c61-0000-7000-8000-000000000022","type":"set_silent_mode","params":{},"exp":1765292700},)"
      R"({"v":1,"id":"019b0c61-0000-7000-8000-000000000023","type":"set_chill","params":{"slot":1,"mode":"boost"},)"
      R"("exp":1765292700}],"next_check_in_s":5})";
  assert(policy::parse_check_in_reply(commands.data(), commands.size(), reply));
  assert(reply.next_check_in_s == 5 && reply.request_count == 0 && reply.command_count == 3);
  assert(std::strcmp(reply.commands[0].id, "019b0c61-0000-7000-8000-000000000021") == 0);
  assert(reply.commands[0].kind == policy::CommandKind::SET_CHILL && reply.commands[0].expires_at == 1765292700);
  assert(reply.commands[0].chill.slot == 2 && reply.commands[0].chill.mode == policy::ChillCommandMode::ON);
  assert(reply.commands[0].chill.setpoint == 21.5F);
  assert(reply.commands[1].kind == policy::CommandKind::UNSUPPORTED);
  assert(reply.commands[2].kind == policy::CommandKind::INVALID);
  // The switch decides first, then the type, the values and the time.
  const auto refusal = [](const char* reason, const char* expected) {
    return reason != nullptr && std::strcmp(reason, expected) == 0;
  };
  assert(policy::command_refusal(reply.commands[0], true, 1765292700) == nullptr);
  assert(refusal(policy::command_refusal(reply.commands[0], true, 1765292701), "expired"));
  for (const auto& command : {reply.commands[0], reply.commands[1], reply.commands[2]}) {
    assert(refusal(policy::command_refusal(command, false, 1765292645), "remote_control_off"));
  }
  assert(refusal(policy::command_refusal(reply.commands[1], true, 1765292645), "unsupported"));
  assert(refusal(policy::command_refusal(reply.commands[2], true, 1765292645), "invalid"));
  for (const char* params :
       {R"({"slot":0,"mode":"off"})", R"({"slot":1.5,"mode":"off"})", R"({"slot":256,"mode":"off"})",
        R"({"slot":"1","mode":"off"})", R"({"mode":"off"})", R"({"slot":1})", R"({"slot":1,"mode":null})",
        R"({"slot":1,"setpoint":"20"})", R"({"slot":1,"setpoint":-20})", R"({"slot":1,"setpoint":2e1})",
        R"({"slot":1,"mode":"off","setpoint":null})"}) {
    const std::string bad = std::string(R"({"requests":[],"commands":[{"id":"019b0c61-0000-7000-8000-000000000024",)") +
                            R"("type":"set_chill","exp":1765292700,"params":)" + params + "}]}";
    assert(policy::parse_check_in_reply(bad.data(), bad.size(), reply));
    assert(reply.command_count == 1 && reply.commands[0].kind == policy::CommandKind::INVALID);
  }
  // No expiry is unreadable too: such a command could still act much later.
  const std::string timeless = R"({"requests":[],"commands":[{"id":"019b0c61-0000-7000-8000-000000000024",)"
                               R"("type":"set_chill","params":{"slot":1,"mode":"heat"}}]})";
  assert(policy::parse_check_in_reply(timeless.data(), timeless.size(), reply));
  assert(reply.commands[0].kind == policy::CommandKind::INVALID);

  // What the installation refuses, checked before anything changes.
  policy::ChillCommand chill_command;
  chill_command.slot = 1;
  chill_command.mode = policy::ChillCommandMode::HEAT;
  policy::ChillTarget target;
  target.setpoint_min = 16.0F;
  target.setpoint_max = 31.0F;
  target.setpoint_step = 0.5F;
  assert(refusal(policy::chill_command_refusal(chill_command, target), "unknown_chill"));
  target.paired = true;
  assert(refusal(policy::chill_command_refusal(chill_command, target), "chill_off"));
  target.active = true;
  assert(refusal(policy::chill_command_refusal(chill_command, target), "not_commissioned"));
  target.commissioned = true;
  assert(policy::chill_command_refusal(chill_command, target) == nullptr);
  for (const float value : {16.0F, 16.5F, 21.5F, 31.0F}) {
    chill_command.setpoint = value;
    assert(policy::chill_command_refusal(chill_command, target) == nullptr);
  }
  for (const float value : {0.0F, 15.5F, 20.3F, 31.5F, 100.0F}) {
    chill_command.setpoint = value;
    assert(refusal(policy::chill_command_refusal(chill_command, target), "out_of_range"));
  }
  chill_command.setpoint = 20.0F;
  assert(refusal(policy::chill_command_refusal(chill_command, policy::ChillTarget{true, true, true}), "out_of_range"));

  // The manual mode per command. "on" acts like the button on the Chill: only from "uit".
  using Mode = policy::ChillCommandMode;
  assert(policy::chill_command_option(Mode::KEEP, "uit", "koelen") == nullptr);
  assert(refusal(policy::chill_command_option(Mode::AUTO, "uit", "koelen"), "auto"));
  assert(refusal(policy::chill_command_option(Mode::OFF, "auto", "koelen"), "uit"));
  assert(refusal(policy::chill_command_option(Mode::COOL, "uit", "verwarmen"), "koelen"));
  assert(refusal(policy::chill_command_option(Mode::HEAT, "koelen", "koelen"), "verwarmen"));
  assert(refusal(policy::chill_command_option(Mode::ON, "uit", "koelen"), "koelen"));
  assert(refusal(policy::chill_command_option(Mode::ON, "uit", "verwarmen"), "verwarmen"));
  assert(refusal(policy::chill_command_option(Mode::ON, "uit", nullptr), "auto"));
  assert(policy::chill_command_option(Mode::ON, "auto", "koelen") == nullptr);
  assert(policy::chill_command_option(Mode::ON, "verwarmen", "koelen") == nullptr);

  // Results: at most a few per check-in, dropped once sent; the oldest makes room.
  policy::CommandResults results;
  policy::push_command_result(results, "019b0c61-0000-7000-8000-000000000021", nullptr);
  policy::push_command_result(results, "019b0c61-0000-7000-8000-000000000022", "unsupported");
  char results_data[512];
  policy::Buffer results_json(results_data, sizeof(results_data));
  assert(policy::build_check_in_body(results_json, "v0.68.0", nullptr, 0, nullptr, 0, nullptr, nullptr, &results));
  assert(std::string(results_json.c_str()) ==
         R"({"v":1,"fw":"v0.68.0","command_results":[)"
         R"({"v":1,"id":"019b0c61-0000-7000-8000-000000000021","status":"applied"},)"
         R"({"v":1,"id":"019b0c61-0000-7000-8000-000000000022","status":"rejected","reason":"unsupported"}]})");
  policy::drop_command_results(results, 1);
  assert(results.count == 1 && std::strcmp(results.items[0].reason, "unsupported") == 0);
  policy::drop_command_results(results, 4);
  assert(results.count == 0);
  for (int index = 0; index < 9; ++index) {
    policy::push_command_result(results, "019b0c61-0000-7000-8000-000000000021", index == 8 ? "expired" : nullptr);
  }
  assert(results.count == policy::kMaxCommandResults && results.items[7].reason != nullptr);

  // A record from before the switch reads as off: the byte was reserved and zero.
  policy::Record old_record = valid_record();
  assert(old_record.remote_control == 0 && policy::valid_record(old_record));
  static_assert(sizeof(policy::Record) == 188);

  const std::string slow = R"({"requests":[],"next_check_in_s":99999})";
  assert(policy::parse_check_in_reply(slow.data(), slow.size(), reply));
  assert(reply.next_check_in_s == policy::kCheckInMaxS);

  const std::string no_requests = R"({"next_check_in_s":30})";
  assert(!policy::parse_check_in_reply(no_requests.data(), no_requests.size(), reply));

  std::string many = R"({"requests":[)";
  for (int index = 0; index < 12; ++index) {
    char item[96];
    std::snprintf(item, sizeof(item), R"(%s{"id":"019b0c61-0000-7000-8000-%012d","type":"history"})",
                  index == 0 ? "" : ",", index);
    many += item;
  }
  many += "]}";
  assert(policy::parse_check_in_reply(many.data(), many.size(), reply));
  assert(reply.request_count == policy::kMaxAnswers);
  assert(reply.next_check_in_s == policy::kCheckInDefaultS);

  // --- History --------------------------------------------------------------------
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
  static policy::HistorySnapshot history;

  // Local times without mktime.
  assert(policy::days_from_civil(1970, 1, 1) == 0 && policy::days_from_civil(2026, 12, 10) == 20797);
  int64_t moment = 0;
  assert(policy::local_hour_start(20261210, 0, 1796860800, moment) && moment == 1796857200);  // 23:00 UTC.
  assert(policy::local_hour_start(20260701, 0, 1796860800, moment) && moment == 1782856800);  // Summer: 22:00 UTC.
  assert(!policy::local_hour_start(20270328, 2, 1806192000, moment));                         // Skipped in spring.

  // The day is today from local midnight, like the web app: at 14:20 local (13:20 UTC) the hours
  // 00:00-14:00 local, and the 15 min blocks up to the current one.
  const int64_t midnight_utc = 1796860800;  // 2026-12-10 00:00 UTC.
  const int64_t now = midnight_utc + 13 * 3600 + 20 * 60;
  const int64_t local_midnight = midnight_utc - 3600;  // 2026-12-10 00:00 local.
  assert(policy::local_date_key(now) == 20261210);
  policy::begin_history(history, false, now);
  assert(history.from == local_midnight && history.to == now);
  assert(history.first_date_key == 20261210);
  assert(history.energy_count == 15 && history.power_count == 58 && history.cop_count == 15);
  policy::add_history_hour(history, 20261210, 0, 500, 0, 2000, 0);     // First block: 00:00 local.
  policy::add_history_hour(history, 20261210, 14, 400, 0, 1600, 100);  // Current hour, last block.
  policy::add_history_hour(history, 20261210, 14, 450, 0, 1800, 100);  // A newer read replaces it.
  policy::add_history_hour(history, 20261209, 23, 999, 0, 999, 0);     // Yesterday.
  policy::add_history_hour(history, 20261210, 12, 100, 100, 0, 0);     // Cooling only: no COP.
  policy::finish_history(history);
  assert(std::fabs(history.energy_el[0] - 0.5F) < 1e-6F && std::fabs(history.energy_th[0] - 2.0F) < 1e-6F);
  assert(std::fabs(history.energy_el[14] - 0.45F) < 1e-6F && std::fabs(history.energy_boiler[14] - 0.1F) < 1e-6F);
  assert(std::fabs(history.cop[0] - 4.0F) < 1e-6F);
  assert(std::isnan(history.cop[1]) && std::isnan(history.cop[12]));
  history.power_el[0] = 820.4F;
  history.power_th[0] = 3550.0F;

  char history_data[4096];
  policy::Buffer history_json(history_data, sizeof(history_data));
  const policy::Answer day_answer[1] = {{"019b0c61-0000-7000-8000-00000000000f", policy::RequestKind::HISTORY_DAY}};
  assert(policy::build_check_in_body(history_json, "v0.64.0", nullptr, 0, day_answer, 1, &history));
  const std::string history_text(history_json.c_str());
  char expected[160];
  std::snprintf(expected, sizeof(expected), R"("status":"ok","data":{"range":"day","from":%lld,"to":%lld,)",
                static_cast<long long>(local_midnight), static_cast<long long>(now));
  assert(history_text.find(expected) != std::string::npos);
  std::snprintf(expected, sizeof(expected), R"("power":{"start":%lld,"step":900,"el":[820,null,)",
                static_cast<long long>(local_midnight));
  assert(history_text.find(expected) != std::string::npos);
  std::snprintf(expected, sizeof(expected), R"("energy":{"start":%lld,"step":3600,"el":[0.500,0.000,)",
                static_cast<long long>(local_midnight));
  assert(history_text.find(expected) != std::string::npos);
  assert(history_text.find(R"(,"boiler":[0.000,)") != std::string::npos);
  std::snprintf(expected, sizeof(expected), R"("cop":{"start":%lld,"step":3600,"values":[4.00,null,)",
                static_cast<long long>(local_midnight));
  assert(history_text.find(expected) != std::string::npos);
  assert(history_text.size() < 2600);  // Leaves room for the state in one check-in body.

  // Week: this week from Monday 00:00 local, like the web app; energy per day, COP per 6 h. The
  // blocks cover Monday to Sunday and the days still to come stay empty. 10 December is a Thursday.
  policy::begin_history(history, true, now);
  assert(history.first_date_key == 20261207);
  assert(history.from == 1796598000);          // Monday 2026-12-07 00:00 local (23:00 UTC the day before).
  assert(history.energy_start == 1796641200);  // Monday 12:00 local: day labels stay on their date.
  assert(history.energy_count == 7 && history.power_count == 84 && history.cop_count == 28);
  assert(history.hours_count == 3 * 24 + 15);
  policy::add_history_hour(history, 20261206, 23, 999, 0, 999, 0);  // Sunday of last week.
  policy::add_history_hour(history, 20261207, 0, 1000, 0, 3000, 0);
  policy::add_history_hour(history, 20261207, 5, 1000, 0, 5000, 0);
  policy::add_history_hour(history, 20261210, 13, 200, 0, 800, 0);
  policy::finish_history(history);
  assert(std::fabs(history.energy_el[0] - 2.0F) < 1e-6F && std::fabs(history.energy_th[0] - 8.0F) < 1e-6F);
  assert(std::fabs(history.cop[0] - 4.0F) < 1e-6F);  // Both hours fall in the first 6 h block.
  assert(std::fabs(history.energy_el[3] - 0.2F) < 1e-6F);
  assert(history.energy_el[4] == 0.0F && history.energy_el[6] == 0.0F && std::isnan(history.cop[27]));
  char week_data[4096];
  policy::Buffer week_json(week_data, sizeof(week_data));
  const policy::Answer week_answer[1] = {{"019b0c61-0000-7000-8000-00000000000f", policy::RequestKind::HISTORY_WEEK}};
  assert(policy::build_check_in_body(week_json, "v0.64.0", nullptr, 0, week_answer, 1, &history));
  assert(std::string(week_json.c_str()).find(R"("range":"week")") != std::string::npos);
  // A week history answering a day request is not mixed up.
  char mixed_data[512];
  policy::Buffer mixed(mixed_data, sizeof(mixed_data));
  assert(policy::build_check_in_body(mixed, "v0.64.0", nullptr, 0, day_answer, 1, &history));
  assert(std::string(mixed.c_str()).find("history_unavailable") != std::string::npos);
  // On Monday the week is today so far; on Sunday it is the same as the last seven days.
  policy::begin_history(history, true, local_midnight - 3 * 86400 + 30 * 60);  // Monday 00:30.
  assert(history.from == 1796598000 && history.hours_count == 1 && history.energy_count == 7);
  policy::begin_history(history, true, local_midnight + 3 * 86400 + 23 * 3600 + 59 * 60);  // Sunday 23:59.
  assert(history.from == 1796598000 && history.hours_count == 7 * 24);

  // A busy check-in fits the body buffer: a Duo status with every detail at a wide value, a full day
  // history, eight heat-pump incidents plus the installation problems that can be current together,
  // four changes and four answers.
  {
    // 23:59 local on 25 October 2026, the 25-hour day: the largest day answer.
    policy::begin_history(history, false, 1792969140);
    assert(history.power_count == policy::kHistoryPowerMax && history.energy_count == policy::kHistoryEnergyMax);
    for (size_t index = 0; index < history.power_count; ++index) {
      history.power_el[index] = 12345.0F;
      history.power_th[index] = 23456.0F;
    }
    policy::finish_history(history);
    for (size_t index = 0; index < history.energy_count; ++index) {
      history.energy_el[index] = 12.345F;
      history.energy_th[index] = 23.456F;
      history.energy_boiler[index] = 34.567F;
    }
    for (size_t index = 0; index < history.cop_count; ++index) history.cop[index] = 4.56F;
    policy::StateSnapshot busy_state;
    busy_state.mode = "frost_protection";
    busy_state.room_temp = busy_state.room_setpoint = busy_state.outside_temp = -12.3F;
    busy_state.supply_temp = busy_state.return_temp = busy_state.supply_target = 55.5F;
    busy_state.flow_lph = 12345.0F;
    busy_state.power_el_w = busy_state.power_th_w = busy_state.power_demand_w = -12345.0F;
    busy_state.cop = 12.34F;
    busy_state.boiler_active = busy_state.silent_active = busy_state.cooling_enabled = 1;
    busy_state.strategy = "heating_curve";
    busy_state.boiler = "opentherm";
    busy_state.connection = "ethernet";
    busy_state.wifi_rssi_dbm = -100.0F;
    busy_state.incidents_active = 25;
    busy_state.heat_pump_count = 2;
    for (auto& pump : busy_state.heat_pumps) {
      pump.running = pump.defrost = pump.four_way_valve = pump.crankcase_heater = pump.bottom_plate_heater = 1;
      pump.compressor_hz = pump.compressor_hz_demand = 123.0F;
      pump.power_el_w = pump.power_th_w = -12345.0F;
      pump.water_in_temp = pump.water_out_temp = pump.outside_temp = pump.inner_coil_temp = -12.3F;
      pump.discharge_temp = pump.suction_temp = pump.evaporator_coil_temp = 104.5F;
      pump.flow_lph = pump.fan_rpm = pump.eev_steps = 12345.0F;
      pump.condenser_pressure_bar = pump.evaporator_pressure_bar = 42.35F;
    }
    // Two Chills (the slots the firmware has), each with a full label of quotes and every field set.
    busy_state.chill_support = 1;
    busy_state.chill_help = "with_house";
    busy_state.chill_count = 2;
    for (uint8_t index = 0; index < busy_state.chill_count; ++index) {
      auto& unit = busy_state.chills[index];
      unit.slot = static_cast<uint8_t>(index + 1);
      std::memset(unit.name, '"', policy::kChillNameMax);
      unit.name[policy::kChillNameMax] = '\0';
      unit.enabled = unit.commissioned = unit.running = unit.flow_ok = unit.fault = unit.hookup_reversed = 1;
      unit.link = "auth_failed";
      unit.mode = "cooling";
      unit.manual_mode = "heat";
      unit.setpoint = unit.room_temp = unit.water_in_temp = unit.water_out_temp = -12.3F;
      unit.fan = "normal";
      unit.humidity = 100.0F;
      unit.attention = "unit_protection";
      unit.attention_min = 65535;
      unit.water_tank = "missing";
      unit.on_mode = "heat";
      unit.blocked = "not_commissioned";
    }
    // The cloud takes a status of at most 4096 bytes (MAX_PAYLOAD_BYTES), with room to spare.
    char busy_state_data[4096];
    policy::Buffer busy_state_json(busy_state_data, sizeof(busy_state_data));
    policy::append_state(busy_state_json, busy_state, now);
    assert(busy_state_json.ok() && std::strlen(busy_state_json.c_str()) + 512 < sizeof(busy_state_data));
    policy::IncidentList current{};
    policy::clear_incidents(current);
    static const char* const busy_keys[] = {"unclassified_odu_fault_a", "unclassified_odu_fault_b",
                                            "unclassified_odu_fault_c", "unclassified_odu_fault_d"};
    for (const char* key : busy_keys) {
      policy::add_incident(current, key, 1, policy::IncidentSeverity::CRITICAL);
      policy::add_incident(current, key, 2, policy::IncidentSeverity::CRITICAL);
    }
    // All of them but one of each pair that excludes the other (boiler no response or link lost,
    // thermostat link problem or invalid status).
    static const char* const installation_keys[] = {
        "installation.low_flow",
        "installation.pt1000_read_problem",
        "installation.boiler_low_water_pressure",
        "installation.supply_temp_fallback",
        "installation.flow_mismatch",
        "installation.compressor_cycling_2h",
        "installation.compressor_cycling_72h",
        "installation.alternating_compressor_starts",
        "installation.boiler_link_lost",
        "installation.cic_data_stale",
        "installation.thermostat_status_invalid",
    };
    for (const char* key : installation_keys) policy::add_incident(current, key, 0, policy::IncidentSeverity::WARNING);
    assert(current.count == 19 && current.complete);
    // Plus the most that both Chills can report together: a trouble, the tank and the hookup each.
    static const char* const chill_keys[] = {"chill_1.pairing_mismatch",   "chill_1.water_tank_missing",
                                             "chill_1.hookup_reversed",    "chill_2.pairing_mismatch",
                                             "chill_2.water_tank_missing", "chill_2.hookup_reversed"};
    for (const char* key : chill_keys) policy::add_incident(current, key, 0, policy::IncidentSeverity::CRITICAL);
    assert(current.count == 25 && current.count == policy::kIncidentsMax && current.complete);
    policy::IncidentQueue changes{};
    for (int round = 0; round < 4; ++round) {
      policy::push_incident_change(changes, current.items[round], true, 1765292645 + round);
    }
    const policy::IncidentReport busy_report{changes.items, changes.count, &current};
    const policy::Answer busy_answers[4] = {
        {"019b0c61-0000-7000-8000-000000000011", policy::RequestKind::HISTORY_DAY},
        {"019b0c61-0000-7000-8000-000000000012", policy::RequestKind::UNSUPPORTED},
        {"019b0c61-0000-7000-8000-000000000013", policy::RequestKind::UNSUPPORTED},
        {"019b0c61-0000-7000-8000-000000000014", policy::RequestKind::UNSUPPORTED},
    };
    policy::CommandResults busy_results;
    for (size_t index = 0; index < policy::kResultsPerCheckIn; ++index) {
      policy::push_command_result(busy_results, "019b0c61-0000-7000-8000-000000000015", "remote_control_off");
    }
    static char busy_data[policy::kCheckInBodyMax];
    policy::Buffer busy(busy_data, sizeof(busy_data));
    assert(policy::build_check_in_body(busy, "v0.65.0-dev.20261212", &busy_state, now, busy_answers, 4, &history,
                                       &busy_report, &busy_results));
    assert(std::strstr(busy.c_str(), R"("status":"ok")") != nullptr);
    assert(std::strlen(busy.c_str()) + 256 < policy::kCheckInBodyMax);  // With some room to spare.
  }

  // Spring DST: 28 March 2027 has 23 hours. At noon local (10:00 UTC) the day has 12 hours so far,
  // 00:00, 01:00, then 03:00 to 12:00.
  const int64_t spring_noon = 1806228000;
  policy::begin_history(history, false, spring_noon);
  assert(history.from == 1806188400);  // 2027-03-28 00:00 local (23:00 UTC the day before).
  assert(history.energy_count == 12);
  policy::add_history_hour(history, 20270328, 1, 100, 0, 300, 0);
  policy::add_history_hour(history, 20270328, 2, 999, 0, 999, 0);  // Does not exist.
  policy::add_history_hour(history, 20270328, 3, 200, 0, 600, 0);
  policy::add_history_hour(history, 20270328, 12, 300, 0, 900, 0);
  policy::finish_history(history);
  assert(std::fabs(history.energy_el[1] - 0.1F) < 1e-6F && std::fabs(history.energy_el[2] - 0.2F) < 1e-6F);
  assert(std::fabs(history.energy_el[11] - 0.3F) < 1e-6F);

  // Autumn DST, day: 25 October 2026 has 25 hours; late in the evening every block still fits.
  const int64_t autumn_evening = 1792967400;  // 2026-10-25 23:30 local (22:30 UTC).
  policy::begin_history(history, false, autumn_evening);
  assert(history.from == 1792879200);  // 2026-10-25 00:00 local (22:00 UTC the day before).
  assert(history.energy_count == 25 && history.power_count == 99 && history.cop_count == 25);
  policy::add_history_hour(history, 20261025, 23, 400, 0, 1200, 0);
  policy::finish_history(history);
  assert(std::fabs(history.energy_el[24] - 0.4F) < 1e-6F);

  // Autumn DST: the week of 19 to 25 October 2026 ends on the 25-hour day, which still counts as one
  // day. Its last hour is past the last COP block, but counts for energy.
  const int64_t autumn_late = 1792967400;  // Sunday 2026-10-25 23:30 local (22:30 UTC).
  policy::begin_history(history, true, autumn_late);
  assert(history.first_date_key == 20261019);
  assert(history.hours_count == 169);
  policy::add_history_hour(history, 20261024, 23, 100, 0, 300, 0);
  policy::add_history_hour(history, 20261025, 2, 100, 0, 300, 0);
  policy::add_history_hour(history, 20261025, 23, 1000, 0, 3000, 0);
  policy::finish_history(history);
  assert(std::fabs(history.energy_el[5] - 0.1F) < 1e-6F && std::fabs(history.energy_el[6] - 1.1F) < 1e-6F);
  assert(std::fabs(history.energy_th[6] - 3.3F) < 1e-5F);
  // The day labels (start + i * 86400) still name the right date after the change.
  for (int day = 0; day < 7; ++day) {
    assert(policy::local_date_key(history.energy_start + static_cast<int64_t>(day) * 86400) ==
           static_cast<uint32_t>(20261019 + day));
  }
  // The Monday after starts a new week at 00:00 local, in winter time.
  policy::begin_history(history, true, 1792972800);  // Monday 2026-10-26 01:00 local (00:00 UTC).
  assert(history.first_date_key == 20261026 && history.from == 1792969200 && history.hours_count == 2);

  // Spring DST: at noon on Sunday 28 March 2027, the 23-hour day, the week started on Monday 22
  // March at 00:00 winter time, and every day label still names its own date.
  policy::begin_history(history, true, spring_noon);
  assert(history.first_date_key == 20270322 && history.from == 1805670000);  // 23:00 UTC the day before.
  for (int day = 0; day < 7; ++day) {
    assert(policy::local_date_key(history.energy_start + static_cast<int64_t>(day) * 86400) ==
           static_cast<uint32_t>(20270322 + day));
  }

  // --- Learning uploads ------------------------------------------------------
  {
    constexpr uint32_t kMinute = 60000;
    policy::LearningSchedule schedule{};
    // Once after boot, also with learning off, so the cloud forgets what it may still have.
    assert(policy::learning_upload_due(schedule, true, 7, false, 1000));
    assert(policy::learning_upload_due(schedule, false, 0, false, 1000));

    schedule.sent = true;
    schedule.sent_enabled = true;
    schedule.sent_fingerprint = 7;
    schedule.sent_ms = 1000;
    // Never within two minutes, whatever changed, so never more than the cloud's 30 an hour.
    static_assert(3600000 / policy::kLearningMinGapMs <= 30, "uploads must stay within the cloud's limit");
    assert(!policy::learning_upload_due(schedule, true, 8, true, 1000 + policy::kLearningMinGapMs - 1));
    assert(policy::learning_upload_due(schedule, true, 8, false, 1000 + policy::kLearningMinGapMs));
    assert(policy::learning_upload_due(schedule, false, 7, false, 1000 + policy::kLearningMinGapMs));
    // Unchanged: a refresh every hour, every 10 minutes while someone watches.
    assert(!policy::learning_upload_due(schedule, true, 7, false, 1000 + 59 * kMinute));
    assert(policy::learning_upload_due(schedule, true, 7, false, 1000 + 60 * kMinute));
    assert(!policy::learning_upload_due(schedule, true, 7, true, 1000 + 9 * kMinute));
    assert(policy::learning_upload_due(schedule, true, 7, true, 1000 + 10 * kMinute));
    // Off and said so: nothing more until it is switched on again.
    schedule.sent_enabled = false;
    assert(!policy::learning_upload_due(schedule, false, 0, true, 1000 + 600 * kMinute));
    assert(policy::learning_upload_due(schedule, true, 7, false, 1000 + policy::kLearningMinGapMs));
    // A backoff holds everything, the first upload too, also across the millis() wrap.
    policy::LearningSchedule waiting{};
    waiting.wait_from_ms = UINT32_MAX - 1000;
    waiting.wait_ms = 5 * kMinute;
    assert(!policy::learning_upload_due(waiting, true, 7, false, UINT32_MAX));
    assert(!policy::learning_upload_due(waiting, true, 7, false, 3 * kMinute));
    assert(policy::learning_upload_due(waiting, true, 7, false, 5 * kMinute));

    assert(policy::learning_retry_ms(1, 0) == policy::kLearningRetryMinMs - policy::kLearningRetryMinMs / 4);
    assert(policy::learning_retry_ms(2, 0) == 2 * policy::kLearningRetryMinMs - policy::kLearningRetryMinMs / 2);
    for (uint8_t failures = 1; failures < 20; ++failures) {
      const uint32_t low = policy::learning_retry_ms(failures, 0);
      const uint32_t high = policy::learning_retry_ms(failures, UINT32_MAX);
      assert(low >= policy::kLearningRetryMinMs * 3 / 4 && high <= policy::kLearningRetryMaxMs * 5 / 4);
    }

    // The envelope, then the documents straight into the buffer.
    char data[256];
    policy::Buffer body(data, sizeof(data));
    policy::LearningSnapshot snapshot;
    snapshot.enabled = true;
    snapshot.cold_c = -10.04F;
    snapshot.rated_w = 7000.4F;
    policy::append_learning_prefix(body, snapshot);
    assert(std::strcmp(
               data, R"({"v":1,"enabled":true,"configured":{"cold_c":-10.0,"zero_c":null,"rated_w":7000},"status":)") ==
           0);
    const char status[] = R"({"enabled":true})";
    assert(body.space() == sizeof(data) - body.length());
    std::memcpy(body.end(), status, sizeof(status));
    body.commit(sizeof(status) - 1);
    assert(body.ok() && body.length() == std::strlen(data));
    char small[4];
    policy::Buffer tight(small, sizeof(small));
    tight.commit(4);  // No room for the NUL.
    assert(!tight.ok());

    // The export without its diagnostics: from the diagnostics marker up to the next part.
    char doc[] =
        R"({"records":[[1]],"record_quality":[[2]],"diagnostic_columns":["a"],"diagnostics":[[3],[4]],"daily_collection":{"x":1}})";
    const size_t cut =
        policy::cut_between(doc, std::strlen(doc), R"(],"diagnostic_columns":)", R"(],"daily_collection":)");
    assert(std::strcmp(doc, R"({"records":[[1]],"record_quality":[[2]],"daily_collection":{"x":1}})") == 0);
    assert(cut == std::strlen(doc));
    char untouched[] = R"({"records":[]})";
    assert(policy::cut_between(untouched, std::strlen(untouched), "missing", "]") == std::strlen(untouched));
    assert(policy::cut_between(untouched, std::strlen(untouched), "{", "missing") == std::strlen(untouched));
    assert(policy::cut_between(untouched, std::strlen(untouched), nullptr, "]") == std::strlen(untouched));
    assert(std::strcmp(untouched, R"({"records":[]})") == 0);
  }

  return 0;
}
