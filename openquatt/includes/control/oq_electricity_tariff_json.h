#pragma once

#include <cstring>

#include "oq_electricity_tariff_schedule.h"
#if __has_include("esphome/components/openquatt_weather/OpenQuattWeatherJson.h")
#include "esphome/components/openquatt_weather/OpenQuattWeatherJson.h"
#else
#include "components/openquatt_weather/OpenQuattWeatherJson.h"
#endif

namespace oq_electricity_tariffs {

inline constexpr size_t kResponseBytes = 8192;
inline constexpr size_t kJsonArenaBytes = 16384;

inline bool parse_price_series(const char* body, size_t size, uint8_t* arena, size_t arena_size, Window window,
                               Schedule& candidate) {
  if (!body || !arena || size == 0 || size >= kResponseBytes || window.first == 0) return false;
  oq_weather::JsonArena allocator(arena, arena_size);
  ArduinoJson::JsonDocument document(&allocator);
  oq_weather::JsonInput input{body, size};
  const auto error = ArduinoJson::deserializeJson(document, input, ArduinoJson::DeserializationOption::NestingLimit(3));
  if (error || document.overflowed() || !input.finished()) return false;
  const auto root = document.as<ArduinoJson::JsonObjectConst>();
  const auto times = root["unix_seconds"].as<ArduinoJson::JsonArrayConst>();
  const auto prices = root["price"].as<ArduinoJson::JsonArrayConst>();
  if (std::strcmp(root["unit"] | "", "EUR / MWh") != 0 || times.size() != prices.size() || times.size() == 0 ||
      times.size() > kSlots)
    return false;
  candidate.reset(window);
  bool has_price = false;
  auto price = prices.begin();
  for (const auto time : times) {
    if (!time.is<uint32_t>() || (!(*price).isNull() && !(*price).is<double>())) return false;
    const float eur_mwh = (*price).isNull() ? NAN : (*price).as<float>();
    if (!(*price).isNull() && !std::isfinite(eur_mwh)) return false;
    if (!candidate.append(time.as<uint32_t>(), eur_mwh)) return false;
    has_price |= std::isfinite(eur_mwh);
    ++price;
  }
  return has_price;
}

}  // namespace oq_electricity_tariffs
