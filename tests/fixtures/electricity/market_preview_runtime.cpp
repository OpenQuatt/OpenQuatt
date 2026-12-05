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
  if (payload != "market" && payload != "contract") return false;
  candidate.reset(window);
  return candidate.append(epoch() / kQuarterSeconds * kQuarterSeconds, payload == "market" ? -50 : 250);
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
  const auto off = [&] { runtime.poll(false, true, true, window_for(epoch()), epoch(), .15f); };
  const auto on = [&] { runtime.poll(true, false, true, window_for(epoch()), epoch(), .15f); };

  off();
  assert(runtime.copy_market_preview().status == PreviewStatus::UNAVAILABLE);
  assert(env.external_allocations == 0 && env.task_creations == 0 && network.init_calls == 0);
  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
  https_slot.set_manifest_waiting(true);
  off();
  assert(env.task_creations == 0);
  https_slot.set_manifest_waiting(false);
  off();
  assert(env.task_creations == 1 && env.notifications == 1 && env.external_allocations == 1);
  assert(env.internal_allocations == 0);
  assert(!https_slot.try_acquire());
  run_worker("market");
  assert(network.init_calls == 1 && network.destroy_calls == 1);
  assert(https_slot.try_acquire());
  https_slot.release();
  off();

  const auto market = runtime.copy_market_preview();
  assert(market.status == PreviewStatus::READY);
  assert(std::fabs(market.schedule->market_eur_kwh(epoch()) + .05f) < 1e-6f);
  assert(runtime.request_market_preview() == PreviewStatus::READY);
  assert(runtime.copy_forecast()->coverage(env.now_ms).first == 0);
  assert(!runtime.current_price(epoch(), .15f).valid_at(epoch()));
  off();
  assert(env.notifications == 0);  // Reading cached preview prices does not queue another fetch.

  runtime.cancel_market_preview();
  env.now_ms += 60001;
  on();
  assert(env.task_creations == 1 && env.notifications == 1);
  assert(runtime.copy_market_preview().status == PreviewStatus::UNAVAILABLE);
  assert(runtime.request_market_preview() == PreviewStatus::UNAVAILABLE);
  run_worker("contract");
  on();
  assert(runtime.copy_market_preview().status == PreviewStatus::UNAVAILABLE);
  const auto rate = runtime.current_price(epoch(), .15f);
  assert(rate.valid_at(epoch()) && rate.source == PriceSource::DYNAMIC_CONTRACT);
  assert(std::fabs(rate.contract_eur_kwh() - .4525f) < 1e-6f);
  assert(network.init_calls == 2 && network.destroy_calls == 2);

  runtime.invalidate();
  off();
  env.now_ms += kRefreshMs;
  off();
  assert(env.notifications == 0 && !runtime.current_price(epoch(), .15f).valid_at(epoch()));

  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
  off();
  assert(env.notifications == 1);
  receive("HTTP/1.1 429 Too Many Requests\r\nContent-Length: 0\r\nRetry-After: 900\r\n\r\n");
  off();
  assert(runtime.copy_market_preview().status == PreviewStatus::UNAVAILABLE);
  env.now_ms += kRetryMs;
  off();
  assert(runtime.request_market_preview() == PreviewStatus::PENDING);
  off();
  assert(env.notifications == 0);  // The provider asks us to wait longer than the local preview cooldown.
  runtime.cancel_market_preview();
  on();
  assert(env.notifications == 0 && !runtime.current_price(epoch(), .15f).valid_at(epoch()));
  env.now_ms += 300000;
  on();
  assert(env.notifications == 1);
  run_worker("contract");
  on();
  assert(runtime.current_price(epoch(), .15f).valid_at(epoch()));
}
