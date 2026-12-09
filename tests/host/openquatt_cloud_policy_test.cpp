#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>

#include "components/openquatt_cloud/OpenQuattCloudPolicy.h"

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

  return 0;
}
