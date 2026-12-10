#include <array>
#include <atomic>
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <new>

#include "OpenQuattChunkedJsonWriter.h"
#include "PsramBuffer.h"
#include "components/openquatt_odu_eeprom_dump/OpenQuattOduEepromDump.h"
#include "components/openquatt_odu_runtime_frequency/OpenQuattOduRuntimeFrequency.h"
#include "components/openquatt_odu_settings/OpenQuattOduSettings.h"

// Catch unintended C++ heap allocations. The PSRAM fixture uses explicit malloc.
void* operator new(std::size_t) { std::abort(); }
void* operator new[](std::size_t) { std::abort(); }
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

using esphome::openquatt_common::ChunkedJsonWriter;
using esphome::openquatt_common::JsonStringEscape;
using esphome::openquatt_odu_eeprom_dump::OpenQuattOduEepromDump;
using esphome::openquatt_odu_runtime_frequency::OpenQuattOduRuntimeFrequency;
using esphome::openquatt_odu_settings::OpenQuattOduSettings;
using esphome::openquatt_web_auth::OpenQuattWebAuth;

namespace {

// Exposes the protected state that the real write_status() snapshots.
class SettingsFixture : public OpenQuattOduSettings {
 public:
  using OpenQuattOduSettings::actual_;
  using OpenQuattOduSettings::auto_reapply_;
  using OpenQuattOduSettings::available_;
  using OpenQuattOduSettings::control_board_item_;
  using OpenQuattOduSettings::desired_;
  using OpenQuattOduSettings::identity_ready_;
  using OpenQuattOduSettings::loaded_;
  using OpenQuattOduSettings::online_;
  using OpenQuattOduSettings::profile_available_;
  using OpenQuattOduSettings::set_status_locked_;
  using OpenQuattOduSettings::stored_profile_;
  using OpenQuattOduSettings::variant_;
};

// Exposes the protected state that the real write_status() snapshots.
class RuntimeFixture : public OpenQuattOduRuntimeFrequency {
 public:
  using OpenQuattOduRuntimeFrequency::available_;
  using OpenQuattOduRuntimeFrequency::extended_layout_;
  using OpenQuattOduRuntimeFrequency::loaded_;
  using OpenQuattOduRuntimeFrequency::set_status_locked_;
  using OpenQuattOduRuntimeFrequency::tables_;
};

// Exposes the protected state that the real EEPROM writers snapshot or read.
class EepromFixture : public OpenQuattOduEepromDump {
 public:
  using OpenQuattOduEepromDump::available_;
  using OpenQuattOduEepromDump::calculated_crc_;
  using OpenQuattOduEepromDump::captured_at_epoch_;
  using OpenQuattOduEepromDump::completed_ms_;
  using OpenQuattOduEepromDump::core_;
  using OpenQuattOduEepromDump::core_available_;
  using OpenQuattOduEepromDump::crc_matches_stored_eeprom_;
  using OpenQuattOduEepromDump::crc_retry_count_;
  using OpenQuattOduEepromDump::customer_model_;
  using OpenQuattOduEepromDump::dump_ready_;
  using OpenQuattOduEepromDump::eeprom_;
  using OpenQuattOduEepromDump::extended_;
  using OpenQuattOduEepromDump::extended_supported_;
  using OpenQuattOduEepromDump::job_id_;
  using OpenQuattOduEepromDump::model_;
  using OpenQuattOduEepromDump::progress_;
  using OpenQuattOduEepromDump::registers_read_;
  using OpenQuattOduEepromDump::serial_;
  using OpenQuattOduEepromDump::set_error_;
  using OpenQuattOduEepromDump::set_phase_;
  using OpenQuattOduEepromDump::started_ms_;
  using OpenQuattOduEepromDump::stored_crc_;
  using OpenQuattOduEepromDump::warning_flags_;
};

void expect_body(const httpd_req_t& request, const char* expected) {
  assert(request.size == std::strlen(expected));
  assert(std::memcmp(request.body.data(), expected, request.size) == 0);
}

void expect_chunks(const httpd_req_t& request, std::initializer_list<size_t> expected) {
  assert(request.chunk_count == expected.size());
  size_t index = 0;
  for (const size_t size : expected) assert(request.chunk_sizes[index++] == size);
}

void configure_runtime(RuntimeFixture& runtime, OpenQuattWebAuth& web_auth, bool loaded, bool extended,
                       const std::array<uint8_t, 21>& cooling, const std::array<uint8_t, 21>& heating) {
  runtime.set_web_auth(&web_auth);
  runtime.set_hp_index(1);
  runtime.available_.store(true, std::memory_order_release);
  runtime.loaded_.store(loaded, std::memory_order_release);
  runtime.extended_layout_.store(extended, std::memory_order_release);
  runtime.tables_.cooling = cooling;
  runtime.tables_.heating = heating;
  runtime.tables_.level_count = static_cast<uint8_t>(extended ? 21U : 11U);
  runtime.set_status_locked_("Klaar\n");
}

std::array<uint16_t, 20> text_words(const char* text) {
  std::array<uint16_t, 20> words{};
  for (size_t index = 0; index < words.size() && text[2 * index] != '\0'; ++index) {
    const uint16_t high = static_cast<uint16_t>(static_cast<unsigned char>(text[2 * index]));
    const uint16_t low =
        text[2 * index + 1] != '\0' ? static_cast<uint16_t>(static_cast<unsigned char>(text[2 * index + 1])) : 0;
    words[index] = static_cast<uint16_t>((high << 8U) | low);
  }
  return words;
}

std::array<uint16_t, 512> eeprom_words() {
  std::array<uint16_t, 512> words{};
  for (size_t index = 0; index < words.size(); ++index) words[index] = static_cast<uint16_t>(index);
  words[0] = 0xABCD;
  words[1] = 0x00FF;
  words[310] = 0xBEEF;
  words[317] = 0x1234;
  words[456] = 77;
  words[459] = 9;
  words[498] = 0x0A0B;
  for (size_t index = 0; index < 6; ++index) words[502 + index] = static_cast<uint16_t>(1000 + index);
  words[511] = 0xFFFF;
  return words;
}

void configure_eeprom(EepromFixture& dump, const std::array<uint16_t, 512>& words) {
  assert(dump.eeprom_.allocate_external(512));
  for (size_t index = 0; index < words.size(); ++index) dump.eeprom_[index] = words[index];
  dump.set_hp_index(1);
  dump.set_device_address(7);
  dump.model_ = text_words("OH\"Duo-1");
  dump.customer_model_ = text_words("CU\\ST-H6");
  dump.serial_ = text_words("SER-9001");
  dump.extended_ = {1, 0x4836, 2, 0x0104, 5, 2};
  dump.core_ = {};
  dump.core_[0] = 111;
  dump.core_[1] = 3;
  dump.core_[7] = 0x0085;
  dump.core_[8] = 0x0203;
  dump.core_[9] = 0x0A0B;
  dump.core_[13] = 0x1234;
  dump.available_.store(true, std::memory_order_release);
  dump.dump_ready_.store(true, std::memory_order_release);
  dump.job_id_.store(42, std::memory_order_release);
  dump.progress_.store(57, std::memory_order_release);
  dump.registers_read_.store(300, std::memory_order_release);
  dump.warning_flags_.store(5, std::memory_order_release);
  dump.calculated_crc_.store(0xABCD, std::memory_order_release);
  dump.stored_crc_.store(0x1234, std::memory_order_release);
  dump.crc_matches_stored_eeprom_.store(true, std::memory_order_release);
  dump.crc_retry_count_.store(3, std::memory_order_release);
  dump.extended_supported_.store(true, std::memory_order_release);
  dump.core_available_.store(true, std::memory_order_release);
  dump.started_ms_ = 1000;
  dump.completed_ms_ = 1750;
  dump.captured_at_epoch_ = 1768474320123ULL;
  dump.set_phase_(
      "own\"er\\\n\t\r\x01\x1f\x7f\xC3\xA9"
      "end");
  dump.set_error_("crc\r\tbad");
}

// Captured from the pre-migration EEPROM writer; ends at the opening bracket
// of the registers array, which the download test verifies entry by entry.
const char kEepromDownloadPrefix[] =
    R"OQ({"format":"openquatt-odu-eeprom-v1","schema_version":1,"captured_at_epoch":1768474320123,"source":{"device":"OpenQuatt","hp":1,"modbus_device_address":7,"snapshot":"runtime_eeprom_shadow"},"job":{"id":42,"duration_ms":750,"warning_flags":5,"warnings":["extended_metadata_unavailable","runtime_shadow_differs_from_stored_eeprom"]},"identity":{"core_available":true,"compressor_code":111,"odu_dip_switch":3,"failures_raw":133,"eeprom_failure":true,"pcb_program":{"raw":515,"hex":"0x0203","main":2,"sub":3,"label":"V002_T03"},"eeprom_program":{"raw":2571,"hex":"0x0A0B"},"control_board_item":{"raw":4660,"hex":"0x1234"},"extended_supported":true,"odu_address":1,"project_code":18486,"hardware_version":2,"official_firmware":{"raw":260,"label":"1.4"},"beta_version":5,"extended_eeprom_version":2,"model":"OH\"Duo-1","customer_model":"CU\\ST-H6","serial":"SER-9001","raw_blocks":{"core":{"modbus_start":2114,"values":[111,3,0,0,0,0,0,133,515,2571,0,0,0,4660]},"extended":{"modbus_start":11004,"values":[1,18486,2,260,5,2]},"model":{"modbus_start":11120,"values":[20296,8772,30063,11569,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]},"customer_model":{"modbus_start":11160,"values":[17237,23635,21549,18486,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]},"serial":{"modbus_start":11219,"values":[21317,21037,14640,12337,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]}}},"eeprom":{"complete":true,"sheet_start":3000,"modbus_start":2999,"register_count":512,"crc":{"algorithm":"CRC16/Modbus","data":"low byte of sheet 3000..3509","init":65535,"polynomial":40961,"calculated":"0xABCD","stored":"0x1234","matches_stored_eeprom":true,"retry_count":3},"fingerprints":{"fan_count":48879,"model_main_pcb_address":4660,"minimum_flow":77,"flow_sensor_type":9,"refrigerant":2571,"pump_fan_power_words":[1000,1001,1002,1003,1004,1005]},"registers":[)OQ";

size_t register_segment_length(const std::array<uint16_t, 512>& words) {
  size_t total = words.size() - 1;
  char entry[128];
  for (size_t index = 0; index < words.size(); ++index) {
    const uint16_t word = words[index];
    const int written = std::snprintf(
        entry, sizeof(entry),
        R"({"sheet_address":%u,"modbus_address":%u,"word":%u,"hex":"0x%04X","high_byte":%u,"low_byte":%u})",
        static_cast<unsigned>(3000U + index), static_cast<unsigned>(2999U + index), static_cast<unsigned>(word),
        static_cast<unsigned>(word), static_cast<unsigned>((word >> 8U) & 0xFFU), static_cast<unsigned>(word & 0xFFU));
    assert(written > 0 && static_cast<size_t>(written) < sizeof(entry));
    total += static_cast<size_t>(written);
  }
  return total;
}

size_t expected_download_length(const std::array<uint16_t, 512>& words) {
  return std::strlen(kEepromDownloadPrefix) + register_segment_length(words) + 3;
}

void expect_eeprom_chunks(const httpd_req_t& request) {
  assert(request.terminators == 1);
  assert(request.chunk_count > 0);
  assert(request.chunk_count == (request.size + 511U) / 512U);
  for (size_t index = 0; index + 1 < request.chunk_count; ++index) assert(request.chunk_sizes[index] == 512U);
  assert(request.chunk_sizes[request.chunk_count - 1] == request.size - 512U * (request.chunk_count - 1));
}

void test_eeprom_status_golden_output() {
  EepromFixture dump;
  configure_eeprom(dump, eeprom_words());
  httpd_req_t request;
  dump.write_status(&request);
  const char expected[] =
      R"OQ({"ok":true,"available":true,"hp":1,"modbus_device_address":7,"active":false,"dump_ready":true,"job_id":42,"phase":"own\"er\\\n\t\r\u0001\u001F)OQ"
      "\x7F\xC3\xA9"
      R"OQ(end","progress_percent":57,"registers_read":300,"register_count":512,"warning_flags":5,"error":"crc\r\tbad","crc":{"calculated":"0xABCD","stored":"0x1234","matches_stored_eeprom":true,"retry_count":3},"identity":{"extended_supported":true,"model":"OH\"Duo-1","core_available":true,"pcb_program_raw":515,"pcb_program":"V002_T03","eeprom_program_raw":2571}})OQ";
  expect_body(request, expected);
  expect_chunks(request, {500U});
  assert(request.terminators == 1);
}

