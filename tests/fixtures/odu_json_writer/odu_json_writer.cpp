#include <array>
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <new>

#include "OpenQuattChunkedJsonWriter.h"

// No heap allocation is allowed in the writer or these fixtures.
void* operator new(std::size_t) { std::abort(); }
void* operator new[](std::size_t) { std::abort(); }
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete[](void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }
void operator delete[](void* pointer, std::size_t) noexcept { std::free(pointer); }

using esphome::openquatt_common::ChunkedJsonWriter;
using esphome::openquatt_common::JsonNewline;

namespace {

struct Settings {
  uint8_t mode;
  int8_t start_temperature_c;
  uint8_t stop_delta_c;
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

void write_settings_row(ChunkedJsonWriter& writer, const Settings& settings) {
  writer.write_literal("{\"mode\":");
  writer.write_int(settings.mode);
  writer.write_literal(",\"start_temperature_c\":");
  writer.write_int(settings.start_temperature_c);
  writer.write_literal(",\"stop_delta_c\":");
  writer.write_int(settings.stop_delta_c);
  writer.write_char('}');
}

// Mirrors OpenQuattOduSettings::write_status with fixed representative state.
void settings_status(httpd_req_t& request) {
  ChunkedJsonWriter writer(&request);
  const Settings actual{2, -5, 3};
  const Settings desired{1, 20, 2};
  const Settings defaults{1, 4, 3};
  writer.write_literal("{\"available\":");
  writer.write_bool(true);
  writer.write_literal(",\"hp\":");
  writer.write_int(1);
  writer.write_literal(",\"busy\":");
  writer.write_bool(false);
  writer.write_literal(",\"loaded\":");
  writer.write_bool(true);
  writer.write_literal(",\"profile_available\":");
  writer.write_bool(true);
  writer.write_literal(",\"auto_reapply\":");
  writer.write_bool(true);
  writer.write_literal(",\"identity_ready\":");
  writer.write_bool(true);
  writer.write_literal(",\"identity_matches\":");
  writer.write_bool(true);
  writer.write_literal(",\"write_uncertain\":");
  writer.write_bool(false);
  writer.write_literal(",\"variant\":");
  writer.write_int(1);
  writer.write_literal(",\"control_board_item\":");
  writer.write_int(65535);
  writer.write_literal(",\"status\":");
  writer.write_string("Klaar \"\xC2\xB0\x43\"\\\n\x01", JsonNewline::OMIT);
  writer.write_literal(",\"csrf_token\":");
  writer.write_string("token-abc", JsonNewline::OMIT);
  writer.write_literal(",\"actual\":");
  write_settings_row(writer, actual);
  writer.write_literal(",\"desired\":");
  write_settings_row(writer, desired);
  writer.write_literal(",\"defaults\":");
  write_settings_row(writer, defaults);
  writer.write_char('}');
  writer.finish();
}

void write_frequency_values(ChunkedJsonWriter& writer, const std::array<uint8_t, 21>& values, size_t count) {
  writer.write_char('[');
  for (size_t index = 0U; index < count; ++index) {
    if (index > 0U) writer.write_char(',');
    writer.write_uint(values[index]);
  }
  writer.write_char(']');
}

// Mirrors OpenQuattOduRuntimeFrequency::write_status with fixed state.
void runtime_status(httpd_req_t& request, bool loaded, bool extended, const std::array<uint8_t, 21>& cooling,
                    const std::array<uint8_t, 21>& heating, const char* status) {
  ChunkedJsonWriter writer(&request);
  const size_t level_count = extended ? 21U : 11U;
  writer.write_literal(R"({"ok":true,"available":)");
  writer.write_bool(true);
  writer.write_literal(R"(,"hp":)");
  writer.write_uint(1U);
  writer.write_literal(R"(,"busy":)");
  writer.write_bool(false);
  writer.write_literal(R"(,"loaded":)");
  writer.write_bool(loaded);
  writer.write_literal(R"(,"armed":)");
  writer.write_bool(false);
  writer.write_literal(R"(,"write_tainted":)");
  writer.write_bool(false);
  writer.write_literal(R"(,"extended_layout":)");
  writer.write_bool(extended);
  writer.write_literal(R"(,"level_count":)");
  writer.write_uint(level_count);
  writer.write_literal(R"(,"status":)");
  writer.write_string(status, JsonNewline::ESCAPE);
  writer.write_literal(R"(,"csrf_token":)");
  writer.write_string("token-abc", JsonNewline::ESCAPE);
  writer.write_literal(R"(,"cooling":)");
  write_frequency_values(writer, cooling, loaded ? level_count : 0U);
  writer.write_literal(R"(,"heating":)");
  write_frequency_values(writer, heating, loaded ? level_count : 0U);
  writer.write_literal("}");
  writer.finish();
}

void test_settings_golden_output() {
  httpd_req_t request;
  settings_status(request);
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

  httpd_req_t empty;
  runtime_status(empty, false, false, normal, normal, "Klaar\n");
  expect_body(
      empty,
      R"OQ({"ok":true,"available":true,"hp":1,"busy":false,"loaded":false,"armed":false,"write_tainted":false,"extended_layout":false,"level_count":11,"status":"Klaar\n","csrf_token":"token-abc","cooling":[],"heating":[]})OQ");
  expect_chunks(empty, {210U});
  assert(empty.terminators == 1);

  httpd_req_t regular;
  runtime_status(regular, true, false, normal, normal, "Klaar\n");
  expect_body(
      regular,
      R"OQ({"ok":true,"available":true,"hp":1,"busy":false,"loaded":true,"armed":false,"write_tainted":false,"extended_layout":false,"level_count":11,"status":"Klaar\n","csrf_token":"token-abc","cooling":[0,30,35,40,45,50,55,60,65,70,75],"heating":[0,30,35,40,45,50,55,60,65,70,75]})OQ");
  expect_chunks(regular, {256U, 15U});
  assert(regular.terminators == 1);

  std::array<uint8_t, 21> extended{};
  for (size_t index = 1U; index < 21U; ++index) extended[index] = static_cast<uint8_t>(index * 6U);

  httpd_req_t extended_request;
  runtime_status(extended_request, true, true, extended, extended, "Klaar\n");
  expect_body(
      extended_request,
      R"OQ({"ok":true,"available":true,"hp":1,"busy":false,"loaded":true,"armed":false,"write_tainted":false,"extended_layout":true,"level_count":21,"status":"Klaar\n","csrf_token":"token-abc","cooling":[0,6,12,18,24,30,36,42,48,54,60,66,72,78,84,90,96,102,108,114,120],"heating":[0,6,12,18,24,30,36,42,48,54,60,66,72,78,84,90,96,102,108,114,120]})OQ");
  expect_chunks(extended_request, {256U, 80U});
  assert(extended_request.terminators == 1);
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
