#include <cassert>
#include <string>

#include "components/openquatt_weather/WeatherForecastJson.h"
#include "includes/tariffs/oq_electricity_tariff_forecast.h"
#include "includes/tariffs/oq_market_preview.h"

using namespace oq_electricity_tariffs;

int main() {
  constexpr uint32_t epoch = 1796300000;
  const auto day = window_for(epoch);
  constexpr uint64_t now = 10000;
  MarketPreview preview;
  assert(preview.request(now) == PreviewStatus::UNAVAILABLE);  // No valid clock/scope.
  assert(!preview.observe(true, true, day, epoch, now));
  assert(!preview.queued(now));  // Opening the gate alone never starts work.
  assert(preview.request(now) == PreviewStatus::PENDING);
  assert(preview.request(now + 1000) == PreviewStatus::PENDING);
  auto waiting = preview;
  assert(waiting.request(now + 7999) == PreviewStatus::PENDING);  // Joining did not extend the queue.
  assert(!waiting.start(now + 8000));
  assert(waiting.status(now + 8000) == PreviewStatus::UNAVAILABLE);

  assert(preview.start(now + 1000));
  assert(!preview.queued(now + 1000));
  auto pending_publication = preview;
  auto expired_publication = preview;
  assert(!pending_publication.observe(true, true, day, epoch + 16, now + 16000));
  assert(pending_publication.finish(day.first, true, now + 16000));
  assert(!expired_publication.observe(true, true, day, epoch + 17, now + 17000));
  assert(!expired_publication.finish(day.first, true, now + 17000));
  assert(preview.request(now + 2000) == PreviewStatus::PENDING);
  assert(preview.finish(day.first, true, now + 3000));
  assert(preview.status(now + 3000) == PreviewStatus::READY);
  assert(preview.valid_seconds(now + 3000) == 3600);
  assert(!preview.observe(true, false, day, epoch + 4, now + 4000));
  assert(preview.request(now + 4000) == PreviewStatus::READY);  // Offline only serves a valid cache.
  assert(!preview.observe(false, true, day, epoch + 5, now + 5000));
  assert(preview.request(now + 5000) == PreviewStatus::UNAVAILABLE);  // Leaving the scope clears access.

  const auto retry = now + 1000 + kRetryMs;
  assert(!preview.observe(true, true, day, epoch + 1 + kRetryMs / 1000, retry));
  assert(preview.request(retry) == PreviewStatus::PENDING);
  assert(preview.start(retry));
  assert(preview.observe(true, true, day, epoch, retry + 1000));  // Clock jump cancels the worker.
  assert(!preview.finish(day.first, true, retry + 1000));         // A late worker cannot publish.
  assert(preview.status(retry + 1000) == PreviewStatus::UNAVAILABLE);

  assert(market_preview_origin("http://openquatt.local", "openquatt.local", "1"));
  assert(market_preview_origin("https://controller.example:8443", "controller.example:8443", "1"));
  assert(!market_preview_origin("https://elsewhere.example", "openquatt.local", "1"));
  assert(!market_preview_origin("https://openquatt.local.evil.example", "openquatt.local", "1"));
  assert(!market_preview_origin("null", "openquatt.local", "1"));
  assert(!market_preview_origin("http://openquatt.local", "openquatt.local", ""));

  Schedule market;
  market.reset(day);
  assert(market.append(day.first, 0));
  assert(market.append(day.first + 2 * kQuarterSeconds, -125));
  const auto encode = [&](bool display_only) {
    std::string json;
    esphome::openquatt_weather::ForecastJsonWriter out([&json](const char* bytes, size_t size) {
      json.append(bytes, size);
      return true;
    });
    const ForecastSnapshot contract{market, now, epoch, .17f};
    assert(display_only ? write_market_preview(market, epoch, 3600, out) : write_tariff_forecast(&contract, now, out));
    return json;
  };
  assert(encode(true).find(R"("source":"market_preview")") != std::string::npos);
  assert(encode(true).find(R"("prices":[0,null,-0.125])") != std::string::npos);
  assert(encode(true).find("contract_extras") == std::string::npos);
  assert(encode(false).find(R"("prices":[0.17,null,0.01875])") != std::string::npos);
}