void test_eeprom_download_golden_output() {
  const std::array<uint16_t, 512> words = eeprom_words();
  EepromFixture dump;
  configure_eeprom(dump, words);
  assert(dump.begin_download());
  httpd_req_t request;
  dump.write_download(&request);
  dump.end_download();
  assert(request.size == expected_download_length(words));
  expect_eeprom_chunks(request);
  size_t offset = std::strlen(kEepromDownloadPrefix);
  assert(std::memcmp(request.body.data(), kEepromDownloadPrefix, offset) == 0);
  char entry[128];
  for (size_t index = 0; index < words.size(); ++index) {
    if (index > 0U) {
      assert(request.body[offset] == ',');
      ++offset;
    }
    const uint16_t word = words[index];
    const int written = std::snprintf(
        entry, sizeof(entry),
        R"({"sheet_address":%u,"modbus_address":%u,"word":%u,"hex":"0x%04X","high_byte":%u,"low_byte":%u})",
        static_cast<unsigned>(3000U + index), static_cast<unsigned>(2999U + index), static_cast<unsigned>(word),
        static_cast<unsigned>(word), static_cast<unsigned>((word >> 8U) & 0xFFU), static_cast<unsigned>(word & 0xFFU));
    assert(written > 0 && static_cast<size_t>(written) < sizeof(entry));
    assert(std::memcmp(request.body.data() + offset, entry, static_cast<size_t>(written)) == 0);
    offset += static_cast<size_t>(written);
  }
  assert(std::memcmp(request.body.data() + offset, "]}}", 3) == 0);
  assert(offset + 3 == request.size);
}

