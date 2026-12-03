#pragma once

#include <charconv>
#include <cmath>
#include <string_view>

#include "../control/oq_input_source_logic.h"

namespace oq_external_tariffs {

using oq_input_source::Source;
enum class Commodity : uint8_t { ELECTRICITY, GAS };
enum class Ingest : uint8_t { ACCEPTED, REVOKED, NOT_SELECTED, INVALID, STALE, NO_CLOCK };
inline constexpr uint32_t MAX_VALIDITY_S = 15 * 60;

template <typename Option>
Source selected_source(const Option& option) {
  if (option == "Home Assistant") return Source::HA;
  if (option == "API input") return Source::API;
  return Source::NONE;
}

struct Quote {
  double value{NAN};
  uint32_t issued_at{0}, valid_until{0};
};

inline bool parse_epoch(std::string_view text, uint32_t& epoch) {
  if (text.empty()) return false;
  const auto* end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, epoch);
  return result.ec == std::errc{} && result.ptr == end && epoch != 0;
}

inline double parse_price(std::string_view text) {
  const bool negative = !text.empty() && text.front() == '-';
  if (negative) text.remove_prefix(1);
  const auto dot = text.find('.');
  const auto whole = text.substr(0, dot);
  uint32_t integer = 0;
  if (whole.empty() || whole.size() > 2) return NAN;
  const auto* end = whole.data() + whole.size();
  const auto integral = std::from_chars(whole.data(), end, integer);
  if (integral.ec != std::errc{} || integral.ptr != end) return NAN;
  double value = static_cast<double>(integer);
  if (dot != std::string_view::npos) {
    const auto fraction = text.substr(dot + 1);
    uint32_t digits = 0;
    if (fraction.empty() || fraction.size() > 6) return NAN;
    end = fraction.data() + fraction.size();
    const auto fractional = std::from_chars(fraction.data(), end, digits);
    if (fractional.ec != std::errc{} || fractional.ptr != end) return NAN;
    constexpr double denominators[]{1, 10, 100, 1000, 10000, 100000, 1000000};
    value += static_cast<double>(digits) / denominators[fraction.size()];
  }
  return negative ? -value : value;
}

// Parse price,unit,issued_at,valid_until as one message. Keep the issue time of
// an invalid price if the envelope is intact so late packets cannot erase a newer quote.
inline Quote parse_quote(Commodity commodity, std::string_view text) {
  if (text.size() > 48) return {};
  const auto first = text.find(',');
  if (first == std::string_view::npos) return {};
  const auto second = text.find(',', first + 1);
  if (second == std::string_view::npos) return {};
  const auto last = text.find(',', second + 1);
  if (last == std::string_view::npos) return {};
  Quote quote;
  if (!parse_epoch(text.substr(second + 1, last - second - 1), quote.issued_at) ||
      !parse_epoch(text.substr(last + 1), quote.valid_until))
    return {};
  const bool electricity = commodity == Commodity::ELECTRICITY;
  const auto unit = text.substr(first + 1, second - first - 1);
  const double value = parse_price(text.substr(0, first));
  if (unit == (electricity ? "EUR-kWh" : "EUR-m3") && value >= (electricity ? -10.0f : 0.0f) &&
      value <= (electricity ? 10.0f : 25.0f))
    quote.value = value;
  return quote;
}

struct CurrentPrice {
  Source source{Source::NONE};
  double eur_per_unit{NAN};
  uint32_t valid_from{0}, valid_until{0};

  bool valid() const { return std::isfinite(eur_per_unit); }
};

class Channel {
 public:
  void select(Source source, uint32_t now) {
    if (source_ == source) return;
    source_ = source;
    selected_at_ = now;
    quote_ = {};
    received_at_ = 0;
  }

  Ingest ingest(Source sender, Quote quote, uint32_t now, uint64_t now_ms, uint16_t subsecond_ms = 0,
                bool revoke = false) {
    if (sender == Source::NONE || sender != source_) return Ingest::NOT_SELECTED;
    current(now, now_ms);
    if (now == 0) return Ingest::NO_CLOCK;
    uint32_t& latest = sender == Source::HA ? latest_ha_ : latest_api_;
    if (revoke) {
      quote_ = {};
      if (now > latest) latest = now;
      return Ingest::REVOKED;
    }
    if (quote.issued_at != 0 && (quote.issued_at < selected_at_ || quote.issued_at < latest ||
                                 (quote.valid_until > quote.issued_at && quote.valid_until <= now)))
      return Ingest::STALE;
    if (latest != 0 && quote.issued_at == latest) {
      return quote_.issued_at == latest && quote.valid_until == quote_.valid_until && quote.value == quote_.value
                 ? Ingest::ACCEPTED
                 : Ingest::STALE;
    }
    if (quote.issued_at != 0 && quote.issued_at <= now) latest = quote.issued_at;
    if (!std::isfinite(quote.value) || quote.issued_at == 0 || quote.issued_at > now ||
        quote.valid_until <= quote.issued_at || quote.valid_until - quote.issued_at > MAX_VALIDITY_S) {
      quote_ = {};
      return Ingest::INVALID;
    }
    quote_ = quote;
    received_at_ = now;
    deadline_ms_ = now_ms + (quote.valid_until - now) * 1000ULL - subsecond_ms;
    return Ingest::ACCEPTED;
  }

  CurrentPrice current(uint32_t now, uint64_t now_ms) {
    // Expiration is sticky. A corrected wall clock cannot revive an expired sample.
    if (now == 0 || now < received_at_ || now >= quote_.valid_until || now_ms >= deadline_ms_) quote_ = {};
    if (!std::isfinite(quote_.value)) return {source_};
    return {source_, quote_.value, received_at_, quote_.valid_until};
  }

 private:
  Source source_{Source::NONE};
  Quote quote_{};
  uint32_t selected_at_{0}, received_at_{0}, latest_ha_{0}, latest_api_{0};
  uint64_t deadline_ms_{0};
};

}  // namespace oq_external_tariffs
