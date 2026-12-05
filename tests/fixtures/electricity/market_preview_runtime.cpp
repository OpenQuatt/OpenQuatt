#include "weather_transport_stubs.h"
#include "openquatt/includes/tariffs/oq_electricity_tariff_runtime.h"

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
  const auto poll = [&](bool allowed = true) { runtime.poll(allowed, true, window_for(epoch()), epoch()); };

  poll();
  assert(runtime.copy_market_preview().status == PreviewStatus::UNAVAILABLE);
  assert(env.external_allocations == 0 && env.task_creations == 0 && network.init_calls == 0);
  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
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
  poll();

  const auto market = runtime.copy_market_preview();
  assert(market.status == PreviewStatus::READY);
  assert(std::fabs(market.schedule->market_eur_kwh(epoch()) + .05f) < 1e-6f);
  assert(runtime.request_market_preview() == PreviewStatus::READY);
  poll();
  assert(env.notifications == 0);  // Reading cached prices never schedules more work.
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
}