void test_eeprom_download_failure_releases_ownership() {
  const std::array<uint16_t, 512> words = eeprom_words();
  EepromFixture dump;
  configure_eeprom(dump, words);
  dump.dump_ready_.store(false, std::memory_order_release);
  assert(!dump.begin_download());
  dump.dump_ready_.store(true, std::memory_order_release);
  assert(dump.begin_download());
  assert(!dump.begin_download());
  httpd_req_t failed;
  failed.fail_chunk_at = 1;
  dump.write_download(&failed);
  assert(failed.chunk_calls == 1);
  assert(failed.chunk_count == 0 && failed.size == 0);
  assert(failed.terminators == 0);
  assert(!dump.begin_download());
  dump.end_download();
  assert(dump.begin_download());
  httpd_req_t recovered;
  dump.write_download(&recovered);
  dump.end_download();
  assert(recovered.size == expected_download_length(words));
  expect_eeprom_chunks(recovered);
}

void test_settings_golden_output() {
  OpenQuattWebAuth web_auth;
  web_auth.token_ = "token-abc";
  SettingsFixture settings;
  settings.set_web_auth(&web_auth);
  settings.set_hp_index(1);
  settings.available_.store(true, std::memory_order_release);
  settings.online_.store(true, std::memory_order_release);
  settings.loaded_.store(true, std::memory_order_release);
  settings.profile_available_.store(true, std::memory_order_release);
  settings.auto_reapply_.store(true, std::memory_order_release);
  settings.identity_ready_.store(true, std::memory_order_release);
  settings.actual_ = {2, -5, 3};
  settings.desired_ = {1, 20, 2};
  settings.variant_ = oq_odu::Variant::V1;
  settings.control_board_item_ = 65535;
  settings.stored_profile_ =
      oq_odu::make_bottom_plate_profile(settings.desired_, settings.variant_, settings.control_board_item_, true);
  settings.set_status_locked_("Klaar \"\xC2\xB0\x43\"\\\n\x01");
  httpd_req_t request;
  settings.write_status(&request);
  expect_body(
      request,
      R"OQ({"available":true,"hp":1,"busy":false,"loaded":true,"profile_available":true,"auto_reapply":true,"identity_ready":true,"identity_matches":true,"write_uncertain":false,"variant":1,"control_board_item":65535,"status":"Klaar \"°C\"\\","csrf_token":"token-abc","actual":{"mode":2,"start_temperature_c":-5,"stop_delta_c":3},"desired":{"mode":1,"start_temperature_c":20,"stop_delta_c":2},"defaults":{"mode":1,"start_temperature_c":4,"stop_delta_c":3}})OQ");
  expect_chunks(request, {256U, 190U});
  assert(request.terminators == 1);
}

