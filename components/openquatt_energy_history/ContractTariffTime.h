#pragma once

#include <charconv>
#include <cstdint>
#include <string_view>

#include "ContractTariffs.h"

#include "esphome/core/time.h"

namespace esphome::openquatt_energy_history::costs {

inline uint32_t contract_date_key(const ESPTime& date) {
  return date.year * 10000U + date.month * 100U + date.day_of_month;
}

// Civil dates use the configured device timezone. Convert the exclusive
// boundary (the next civil day for a user-facing "through" date), not +86400.
inline uint32_t contract_midnight(int year, int month, int day) {
  if (year < 2019 || year > 2106 || month < 1 || month > 12 || day < 1 || day > 31) return 0;
  ESPTime local{};
  local.year = static_cast<uint16_t>(year);
  local.month = static_cast<uint8_t>(month);
  local.day_of_month = static_cast<uint8_t>(day);
  local.recalc_timestamp_local();
  const auto epoch = local.timestamp;
  // The maximum uint32 epoch is reserved as the open schedule's upper bound.
  if (epoch <= 0 || static_cast<uint64_t>(epoch) >= UINT32_MAX) return 0;
  const auto check = ESPTime::from_epoch_local(epoch);
  if (check.year != year || check.month != month || check.day_of_month != day || check.hour != 0 || check.minute != 0 ||
      check.second != 0)
    return 0;
  return static_cast<uint32_t>(epoch);
}

// Form dates are local YYYYMMDD keys. "Through" maps to the following
// local midnight, including when that day has 23 or 25 hours.
inline uint32_t contract_date_boundary(uint32_t date, bool through = false) {
  const uint32_t at =
      contract_midnight(static_cast<int>(date / 10000U), static_cast<int>(date / 100U % 100U), date % 100U);
  if (!at || !through) return at;
  auto local = ESPTime::from_epoch_local(at);
  local.increment_day();
  return contract_midnight(local.year, local.month, local.day_of_month);
}

// Parse civil date keys without converting them to UTC timestamps.
inline bool parse_tariff_date_price_fields(std::string_view row, uint32_t& from, uint32_t& end, int32_t& price) {
  if (row.size() > 30U) return false;
  const auto number = [](std::string_view field, auto& value) {
    if (field.empty()) return false;
    const auto parsed = std::from_chars(field.data(), field.data() + field.size(), value);
    return parsed.ec == std::errc{} && parsed.ptr == field.data() + field.size();
  };
  const auto first = row.find(',');
  const auto second = first == std::string_view::npos ? first : row.find(',', first + 1U);
  if (first != 8 || second == std::string_view::npos) return false;
  const auto end_date = row.substr(first + 1U, second - first - 1U);
  return (end_date == "0" || end_date.size() == 8) && number(row.substr(0, first), from) && number(end_date, end) &&
         (end_date == "0" || end != 0) && number(row.substr(second + 1U), price) && price >= -MAX_PRICE &&
         price <= MAX_PRICE;
}

// Vaste prijs, EnergyZero met inkoopvergoeding of normaal/dal met uren en schema.
inline bool parse_contract_type(std::string_view extra, FixedContract& row) {
  if (extra == "dynamic") {
    row.type = ContractType::ENERGYZERO;
  } else {
    const auto comma = extra.find(',');
    const auto mode = extra.substr(0, comma);
    if (comma == std::string_view::npos || (mode != "daily" && mode != "nl")) return false;
    row.type = mode == "daily" ? ContractType::DUAL_DAILY : ContractType::DUAL_NL;
    extra.remove_prefix(comma + 1);
    const auto read = [&](auto& value, bool last) {
      if (extra.empty()) return false;
      const auto* end = extra.data() + extra.size();
      auto result = std::from_chars(extra.data(), end, value);
      if (result.ec != std::errc{}) return false;
      if (last) return result.ptr == end;
      if (result.ptr == end || *result.ptr != ',') return false;
      extra.remove_prefix(result.ptr - extra.data() + 1);
      return true;
    };
    if (!read(row.off_price, false) || !read(row.off_start, false) || !read(row.off_end, true)) return false;
  }
  return row.valid_rate();
}

// Transport form rows: start,through,micro-euros[,mode[,off_price,start_hour,end_hour]];... . Through can be 0
// (no explicit end). The device, not the browser, resolves local dates.
// An empty *present* field means cancel all future rows; never use this for
// a missing field. The caller still enforces the revision and edit rules.
inline bool parse_fixed_contract_rows(std::string_view input, FixedContract* output, size_t capacity, size_t& count) {
  count = 0;
  if (input.size() > capacity * 54U || (!input.empty() && !output)) return false;
  size_t decoded = 0;
  while (!input.empty()) {
    if (decoded == capacity) return false;
    const auto next = input.find(';');
    uint32_t from{}, through{};
    int32_t price{};
    const auto row = input.substr(0, next);
    const auto second = row.find(',', 9);
    if (second == std::string_view::npos) return false;
    const auto extra = row.find(',', second + 1);
    if (!parse_tariff_date_price_fields(row.substr(0, extra), from, through, price)) return false;
    const auto start = contract_date_boundary(from);
    const auto end = through ? contract_date_boundary(through, true) : 0U;
    if (!start || (through && (!end || end <= start))) return false;
    FixedContract entry{start, end, price};
    if (extra != std::string_view::npos && !parse_contract_type(row.substr(extra + 1), entry)) return false;
    output[decoded++] = entry;
    if (next == std::string_view::npos) {
      count = decoded;
      return true;
    }
    input.remove_prefix(next + 1U);
    if (input.empty()) return false;
  }
  return true;
}

}  // namespace esphome::openquatt_energy_history::costs
