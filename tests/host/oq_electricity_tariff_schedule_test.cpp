#include <cassert>
#include <cmath>
#include <string>

#include "components/openquatt_weather/WeatherForecastJson.h"
#include "includes/tariffs/oq_electricity_tariff_forecast.h"

using namespace oq_electricity_tariffs;

int main() {
  constexpr uint32_t first = 1796252400;
  const auto window = window_for(first + 815);
  assert(window.first == first && window.until == first + 48 * 3600 && window_for(UINT32_MAX).first == 0);
  const auto spring = window_for(1774699200);
  assert(spring.first == 1774652400 && spring.until == 1774821600);
  const auto autumn = window_for(1792843200);
  assert(autumn.first == 1792792800 && autumn.until == 1792969200);
  const auto after_autumn_change = window_for(1792893600);
  assert(after_autumn_change.first == 1792879200 && after_autumn_change.until == 1793055600);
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
  const auto contract = resolve_dynamic(.20f, first, .15f);
  assert(contract.source == PriceSource::DYNAMIC_CONTRACT && std::fabs(contract.contract_eur_kwh() - .392f) < 1e-6f);
  assert(resolve_dynamic(0, first, .15f).eur_kwh == .15f);
  assert(resolve_dynamic(-.25f, first, .15f).eur_kwh < 0);
  assert(resolve_dynamic(NAN, first, .15f).source == PriceSource::UNAVAILABLE);
  const auto indicative = resolve_dynamic(.20f, first, 0);
  assert(indicative.source == PriceSource::DYNAMIC_ESTIMATE);
  assert(std::fabs(indicative.eur_kwh - .3728481f) < 1e-6f && std::isnan(indicative.contract_eur_kwh()));
  assert(std::fabs(resolve_dynamic(0, kStart2027 - 1, 0).eur_kwh - .1308481f) < 1e-6f);
  assert(std::fabs(resolve_dynamic(0, kStart2027, 0).eur_kwh - .1265042f) < 1e-6f);
  assert(resolve_dynamic(0, kStart2028, 0).source == PriceSource::UNAVAILABLE);
  assert(resolve_dynamic(0, kStart2028, .15f).eur_kwh == .15f);
  assert(resolve_dynamic(-.25f, first, 0).eur_kwh < 0);
  assert(resolve_fixed(.28f).source == PriceSource::FIXED_CONTRACT);
  assert(resolve_fixed(0).source == PriceSource::UNAVAILABLE);
  assert(!contract.valid_at(first - 1) && contract.valid_at(first + 899) && !contract.valid_at(first + 900));
  assert(contract.range.low_eur_kwh == contract.eur_kwh && contract.range.high_eur_kwh == contract.eur_kwh);
  assert(std::fabs(indicative.range.low_eur_kwh - .3628481f) < 1e-6f);
  assert(std::fabs(indicative.range.high_eur_kwh - .3867481f) < 1e-6f);
  const auto before_new_year = resolve_dynamic(0, kStart2027 - 1, 0);
  const auto after_new_year = resolve_dynamic(0, kStart2027, 0);
  assert(std::fabs(before_new_year.range.low_eur_kwh - .1208481f) < 1e-6f);
  assert(std::fabs(before_new_year.range.high_eur_kwh - .1447481f) < 1e-6f);
  assert(std::fabs(after_new_year.range.low_eur_kwh - .1165042f) < 1e-6f);
  assert(std::fabs(after_new_year.range.high_eur_kwh - .1404042f) < 1e-6f);
  assert(before_new_year.valid_at(kStart2027 - 1) && !before_new_year.valid_at(kStart2027));
  assert(after_new_year.valid_at(kStart2027) && !after_new_year.valid_at(kStart2027 + kQuarterSeconds));
  assert(!resolve_dynamic(.20f, first, NAN).valid_at(first));
  assert(!resolve_dynamic(.20f, first, -0.01f).valid_at(first));
  assert(retry_delay_ms(0) == 600000 && retry_delay_ms(90) == 600000 && retry_delay_ms(900) == 900000);
  assert(retry_delay_ms(UINT32_MAX) == static_cast<uint64_t>(UINT32_MAX) * 1000);

  ForecastSnapshot forecast;
  forecast.schedule.reset(window);
  assert(forecast.schedule.append(first, 200));
  assert(forecast.schedule.append(first + 1800, -250));
  forecast.epoch = first + 895;
  forecast.observed_ms = 1000;
  forecast.contract_extras = .15f;
  const auto json = [&](uint64_t now_ms) {
    std::string result;
    esphome::openquatt_weather::ForecastJsonWriter out([&result](const char* bytes, size_t size) {
      result.append(bytes, size);
      return true;
    });
    assert(write_tariff_forecast(&forecast, now_ms, out));
    return result;
  };
  assert(
      json(5999) ==
      R"({"start_epoch":1796252400,"contract_extras_eur_kwh":0.15,"source":"dynamic_contract","prices":[0.392,null,-0.1525]})");
  assert(
      json(6000) ==
      R"({"start_epoch":1796252400,"contract_extras_eur_kwh":0.15,"source":"dynamic_contract","prices":[0.392,null,-0.1525]})");
  assert(json(16001) == R"({"start_epoch":0,"contract_extras_eur_kwh":0.15,"source":"dynamic_contract","prices":[]})");
  forecast.epoch = first + 2700;
  assert(forecast.coverage(1000).first == first);
  assert(std::isnan(forecast.price(forecast.epoch)));
  forecast.epoch = first + 24 * 3600;
  assert(forecast.coverage(1000).first == 0);
  forecast.epoch = first;
  forecast.contract_extras = 0;
  assert(forecast.coverage(1000).first == first);
  assert(json(1000).find(R"("source":"dynamic_estimate")") != std::string::npos);
  forecast.schedule.reset(window);
  assert(forecast.schedule.append(first, 200));
  assert(forecast.schedule.append(first + 24 * 3600, -250));
  assert(forecast.coverage(1000).until == first + 24 * 3600 + 900);
  forecast.epoch = first + 24 * 3600;
  assert(forecast.coverage(1000).first == first + 24 * 3600);
  forecast.schedule.reset(window_for(kStart2027 - 900));
  assert(forecast.schedule.append(kStart2027 - 900, 0));
  assert(forecast.schedule.append(kStart2027, 0));
  assert(std::fabs(forecast.price(kStart2027 - 900) - .1308481f) < 1e-6f);
  assert(std::fabs(forecast.price(kStart2027) - .1265042f) < 1e-6f);
}
