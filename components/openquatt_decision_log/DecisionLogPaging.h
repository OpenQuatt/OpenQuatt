#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace esphome::openquatt_decision_log {

inline constexpr size_t DECISION_LOG_PAGE_RECORDS = 64;

// The position counts accepted inserts, unlike the stored event sequence (which can have gaps).
struct DecisionLogPage {
  enum Field : size_t { BOOT, POSITION, EVENTS_END, BUCKET_REVISION, BOOT_EPOCH, COUNT };
  std::array<uint64_t, COUNT> values{};

  bool decode(std::string_view cursor) {
    if (cursor.empty() || cursor.size() > COUNT * 21) return false;
    for (size_t i = 0; i < COUNT; ++i) {
      const auto separator = cursor.find('.');
      if ((i + 1 == COUNT) != (separator == std::string_view::npos)) return false;
      const auto field = cursor.substr(0, separator);
      const auto result = std::from_chars(field.data(), field.data() + field.size(), this->values[i]);
      if (result.ec != std::errc{} || result.ptr != field.data() + field.size()) return false;
      if (separator != std::string_view::npos) cursor.remove_prefix(separator + 1);
    }
    return true;
  }

  bool available(uint32_t boot, uint64_t written, size_t count, size_t buckets, uint32_t bucket_revision) const {
    const auto position = this->values[POSITION];
    const auto events_end = this->values[EVENTS_END];
    return this->values[BOOT] == boot && this->values[BUCKET_REVISION] == bucket_revision && events_end <= written &&
           position >= written - count && (position < events_end || position - events_end <= buckets);
  }

  bool clock_matches(uint64_t current_boot_epoch) const {
    const auto frozen_boot_epoch = this->values[BOOT_EPOCH];
    if (frozen_boot_epoch == 0 || current_boot_epoch == 0) return frozen_boot_epoch == current_boot_epoch;
    // The independently rounded wall and monotonic clocks can differ by one second.
    return std::max(frozen_boot_epoch, current_boot_epoch) - std::min(frozen_boot_epoch, current_boot_epoch) <= 1;
  }

  uint64_t end(size_t buckets) const { return this->values[EVENTS_END] + buckets; }

  uint64_t page_end(size_t buckets) const {
    return std::min(this->end(buckets), this->values[POSITION] + DECISION_LOG_PAGE_RECORDS);
  }

  static bool index(uint64_t position, uint64_t written, size_t count, size_t& result) {
    const auto oldest = written - count;
    if (position < oldest || position >= written) return false;
    result = static_cast<size_t>(position - oldest);
    return true;
  }
};

}  // namespace esphome::openquatt_decision_log
