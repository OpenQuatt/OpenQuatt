#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace esphome::openquatt_energy_history {

inline constexpr uint32_t BOILER_ELECTRIC_FLAG = 1U << 31U;
inline constexpr uint32_t BOILER_MAX_HEAT_WH = 8790000U;
inline constexpr uint32_t BOILER_MAX_RATE = 32766U;
// Version 1 of the historical estimate. Same useful heat assumption as the Power House trial.
inline constexpr uint32_t BOILER_GAS_HEAT_WH_PER_M3 = 8790U;
inline constexpr uint32_t BOILER_ELECTRIC_HEAT_WH_PER_KWH = 1000U;

struct BoilerCostDay {
  uint32_t date;
  uint32_t heat_wh;
  uint32_t rate_code;

  bool operator==(const BoilerCostDay& other) const {
    return date == other.date && heat_wh == other.heat_wh && rate_code == other.rate_code;
  }
};

inline bool energy_history_date_valid(uint32_t date) {
  const uint32_t year = date / 10000U;
  const uint32_t month = date / 100U % 100U;
  const uint32_t day = date % 100U;
  constexpr uint8_t month_days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return year >= 2020U && year <= 2099U && month >= 1U && month <= 12U && day >= 1U &&
         day <= month_days[month - 1U] + static_cast<uint32_t>(month == 2U && year % 4U == 0U);
}

inline bool boiler_cost_rate_valid(uint32_t rate_code) {
  return (rate_code & ~BOILER_ELECTRIC_FLAG) <= BOILER_MAX_RATE;
}

inline bool boiler_cost_day_valid(const BoilerCostDay& row) {
  return energy_history_date_valid(row.date) && row.heat_wh > 0U && row.heat_wh <= BOILER_MAX_HEAT_WH &&
         boiler_cost_rate_valid(row.rate_code);
}

inline bool parse_boiler_uint(std::string_view field, uint32_t& out) {
  const auto result = std::from_chars(field.data(), field.data() + field.size(), out);
  return result.ec == std::errc{} && result.ptr == field.data() + field.size();
}

inline bool parse_boiler_cost_day(std::string_view input, BoilerCostDay& row) {
  const auto date_end = input.find('|');
  if (date_end != 8U) return false;
  const auto heat_end = input.find('|', date_end + 1U);
  return heat_end != std::string_view::npos && parse_boiler_uint(input.substr(0, date_end), row.date) &&
         parse_boiler_uint(input.substr(date_end + 1U, heat_end - date_end - 1U), row.heat_wh) &&
         parse_boiler_uint(input.substr(heat_end + 1U), row.rate_code) && boiler_cost_day_valid(row);
}

inline bool parse_boiler_cost_target(std::string_view input, uint32_t& sequence, BoilerCostDay& row) {
  const auto sequence_end = input.find('|');
  if (sequence_end == std::string_view::npos) return false;
  const auto date_end = input.find('|', sequence_end + 1U);
  return date_end != std::string_view::npos && parse_boiler_uint(input.substr(0, sequence_end), sequence) &&
         parse_boiler_uint(input.substr(sequence_end + 1U, date_end - sequence_end - 1U), row.date) &&
         energy_history_date_valid(row.date) && parse_boiler_uint(input.substr(date_end + 1U), row.rate_code) &&
         boiler_cost_rate_valid(row.rate_code);
}

enum class BoilerCostWrite { WRITTEN, DUPLICATE, CONFLICT, SOURCE_CONFLICT, FULL, ERROR };

template <size_t Capacity>
class BoilerCostJournal {
 public:
  static constexpr size_t SLOT_BYTES = 16U;
  using Slot = std::array<uint32_t, SLOT_BYTES / sizeof(uint32_t)>;

