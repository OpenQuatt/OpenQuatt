#include <cassert>
#include <cmath>
#include <string>

#include "components/openquatt_weather/WeatherForecastJson.h"
#include "includes/control/oq_electricity_tariff_forecast.h"

using namespace oq_electricity_tariffs;

int main() {
  constexpr uint32_t first = 1796252400;
  const auto window = window_for(first + 815);
  assert(window.first == first && window.until == first + 48 * 3600 && window_for(UINT32_MAX).first == 0);
  Schedule schedule;
  schedule.reset(window);
  assert(schedule.append(first, 200));
  assert(schedule.append(first + 900, NAN));  // A published null is a gap.
  assert(schedule.append(first + 2700, -250));
  assert(!schedule.append(first + 2700, 100));  // Reject overlap and descending order.
  assert(!schedule.append(first + 3601, 100));
  assert(!schedule.append(window.until, 100));
  assert(schedule.append(window.until - 900, 0));
  assert(std::isnan(schedule.market_eur_kwh(first - 1)));
  assert(std::fabs(schedule.market_eur_kwh(first + 899) - 0.2f) < 1e-6f);
  assert(std::isnan(schedule.market_eur_kwh(first + 900)) && std::isnan(schedule.market_eur_kwh(first + 1800)));
  assert(schedule.market_eur_kwh(first + 2700) == -0.25f && schedule.market_eur_kwh(window.until - 1) == 0.0f);
  assert(std::isnan(schedule.market_eur_kwh(window.until)));
  assert(std::fabs(dutch_import_eur_kwh(0.20f, 0.15f) - 0.392f) < 1e-6f);
  assert(dutch_import_eur_kwh(0, .15f) == .15f && dutch_import_eur_kwh(-.25f, .15f) < 0);
  assert(std::isnan(dutch_import_eur_kwh(NAN, 0.15f)) && std::isnan(dutch_import_eur_kwh(0.20f, 0)));
  assert(retry_delay_ms(0) == 600000 && retry_delay_ms(90) == 600000 && retry_delay_ms(900) == 900000);
  assert(retry_delay_ms(UINT32_MAX) == static_cast<uint64_t>(UINT32_MAX) * 1000);

  ForecastSnapshot forecast;
  forecast.schedule.reset(window);
  assert(forecast.schedule.append(first, 200));
  assert(forecast.schedule.append(first + 1800, -250));
  forecast.epoch = first + 895;
  forecast.observed_ms = 1000;
  forecast.extras = .15f;
  const auto json = [&](uint64_t now_ms) {
    std::string result;
    esphome::openquatt_weather::ForecastJsonWriter out([&result](const char* bytes, size_t size) {
      result.append(bytes, size);
      return true;
    });
    assert(write_tariff_forecast(&forecast, now_ms, out));
    return result;
  };
  assert(json(5999) == R"({"start_epoch":1796252400,"extras_eur_kwh":0.15,"prices":[0.392,null,-0.1525]})");
  assert(json(6000) == R"({"start_epoch":1796253300,"extras_eur_kwh":0.15,"prices":[null,-0.1525]})");
  assert(json(16001) == R"({"start_epoch":0,"extras_eur_kwh":null,"prices":[]})");
  forecast.epoch = first + 2700;
  assert(forecast.coverage(1000).first == 0);
  forecast.epoch = first;
  forecast.extras = 0;
  assert(forecast.coverage(1000).first == 0);
}