void test_runtime_golden_output() {
  std::array<uint8_t, 21> normal{};
  normal[0] = 0;
  for (size_t index = 1U; index < 11U; ++index) normal[index] = static_cast<uint8_t>(25U + index * 5U);

  {
    OpenQuattWebAuth web_auth;
    web_auth.token_ = "token-abc";
    RuntimeFixture runtime;
    configure_runtime(runtime, web_auth, false, false, normal, normal);
    httpd_req_t empty;
    runtime.write_status(&empty);
    expect_body(
        empty,
        R"OQ({"ok":true,"available":true,"hp":1,"busy":false,"loaded":false,"armed":false,"write_tainted":false,"extended_layout":false,"level_count":11,"status":"Klaar\n","csrf_token":"token-abc","cooling":[],"heating":[]})OQ");
    expect_chunks(empty, {210U});
    assert(empty.terminators == 1);
  }

  {
    OpenQuattWebAuth web_auth;
    web_auth.token_ = "token-abc";
    RuntimeFixture runtime;
    configure_runtime(runtime, web_auth, true, false, normal, normal);
    httpd_req_t regular;
    runtime.write_status(&regular);
    expect_body(
        regular,
        R"OQ({"ok":true,"available":true,"hp":1,"busy":false,"loaded":true,"armed":false,"write_tainted":false,"extended_layout":false,"level_count":11,"status":"Klaar\n","csrf_token":"token-abc","cooling":[0,30,35,40,45,50,55,60,65,70,75],"heating":[0,30,35,40,45,50,55,60,65,70,75]})OQ");
    expect_chunks(regular, {256U, 15U});
    assert(regular.terminators == 1);
  }

  std::array<uint8_t, 21> extended{};
  for (size_t index = 1U; index < 21U; ++index) extended[index] = static_cast<uint8_t>(index * 6U);

  {
    OpenQuattWebAuth web_auth;
    web_auth.token_ = "token-abc";
    RuntimeFixture runtime;
    configure_runtime(runtime, web_auth, true, true, extended, extended);
    httpd_req_t extended_request;
    runtime.write_status(&extended_request);
    expect_body(
        extended_request,
        R"OQ({"ok":true,"available":true,"hp":1,"busy":false,"loaded":true,"armed":false,"write_tainted":false,"extended_layout":true,"level_count":21,"status":"Klaar\n","csrf_token":"token-abc","cooling":[0,6,12,18,24,30,36,42,48,54,60,66,72,78,84,90,96,102,108,114,120],"heating":[0,6,12,18,24,30,36,42,48,54,60,66,72,78,84,90,96,102,108,114,120]})OQ");
    expect_chunks(extended_request, {256U, 80U});
    assert(extended_request.terminators == 1);
  }
}

