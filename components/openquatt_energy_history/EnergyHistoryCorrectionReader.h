#pragma once

#include <algorithm>

#include "EnergyHistoryCorrection.h"

namespace esphome::openquatt_energy_history {

class OpenQuattEnergyHistory;

namespace correction {

// Only returned by the real reader at READY. Generation, sequence and revision
// protect a live confirmation; the scoped selection seal can be rechecked after
// reboot or after restoring equivalent records into different flash slots.
struct ArchiveEvidence {
  Rule rule;
  uint64_t selection{};
  uint32_t generation{}, sequence{}, revision{};
  bool priceable{};
  uint32_t hour_sequence{}, hour_slots{};
  std::optional<uint64_t> portable{};

  bool operator==(const ArchiveEvidence& other) const {
    return rule == other.rule && selection == other.selection && generation == other.generation &&
           sequence == other.sequence && revision == other.revision && priceable == other.priceable &&
           hour_sequence == other.hour_sequence && hour_slots == other.hour_slots && portable == other.portable;
  }
};

enum class ReadStatus : uint8_t { BUSY, WORKING, READY, INVALID, STALE, IO_ERROR, UNIDENTIFIABLE };

struct AppliedDay {
  int64_t pico{};
  uint32_t date{}, sequence{};
  int32_t rate{};
  bool estimated{};
};

// The caller owns the scratch span for the reader's entire lifetime. Allocate
// in PSRAM on-device (366 entries at most, 1,464 bytes); flash reads must
// continue to use individual internal-memory records, not this span.
class ArchiveReader {
 public:
  ArchiveReader(const Rule& rule, uint32_t today, uint32_t* scratch, size_t count, uint32_t* hours = nullptr)
      : projection_(rule, today),
        rule_(rule),
        first_ordinal_(day_number(rule.from).value_or(0)),
        date_(rule.from),
        until_(rule.until),
        scratch_(scratch),
        hour_scratch_(hours) {
    if (projection_.expected() && scratch && count >= projection_.expected() && (!rule.dual() || hours)) {
      if (hours) std::fill_n(hours, projection_.expected(), UINT32_MAX);
      std::fill_n(scratch, projection_.expected(), UINT32_MAX);
      status_ = ReadStatus::WORKING;
    }
  }

  ArchiveReader(const ArchiveReader&) = delete;
  ArchiveReader& operator=(const ArchiveReader&) = delete;

 private:
  friend class esphome::openquatt_energy_history::OpenQuattEnergyHistory;
  Projection projection_;
  Rule rule_;
  uint32_t first_ordinal_, date_, until_;
  uint32_t* scratch_;
  uint32_t* hour_scratch_;
  AppliedDay* days_{};
  uint32_t slot_{}, day_{}, slots_{};
  uint32_t generation_{}, sequence_{}, revision_{};
  uint32_t hour_cursor_{}, hour_sequence_{}, hour_slots_{};
  uint32_t absent_{}, unreadable_days_{};
  uint64_t seal_{14695981039346656037ULL};
  uint64_t portable_{seal_};

  void seal_bytes_(const void* input, size_t count) {
    const auto* bytes = static_cast<const uint8_t*>(input);
    for (size_t i = 0; i < count; ++i) portable_ = (portable_ ^ bytes[i]) * 1099511628211ULL;
  }

  void seal_word_(uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8)
      seal_ = (seal_ ^ static_cast<uint8_t>(value >> shift)) * 1099511628211ULL;
  }

  void seal_portable_word_(uint32_t value) { seal_bytes_(&value, sizeof(value)); }

  ArchiveEvidence evidence_() const {
    return {rule_,          seal_,       generation_, sequence_, revision_, projection_.corrected.pico.has_value(),
            hour_sequence_, hour_slots_, portable_};
  }
  ReadStatus status_{ReadStatus::INVALID};

 public:
  struct Result {
    Projection projection;
    uint32_t absent_days, unreadable_days;
    ArchiveEvidence evidence;
  };
};

}  // namespace correction
}  // namespace esphome::openquatt_energy_history
