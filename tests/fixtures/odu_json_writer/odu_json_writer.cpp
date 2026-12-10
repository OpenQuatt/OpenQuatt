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
#include "components/openquatt_odu_runtime_frequency/OpenQuattOduRuntimeFrequency.h"
#include "components/openquatt_odu_settings/OpenQuattOduSettings.h"

// No heap allocation is allowed in the writer or these fixtures.
void* operator new(std::size_t) { std::abort(); }
void* operator new[](std::size_t) { std::abort(); }
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

using esphome::openquatt_common::ChunkedJsonWriter;
using esphome::openquatt_common::JsonNewline;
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
    writer.write_string("a\nb", JsonNewline::OMIT);
    writer.write_char(',');
    writer.write_string("a\nb", JsonNewline::ESCAPE);
    writer.write_char(',');
    writer.write_string("q\"b\\s\x01\x1f", JsonNewline::OMIT);
    writer.write_char(',');
    writer.write_string("", JsonNewline::OMIT);
    writer.write_char(',');
    writer.write_string(nullptr, JsonNewline::OMIT);
    writer.finish();
    expect_body(request, "\"ab\",\"a\\nb\",\"q\\\"b\\\\s\",\"\",\"\"");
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

void test_string_crosses_chunk_boundary() {
  httpd_req_t request;
  std::array<char, 255> prefix{};
  std::memset(prefix.data(), 'x', 254U);
  prefix[254U] = '\0';
  ChunkedJsonWriter writer(&request);
  assert(writer.write_literal(prefix.data()));
  assert(writer.write_string("A\"B", JsonNewline::OMIT));
  assert(writer.finish());
  std::array<char, 261> expected{};
  std::memset(expected.data(), 'x', 254U);
  std::memcpy(expected.data() + 254U, "\"A\\\"B\"", 6U);
  expect_body(request, expected.data());
  expect_chunks(request, {256U, 4U});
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
  assert(writer.finish());
  expect_body(request, "-2147483648,2147483647,-1,0,0,4294967295");
}

}  // namespace

int main() {
  test_settings_golden_output();
  test_runtime_golden_output();
  test_string_variants();
  test_buffer_boundaries();
  test_string_crosses_chunk_boundary();
  test_data_chunk_failure_stops_writing();
  test_terminating_chunk_failure_keeps_payload();
  test_numeric_boundaries();
  std::puts("odu json writer tests passed");
}
