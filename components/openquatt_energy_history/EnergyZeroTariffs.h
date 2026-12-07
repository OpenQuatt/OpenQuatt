#pragma once

#include <ArduinoJson.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "EnergyHistoryCosts.h"

namespace esphome::openquatt_energy_history::costs::energyzero {

enum class Carrier { ELECTRICITY, GAS };
constexpr size_t MAX_QUARTERS = 292;  // Yesterday, today and tomorrow, including a 25-hour day.
constexpr size_t MAX_GAS_DAYS = 3;
constexpr size_t MAX_GAS_PERIODS = MAX_GAS_DAYS + 1;
constexpr size_t MAX_RESPONSE_BYTES = 192 * 1024;

// A small buffered reader for ArduinoJson. The client supplies a bounded
// chunk read (negative on error, zero on EOF); no full response is buffered.
class BodyReader {
 public:
  using Pull = int (*)(void*, char*, size_t);
  BodyReader(Pull pull, void* context) : pull_(pull), context_(context) {}

  int read() {
    if (position_ == available_) {
      if (done_ || failed_) return -1;
      const auto count = pull_(context_, buffer_, sizeof(buffer_));
      if (count < 0 || static_cast<size_t>(count) > sizeof(buffer_) ||
          static_cast<size_t>(count) > MAX_RESPONSE_BYTES - total_) {
        failed_ = true;
        return -1;
      }
      if (count == 0) {
        done_ = true;
        return -1;
      }
      total_ += count;
      available_ = count;
      position_ = 0;
    }
    return static_cast<unsigned char>(buffer_[position_++]);
  }

  size_t readBytes(char* out, size_t count) {
    size_t i = 0;
    for (; i < count; ++i) {
      const auto value = read();
      if (value < 0) break;
      out[i] = static_cast<char>(value);
    }
    return i;
  }

  bool finish() {
    for (int c; (c = read()) >= 0;) {
      if (c != ' ' && c != '\n' && c != '\r' && c != '\t') return false;
    }
    return done_ && !failed_;
  }

 private:
  Pull pull_;
  void* context_;
  char buffer_[512]{};
  size_t position_{}, available_{}, total_{};
  bool done_{}, failed_{};
};

// The feed uses UTC ISO timestamps, including on Dutch clock-change days.
inline uint32_t epoch(const char* iso) {
  if (iso == nullptr || std::strlen(iso) != 20 || iso[4] != '-' || iso[7] != '-' || iso[10] != 'T' || iso[13] != ':' ||
      iso[16] != ':' || iso[19] != 'Z')
    return 0;
  const auto number = [iso](size_t pos, size_t count) -> uint32_t {
    unsigned n = 0;
    for (size_t i = pos; i < pos + count; ++i) {
      if (iso[i] < '0' || iso[i] > '9') return UINT32_MAX;
      n = n * 10U + static_cast<unsigned>(iso[i] - '0');
    }
    return n;
  };
  const auto y = number(0, 4), m = number(5, 2), d = number(8, 2), h = number(11, 2), min = number(14, 2);
  if (y < 1970 || y > 2106 || m < 1 || m > 12 || d < 1 || h > 23 || min > 59 || number(17, 2) != 0) return 0;
  const auto leap = [](unsigned year) { return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0); };
  constexpr unsigned month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (d > month_days[m - 1] + (m == 2 && leap(y))) return 0;
  const auto before = [](unsigned year) {
    const auto n = year - 1;
    return n * 365U + n / 4U - n / 100U + n / 400U;
  };
  unsigned days = before(y) - before(1970) + d - 1;
  for (unsigned month = 1; month < m; ++month) days += month_days[month - 1] + (month == 2 && leap(y));
  const auto value = static_cast<uint64_t>(days) * 86400U + h * 3600U + min * 60U;
  return value <= UINT32_MAX ? static_cast<uint32_t>(value) : 0U;
}

inline double price_euros(const char* decimal) {
  if (decimal == nullptr) return NAN;
  const auto length = std::strlen(decimal);
  if (length == 0 || length > 32) return NAN;
  const char* digit = decimal + (*decimal == '-');
  if (*digit < '0' || *digit > '9') return NAN;
  bool dot = false;
  for (; *digit; ++digit) {
    if (*digit == '.' && !dot && digit[1] != '\0') {
      dot = true;
    } else if (*digit < '0' || *digit > '9') {
      return NAN;
    }
  }
  return std::strtod(decimal, nullptr);
}

// Pass the contract fee including VAT in micro-euros; do not tax it again.
inline int32_t add_contract_fee(double base, int32_t fee_micros) {
  if (fee_micros < 0 || fee_micros > MAX_PRICE) return NO_PRICE;
  const auto price = price_micros(base);
  return price != NO_PRICE && price <= MAX_PRICE - fee_micros ? price + fee_micros : NO_PRICE;
}

