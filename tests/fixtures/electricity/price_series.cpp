#include <array>
#include <cassert>
#include <cstring>
#include <string>

#include "openquatt/includes/tariffs/oq_electricity_tariff_json.h"

using namespace oq_electricity_tariffs;

int main() {
  constexpr uint32_t first = 1796252400;
  const auto window = window_for(first);
  alignas(std::max_align_t) std::array<uint8_t, kJsonArenaBytes> arena{};
  Schedule candidate;
  const auto parse = [&](const char* json) {
    return parse_price_series(json, std::strlen(json), arena.data(), arena.size(), window, candidate);
  };
  assert(parse(R"({"unit":"EUR / MWh","unix_seconds":[1796252400,1796253300,1796254200],"price":[200,null,-30]})"));
  assert(std::fabs(candidate.market_eur_kwh(first) - .2f) < 1e-6f);
  assert(std::isnan(candidate.market_eur_kwh(first + 900)));
  assert(std::fabs(candidate.market_eur_kwh(first + 1800) + .03f) < 1e-6f);
  assert(!parse(R"({"unit":"EUR / kWh","unix_seconds":[1796252400],"price":[200]})"));
  assert(!parse(R"({"unit":"EUR / MWh","unix_seconds":[1796252400],"price":[]})"));
  assert(!parse(R"({"unit":"EUR / MWh","unix_seconds":[1796252400,1796252400],"price":[200,null]})"));
  assert(!parse(R"({"unit":"EUR / MWh","unix_seconds":[1796252401],"price":[200]})"));
  assert(!parse(R"({"unit":"EUR / MWh","unix_seconds":[1796252400],"price":["200"]})"));
  assert(!parse(R"({"unit":"EUR / MWh","unix_seconds":[1796252400],"price":[null]})"));
  assert(!parse(R"({"unit":"EUR / MWh","unix_seconds":[1796252400],"price":[200]}")"));

  const auto autumn = window_for(1792843200);
  std::string times, prices;
  for (size_t i = 0; i < kSlots; ++i) {
    if (i > 0) {
      times += ',';
      prices += ',';
    }
    times += std::to_string(autumn.first + i * kQuarterSeconds);
    prices += i == 96 ? "null" : "-100.25";
  }
  const auto full =
      R"({"license_info":"CC BY 4.0","unit":"EUR / MWh","unix_seconds":[)" + times + R"(],"price":[)" + prices + "]}";
  assert(parse_price_series(full.data(), full.size(), arena.data(), arena.size(), autumn, candidate));
  assert(std::isnan(candidate.market_eur_kwh(autumn.first + 24 * 3600)));
  assert(std::fabs(candidate.market_eur_kwh(autumn.until - 1) + .10025f) < 1e-6f);
}