void test_string_variants() {
  {
    httpd_req_t request;
    ChunkedJsonWriter writer(&request);
    writer.write_string("a\nb", JsonStringEscape::OMIT_CONTROLS);
    writer.write_char(',');
    writer.write_string("a\nb", JsonStringEscape::ESCAPE_NEWLINE);
    writer.write_char(',');
    writer.write_string("q\"b\\s\x01\x1f", JsonStringEscape::OMIT_CONTROLS);
    writer.write_char(',');
    writer.write_string("", JsonStringEscape::OMIT_CONTROLS);
    writer.write_char(',');
    writer.write_string(nullptr, JsonStringEscape::OMIT_CONTROLS);
    writer.write_char(',');
    writer.write_string("a\r\nb\t\x01\x1f\"\\", JsonStringEscape::FULL);
    writer.finish();
    expect_body(request, R"OQ("ab","a\nb","q\"b\\s","","","a\r\nb\t\u0001\u001F\"\\")OQ");
  }
}

void test_buffer_boundaries() {
  for (const size_t length : {255U, 256U, 257U}) {
    httpd_req_t request;
    std::array<char, 258> payload{};
    std::memset(payload.data(), 'a', length);
    ChunkedJsonWriter writer(&request);
    assert(writer.write_literal(payload.data()));
    assert(writer.finish());
    assert(request.size == length);
    for (size_t index = 0; index < length; ++index) assert(request.body[index] == 'a');
    if (length == 255U) {
      expect_chunks(request, {255U});
    } else if (length == 256U) {
      expect_chunks(request, {256U});
    } else {
      expect_chunks(request, {256U, 1U});
    }
    assert(request.terminators == 1);
  }
}

