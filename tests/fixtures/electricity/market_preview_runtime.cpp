#include "weather_endpoint_stubs.h"
#include "weather_transport_stubs.h"

using esphome::AsyncWebHandler;
using esphome::AsyncWebServerRequest;
using esphome::HTTP_GET;
using esphome::HTTP_POST;

std::vector<std::string> memory_logs;
unsigned sample_free_heap(int) { return weather_transport_fixture::tx.active_tls ? 61000 : 65536; }
unsigned sample_largest_block(int) { return weather_transport_fixture::tx.active_tls ? 32000 : 50000; }

template <typename... Args>
void record_memory_log(const char*, const char* format, Args... args) {
  char line[256];
  std::snprintf(line, sizeof(line), format, args...);
  memory_logs.emplace_back(line);
}

#undef ESP_LOGI
#define ESP_LOGI(...) record_memory_log(__VA_ARGS__)
#define heap_caps_get_free_size sample_free_heap
#define heap_caps_get_largest_free_block sample_largest_block
#include "openquatt/includes/tariffs/oq_electricity_tariff_endpoint.h"
#undef heap_caps_get_largest_free_block
#undef heap_caps_get_free_size

#include <string_view>

using namespace oq_electricity_tariffs;
using esphome::openquatt_weather::https_slot;

constexpr uint64_t boot_ms = 1000;
constexpr uint32_t boot_epoch = 1796300000;

uint32_t epoch() { return boot_epoch + (weather_fixture::env.now_ms - boot_ms) / 1000; }

namespace oq_electricity_tariffs {
bool parse_price_series(const char* body, size_t length, uint8_t*, size_t, Window window, Schedule& candidate) {
  const std::string_view payload(body, length);
  if (payload != "market") return false;
  candidate.reset(window);
  return candidate.append(epoch() / kQuarterSeconds * kQuarterSeconds, -50);
}
}  // namespace oq_electricity_tariffs

void receive(std::string response) {
  weather_transport_fixture::tx.wire = std::move(response);
  try {
    weather_fixture::env.run_worker();
    assert(false);
  } catch (const weather_fixture::WorkerParked&) {
  }
}

void run_worker(std::string_view payload) {
  receive("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(payload.size()) +
          "\r\n\r\n" + std::string(payload));
}

int main() {
  auto& env = weather_fixture::env;
  auto& network = weather_transport_fixture::tx;
  Runtime runtime;
  esphome::openquatt_web_auth::OpenQuattWebAuth auth;
  ForecastHandler endpoint(runtime, auth);
  const auto poll = [&](bool allowed = true) { runtime.poll(allowed, true, window_for(epoch()), epoch()); };
  const auto request = [&](int method, bool authenticated, const char* origin = "http://openquatt.test",
                           const char* intent = "1") {
    AsyncWebServerRequest fixture;
    fixture.url = "/openquatt/electricity/market-preview";
    fixture.method_value = method;
    fixture.authenticated = authenticated;
    fixture.request_headers = {{"Origin", origin}, {"Host", "openquatt.test"}};
    if (intent) fixture.request_headers["X-OpenQuatt-Market-Preview"] = intent;
    assert(endpoint.canHandle(&fixture));
    endpoint.handleRequest(&fixture);
    return std::move(fixture.response);
  };

  poll();
  assert(request(HTTP_GET, true).status == 503);
  assert(request(HTTP_POST, false).status == 401);
  assert(runtime.try_begin_forecast());
  assert(request(HTTP_GET, false).status == 401);
  runtime.end_forecast();
  assert(request(HTTP_POST, true, "http://other.test").status == 403);
  assert(request(HTTP_POST, true, "http://openquatt.test", nullptr).status == 403);
  poll();
  assert(request(HTTP_GET, true).status == 503);
  assert(env.external_allocations == 0 && env.task_creations == 0 && env.notifications == 0);
  assert(network.init_calls == 0 && memory_logs.empty() && https_slot.try_acquire());
  https_slot.release();
  assert(request(HTTP_POST, true).status == 202);
  assert(request(HTTP_POST, true).status == 202);
  https_slot.set_manifest_waiting(true);
  poll();
  assert(env.task_creations == 0);
  https_slot.set_manifest_waiting(false);
  poll();
  assert(env.task_creations == 1 && env.notifications == 1 && env.external_allocations == 1);
  assert(env.internal_allocations == 0);
  assert(!https_slot.try_acquire());
  run_worker("market");
  assert(network.init_calls == 1 && network.destroy_calls == 1);
  assert(https_slot.try_acquire());
  https_slot.release();
  assert(memory_logs.empty());  // The application logs after the worker hands over.
  poll();
  assert(memory_logs.size() == 1);
  assert(memory_logs.back().find("before=65536/50000 after=65536/50000 low=61000/32000") != std::string::npos);
  assert(memory_logs.back().find("boot_min=60000 stack_hwm_B=4096") != std::string::npos);

  const auto market = runtime.copy_market_preview();
  assert(market.status == PreviewStatus::READY);
  assert(std::fabs(market.schedule->market_eur_kwh(epoch()) + .05f) < 1e-6f);
  const auto rejected = request(HTTP_GET, false);
  assert(rejected.status == 401 && rejected.body.empty());
  const auto response = request(HTTP_GET, true);
  assert(response.finished && response.headers.at("Cache-Control") == "no-store");
  assert(response.body.find("\"source\":\"market_preview\"") != std::string::npos);
  assert(request(HTTP_POST, true).status == 202);
  poll();
  assert(env.notifications == 0);  // Reading cached prices never schedules more work.
  assert(memory_logs.size() == 1);
  poll(false);
  assert(runtime.request_market_preview() == PreviewStatus::UNAVAILABLE);
  env.now_ms += kRefreshMs;
  poll();
  assert(env.notifications == 0);

  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
  poll();
  assert(env.notifications == 1);
  receive("HTTP/1.1 429 Too Many Requests\r\nContent-Length: 0\r\nRetry-After: 900\r\n\r\n");
  poll();
  assert(memory_logs.size() == 2 && memory_logs.back().find("ok=0") != std::string::npos);
  assert(runtime.copy_market_preview().status == PreviewStatus::UNAVAILABLE);
  env.now_ms += kRetryMs;
  poll();
  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
  poll();
  assert(env.notifications == 0);  // The provider asks us to wait longer than the local preview cooldown.
  env.now_ms += 300000;
  poll();
  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
  poll();
  assert(env.notifications == 1 && env.task_creations == 1);
  runtime.cancel_market_preview();
  assert(runtime.request_market_preview() == PreviewStatus::UNAVAILABLE);
  run_worker("market");
  poll();
  assert(runtime.copy_market_preview().status == PreviewStatus::UNAVAILABLE);
  assert(memory_logs.size() == 3 && memory_logs.back().find("low=65536/50000") != std::string::npos);
}