inline int32_t contract_price(const char* decimal, int32_t fee_micros) {
  return add_contract_fee(price_euros(decimal), fee_micros);
}

inline unsigned dutch_tax_year(uint32_t seconds) {
  // New Year's midnight is in CET; the summer offset cannot affect the year.
  const auto shifted = static_cast<time_t>(seconds) + 3600;
  struct tm date{};
  return gmtime_r(&shifted, &date) ? static_cast<unsigned>(1900 + date.tm_year) : 0U;
}

inline uint32_t dutch_new_year(unsigned year) {
  char utc[21];
  const int count = std::snprintf(utc, sizeof(utc), "%04u-01-01T00:00:00Z", year);
  const auto utc_midnight = count == 20 ? epoch(utc) : 0U;
  return utc_midnight > 3600U ? utc_midnight - 3600U : 0U;
}

// Caller owns a bounded transport and strict-PSRAM ArduinoJson allocator.
// The result is a scratch candidate: publish only after complete validation.
template <typename Reader>
size_t parse_periods(Reader& reader, ArduinoJson::Allocator& arena, Carrier carrier, int32_t fee_micros,
                     TariffPeriod* output, size_t capacity) {
  if (output == nullptr || capacity == 0) return 0;
  ArduinoJson::JsonDocument filter(&arena), document(&arena);
  const bool gas = carrier == Carrier::GAS;
  for (const char* key : {"all_in_with_vat", "base_with_vat"}) {
    if (!gas && std::strcmp(key, "base_with_vat") == 0) break;
    auto selected = filter[key][0];
    selected["start"] = true;
    selected["end"] = true;
    selected["price"]["value"] = true;
  }
  if (filter.overflowed() ||
      ArduinoJson::deserializeJson(document, reader, ArduinoJson::DeserializationOption::Filter(filter),
                                   ArduinoJson::DeserializationOption::NestingLimit(6)) ||
      document.overflowed())
    return 0;
  const auto series = document["all_in_with_vat"].template as<ArduinoJson::JsonArrayConst>();
  const auto base = document["base_with_vat"].template as<ArduinoJson::JsonArrayConst>();
  if (series.size() > capacity || series.size() > (gas ? MAX_GAS_DAYS : MAX_QUARTERS) ||
      (gas && series.size() != base.size()))
    return 0;
  struct GasDay {
    uint32_t start{}, end{};
    double market{};
    int32_t tax{};
    unsigned year{};
  };
  GasDay days[MAX_GAS_DAYS]{};
  size_t count = 0;
  auto base_row = base.begin();
  for (const auto row : series) {
    const auto start = epoch(row["start"].as<const char*>()), end = epoch(row["end"].as<const char*>());
    if (start == 0 || end <= start) return 0;
    const auto duration = end - start;
    const auto* value = row["price"]["value"].as<const char*>();
    if (gas) {
      if (start % 3600U != 0 || (duration != 82800U && duration != 86400U && duration != 90000U) ||
          epoch((*base_row)["start"].as<const char*>()) != start ||
          epoch((*base_row)["end"].as<const char*>()) != end || (count != 0 && days[count - 1].end > start))
        return 0;
      const auto market = price_euros((*base_row)["price"]["value"].as<const char*>());
      const auto tax = price_micros(price_euros(value) - market);
      if (tax < 0) return 0;
      days[count++] = {start, end, market, tax, dutch_tax_year(start)};
      ++base_row;
    } else {
      if (duration != 900U || start % 900U != 0) return 0;
      const auto price = contract_price(value, fee_micros);
      if (price == NO_PRICE) return 0;
      output[count++] = {start, end, price};
    }
  }
  if (gas) {
    const size_t day_count = count;
    count = 0;
    for (size_t i = 0; i < day_count; ++i) {
      const auto& day = days[i];
      for (uint32_t start = day.start; start < day.end;) {
        const auto year = dutch_tax_year(start);
        const auto boundary = dutch_new_year(year + 1U);
        const auto end = boundary > start && boundary < day.end ? boundary : day.end;
        int32_t tax = NO_PRICE;
        // EnergyZero applies a tax year's amount to the whole market day.
        // Use that amount only for the matching Dutch civil year. No known
        // tax for the new year yet means no all-in price for that slice.
        for (size_t j = 0; j < day_count; ++j) {
          if (days[j].year != year) continue;
          if (tax != NO_PRICE && tax != days[j].tax) return 0;
          tax = days[j].tax;
        }
        if (tax != NO_PRICE) {
          const auto price = add_contract_fee(day.market + static_cast<double>(tax) / UNITS, fee_micros);
          if (price == NO_PRICE || count == capacity) return 0;
          output[count++] = {start, end, price};
        }
        start = end;
      }
    }
  }
  return valid_tariff_periods(output, count) && reader.finish() ? count : 0;
}

}  // namespace esphome::openquatt_energy_history::costs::energyzero