void test_eeprom_buffer_boundaries() {
  for (const size_t length : {511U, 512U, 513U}) {
    httpd_req_t request;
    std::array<char, 514> payload{};
    std::memset(payload.data(), 'b', length);
    ChunkedJsonWriter<512> writer(&request);
    assert(writer.write_literal(payload.data()));
    assert(writer.finish());
    assert(request.size == length);
    for (size_t index = 0; index < length; ++index) assert(request.body[index] == 'b');
    if (length == 511U) {
      expect_chunks(request, {511U});
    } else if (length == 512U) {
      expect_chunks(request, {512U});
    } else {
      expect_chunks(request, {512U, 1U});
    }
    assert(request.terminators == 1);
  }
}

void test_string_crosses_chunk_boundary() {
  httpd_req_t request;
  std::array<char, 254> prefix{};
  std::memset(prefix.data(), 'x', 253U);
  ChunkedJsonWriter writer(&request);
  assert(writer.write_literal(prefix.data()));
  assert(writer.write_string("A\"B", JsonStringEscape::OMIT_CONTROLS));
  assert(writer.finish());
  std::array<char, 260> expected{};
  std::memset(expected.data(), 'x', 253U);
  std::memcpy(expected.data() + 253U, "\"A\\\"B\"", 6U);
  expect_body(request, expected.data());
  expect_chunks(request, {256U, 3U});
  assert(request.terminators == 1);
}

void test_data_chunk_failure_stops_writing() {
  httpd_req_t request;
  request.fail_chunk_at = 1;
  std::array<char, 301> payload{};
  std::memset(payload.data(), 'z', 300U);
  ChunkedJsonWriter writer(&request);
  assert(!writer.write_literal(payload.data()));
  assert(request.chunk_calls == 1);
  assert(request.chunk_count == 0 && request.size == 0);
  assert(!writer.write_literal("later"));
  assert(!writer.finish());
  assert(request.chunk_calls == 1);
  assert(request.terminators == 0);
}