  template <typename Read>
  bool load(Read read) {
    count_ = cursor_ = oldest_ = newest_ = 0;
    ready_ = false;
    constexpr size_t page_count = 16U;
    Slot page[page_count];
    for (size_t first = 0; first < Capacity; first += page_count) {
      const auto count = std::min(page_count, Capacity - first);
      if (!read(first * SLOT_BYTES, page, count * SLOT_BYTES)) return false;
      for (size_t i = 0; i < count; ++i) {
        const auto& slot = page[i];
        if (erased_(slot)) continue;
        cursor_ = first + i + 1U;
        const BoilerCostDay value{slot[0], slot[1], slot[2]};
        if (slot == encode_(value) && boiler_cost_day_valid(value) && allowed_(value) == BoilerCostWrite::WRITTEN) {
          remember_(value);
        }
      }
    }
    ready_ = true;
    return true;
  }

  template <typename Read, typename Write>
  BoilerCostWrite append(BoilerCostDay row, Read read, Write write) {
    if (!ready_ || !boiler_cost_day_valid(row)) return BoilerCostWrite::ERROR;
    const auto allowed = allowed_(row);
    if (allowed != BoilerCostWrite::WRITTEN) return allowed;
    if (cursor_ == Capacity) return BoilerCostWrite::FULL;
    const auto slot = encode_(row);
    const auto offset = cursor_ * SLOT_BYTES;
    Slot actual{};
    // Verify even when the flash driver could not acknowledge the write.
    write(offset, slot.data(), sizeof(slot));
    if (!read(offset, actual.data(), sizeof(actual))) {
      ready_ = false;
      return BoilerCostWrite::ERROR;
    }
    if (!erased_(actual)) ++cursor_;
    if (actual != slot) return BoilerCostWrite::ERROR;
    remember_(row);
    return BoilerCostWrite::WRITTEN;
  }

  bool ready() const { return ready_; }
  size_t count() const { return count_; }
  uint32_t oldest() const { return oldest_; }
  uint32_t newest() const { return newest_; }
  size_t available() const { return Capacity - cursor_; }
  BoilerCostDay row(size_t index) const { return rows_[index]; }

 private:
  static bool erased_(const Slot& slot) { return slot == Slot{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX}; }

  static Slot encode_(const BoilerCostDay& value) {
    Slot slot{value.date, value.heat_wh, value.rate_code, 0};
    uint32_t crc = 0xE9316B8DU;  // Version 1 of the boiler cost day record.
    for (const auto word : {value.date, value.heat_wh, value.rate_code}) {
      crc ^= word;
      for (unsigned bit = 0; bit < 32U; ++bit) {
        crc = (crc >> 1U) ^ ((crc & 1U) == 0U ? 0U : 0xEDB88320U);
      }
    }
    slot[3] = ~crc;
    return slot;
  }

  const BoilerCostDay* find_(uint32_t date) const {
    const auto* end = rows_ + count_;
    const auto* row = std::find_if(rows_, end, [date](const BoilerCostDay& entry) { return entry.date == date; });
    return row == end ? nullptr : row;
  }

  BoilerCostWrite allowed_(const BoilerCostDay& incoming) const {
    const auto* current = find_(incoming.date);
    if (!current) return BoilerCostWrite::WRITTEN;
    if (((current->rate_code ^ incoming.rate_code) & BOILER_ELECTRIC_FLAG) != 0U)
      return BoilerCostWrite::SOURCE_CONFLICT;
    return *current == incoming ? BoilerCostWrite::DUPLICATE : BoilerCostWrite::CONFLICT;
  }

  void remember_(const BoilerCostDay& value) {
    oldest_ = oldest_ ? std::min(oldest_, value.date) : value.date;
    newest_ = std::max(newest_, value.date);
    rows_[count_++] = value;
  }

  BoilerCostDay rows_[Capacity];
  size_t count_{0}, cursor_{0};
  uint32_t oldest_{0}, newest_{0};
  bool ready_{false};
};

}  // namespace esphome::openquatt_energy_history