void test_terminating_chunk_failure_keeps_payload() {
  httpd_req_t request;
  request.fail_chunk_at = 2;
  ChunkedJsonWriter writer(&request);
  assert(writer.write_literal("done"));
  assert(writer.finish());
  expect_body(request, "done");
  expect_chunks(request, {4U});
  assert(request.chunk_calls == 2);
  assert(request.terminators == 0);
}

void test_length_delimited_strings_and_psram_fallback() {
  for (const bool psram_available : {true, false}) {
    esphome::fixture_external_available = psram_available;
    const size_t internal_before = esphome::fixture_internal_allocations;
    httpd_req_t request;
    ChunkedJsonWriter<512, esphome::openquatt_common::PsramBuffer<char>> writer(&request);
    assert(writer.allocate_buffer());
    const char field[] = {'A', '\0', '\b', '\f', '\t', '\r', '\n', '\x01', 'B', 'X'};
    assert(writer.write_json_string(field, sizeof(field) - 1));
    assert(writer.flush());
    expect_body(request, "\"A\\u0000\\b\\f\\t\\r\\n\\u0001B\"");
    expect_chunks(request, {26});
    assert(request.terminators == 0);
    assert(esphome::fixture_internal_allocations - internal_before == (psram_available ? 0U : 1U));
  }
  esphome::fixture_external_available = true;
}

void test_inline_384_leaves_termination_to_caller() {
  std::array<char, 385> prefix{};
  std::memset(prefix.data(), 'x', 384U);
  httpd_req_t request;
  ChunkedJsonWriter<384> writer(&request);
  assert(writer.write_literal(prefix.data()));
  assert(writer.write_size(123U));
  assert(writer.flush());
  expect_chunks(request, {384, 3});
  assert(std::memcmp(request.body.data() + 384U, "123", 3U) == 0);
  assert(request.terminators == 0);
  assert(httpd_resp_send_chunk(&request, nullptr, 0) == ESP_OK);
  assert(request.terminators == 1);
}

void test_budget_checks_each_escaped_pair_once() {
  unsigned checks = 0;
  const auto checkpoint = [&]() { ++checks; };
  httpd_req_t request;
  ChunkedJsonWriter<16, std::array<char, 16>, decltype(checkpoint)> writer(&request, checkpoint);
  assert(writer.write_json_string("\"\\", 2));
  assert(writer.flush());
  expect_body(request, "\"\\\"\\\\\"");
  assert(checks == 4);
}

void test_numeric_boundaries() {
  httpd_req_t request;
  ChunkedJsonWriter writer(&request);
  assert(writer.write_int(INT32_MIN));
  assert(writer.write_char(','));
  assert(writer.write_int(INT32_MAX));
  assert(writer.write_char(','));
  assert(writer.write_int(-1));
  assert(writer.write_char(','));
  assert(writer.write_int(0));
  assert(writer.write_char(','));
  assert(writer.write_uint(0U));
  assert(writer.write_char(','));
  assert(writer.write_uint(UINT32_MAX));
  assert(writer.write_char(','));
  assert(writer.write_uint64(UINT64_MAX));
  assert(writer.write_char(','));
  assert(writer.write_hex16(0));
  assert(writer.write_char(','));
  assert(writer.write_hex16(0xFFFF));
  assert(writer.finish());
  expect_body(request, "-2147483648,2147483647,-1,0,0,4294967295,18446744073709551615,\"0x0000\",\"0xFFFF\"");
}

}  // namespace

int main() {
  test_eeprom_status_golden_output();
  test_eeprom_download_golden_output();
  test_eeprom_download_failure_releases_ownership();
  test_settings_golden_output();
  test_runtime_golden_output();
  test_string_variants();
  test_buffer_boundaries();
  test_eeprom_buffer_boundaries();
  test_string_crosses_chunk_boundary();
  test_data_chunk_failure_stops_writing();
  test_terminating_chunk_failure_keeps_payload();
  test_length_delimited_strings_and_psram_fallback();
  test_inline_384_leaves_termination_to_caller();
  test_budget_checks_each_escaped_pair_once();
  test_numeric_boundaries();
  std::puts("odu json writer tests passed");
}
