#pragma once

#include "oq_ph_learning_platform.h"

#if OQ_PH_LEARNING_CORE_AVAILABLE

#include "oq_ph_learning_journal.h"

namespace oq_power_house::learning {

constexpr uint64_t kJournalSaveIntervalMs = 60ULL * 60ULL * 1000ULL;
constexpr uint64_t kJournalDailySaveIntervalMs = 15ULL * 60ULL * 1000ULL;
constexpr uint32_t kClockRecoveryToleranceS = 120U;

inline bool clock_recovery_time_matches(uint32_t epoch, uint32_t reference_epoch) {
  if (epoch == 0 || reference_epoch == 0) return false;
  const uint32_t delta = epoch > reference_epoch ? epoch - reference_epoch : reference_epoch - epoch;
  return delta <= kClockRecoveryToleranceS;
}

// Reset has one outcome: both slots erased, or an explicit failure. There are
// no alternate tombstones, NVS transactions or background recovery attempts.
template <typename EraseAll, typename Read>
inline bool erase_learning_journal(EraseAll erase_all, Read read) {
  if (!erase_all()) return false;
  uint8_t header[kLearningJournalHeaderBytes];
  for (size_t slot = 0; slot < 2; ++slot) {
    if (!read(slot, header, sizeof(header))) return false;
    for (uint8_t byte : header)
      if (byte != 0xFFU) return false;
  }
  return true;
}

// Concrete A/B store. Allocate with the runtime in PSRAM. An I/O failure disables
// persistence for this boot; collecting in RAM continues. No retry state machine.
struct LearningJournalStore {
  uint8_t bytes[2][kLearningJournalMaxBytes]{};
  bool available = false;
  bool loaded = false;
  bool known_empty = false;
  int active_slot = -1;
  uint32_t sequence = 0;
  size_t persisted_records = 0;
  uint32_t persisted_latest_end_epoch = 0;
  uint32_t persisted_revision = 0;
  uint32_t persisted_thermal_samples = 0;
  uint32_t persisted_daily_checkpoint_epoch = 0;
  uint32_t persisted_daily_start_epoch = 0;
  uint32_t wait_for_clock_epoch_s = 0;
  size_t waiting_slot_size = 0;
  uint64_t last_write_ms = 0;
  uint64_t last_daily_write_ms = 0;
  const char* status = "not_initialized";

  void setup(bool storage_available) {
    available = storage_available;
    status = available ? "waiting_for_context" : "storage_unavailable";
  }

  // Check without a clock and without making an empty journal eligible for restore.
  template <typename Read>
  void probe_empty(Read read) {
    known_empty = false;
    if (!available) return;
    for (size_t slot = 0; slot < 2; ++slot) {
      if (!read(slot, bytes[slot], sizeof(bytes[slot]))) return;
      for (uint8_t byte : bytes[slot])
        if (byte != 0xffU) return;
    }
    known_empty = true;
  }

  void request_reset() { status = "reset_pending"; }

  LearningJournalSlotView clock_journal() const {
    if (!available || loaded || wait_for_clock_epoch_s == 0 || active_slot < 0 || waiting_slot_size == 0) return {};
    return {bytes[active_slot], waiting_slot_size};
  }

  LearningJournalSlotView clock_backup() const {
    // The operator keeps a copy of both journals before either is changed.
    return clock_journal().bytes ? LearningJournalSlotView{reinterpret_cast<const uint8_t*>(&bytes), sizeof(bytes)}
                                 : LearningJournalSlotView{};
  }

  LearningJournalSlotView previous_clock_journal(const LearningJournalSlotView& backup) const {
    if (!clock_journal().bytes || !backup.bytes || backup.size != sizeof(bytes)) return {};
    return slot_view_(backup.bytes + (1 - active_slot) * sizeof(bytes[0]));
  }

  bool matches_clock_backup(const LearningJournalSlotView& backup, const PassiveContextView& context,
                            const QualityConfig& quality) const {
    if (!clock_journal().bytes || !backup.bytes || backup.size != sizeof(bytes)) return false;
    const size_t slot_size = sizeof(bytes[0]);
    if (memcmp(backup.bytes + active_slot * slot_size, bytes[active_slot], slot_size) != 0) return false;
    const auto* previous = bytes[1 - active_slot];
    const auto* saved_previous = backup.bytes + (1 - active_slot) * slot_size;
    const auto saved_slot = slot_view_(saved_previous);
    const auto saved = inspect_learning_journal(saved_slot, context.bytes, context.size, UINT32_MAX, quality);
    const bool saved_usable = saved.status == LearningJournalStatus::OK;
    // Refuse before erasing a valid companion that could not be accepted on
    // retry. Ordinary journal loading still permits older calibration contexts.
    if (saved_usable && (saved.sequence >= sequence || saved.context_size != context.size ||
                         memcmp(saved_slot.bytes + kLearningJournalHeaderBytes, context.bytes, context.size) != 0))
      return false;
    if (memcmp(saved_previous, previous, slot_size) == 0) return true;

    // The source is unchanged. An interrupted write may have damaged the
    // destination even if it was already unusable in the original backup.
    // A different, valid destination must always be preserved.
    const auto live = inspect_learning_journal(slot_view_(previous), context.bytes, context.size, UINT32_MAX, quality);
    return live.status != LearningJournalStatus::OK;
  }

  template <typename Read>
  bool load(const PassiveContextView& context, const QualityConfig& quality, uint32_t epoch, Read read,
            LearningJournalRecords& records, uint64_t now_ms = 0) {
    if (loaded || !available || epoch == 0 || epoch < wait_for_clock_epoch_s) return false;
    wait_for_clock_epoch_s = 0;
    waiting_slot_size = 0;
    active_slot = -1;
    sequence = 0;
    loaded = true;
    LearningJournalSlotView slots[2];
    for (size_t slot = 0; slot < 2; ++slot) {
      if (!read(slot, bytes[slot], sizeof(bytes[slot]))) return fail("restore_failed");
      slots[slot] = slot_view_(bytes[slot]);
    }
    const auto selected = select_learning_journal_slot(slots[0], slots[1], context.bytes, context.size, epoch, quality);
    if (selected.status == LearningJournalStatus::CLOCK_BEFORE_JOURNAL) {
      loaded = false;
      wait_for_clock_epoch_s = selected.metadata.minimum_clock_epoch_s;
      active_slot = selected.selected_slot;
      sequence = selected.metadata.sequence;
      if (active_slot >= 0) waiting_slot_size = slots[active_slot].size;
      status = "waiting_for_clock";
      return false;
    }
    // Distinct valid copies with the same sequence are not an empty archive.
    // Leave them untouched instead of letting the next save overwrite one.
    if (selected.status == LearningJournalStatus::AMBIGUOUS_SEQUENCE) return fail("ambiguous_sequence");
    if (selected.status != LearningJournalStatus::OK) {
      status = "no_compatible_history";
      return false;
    }
    active_slot = selected.selected_slot;
    sequence = selected.metadata.sequence;
    persisted_records = selected.metadata.record_count;
    records = {slots[active_slot], selected.metadata.context_size, selected.metadata.record_count};
    persisted_latest_end_epoch = records.record_count == 0 ? 0 : records[records.record_count - 1].end_epoch_s;
    persisted_daily_checkpoint_epoch = records.daily_checkpoint_epoch();
    persisted_daily_start_epoch = records.daily_checkpoint_start_epoch();
    last_write_ms = last_daily_write_ms = now_ms;
    status = "restored";
    return true;
  }

  template <typename Erase, typename Write, typename Read>
  bool recover_clock(const LearningJournalSlotView& confirmed_backup, const LearningDatasetView& dataset,
                     const QualityConfig& quality, uint32_t epoch, uint32_t reference_epoch, uint64_t now_ms,
                     Erase erase, Write write, Read read, const ThermalModelState* thermal = nullptr,
                     uint32_t thermal_epoch = 0) {
    if (!clock_recovery_time_matches(epoch, reference_epoch) || epoch >= wait_for_clock_epoch_s ||
        (dataset.record_count == 0 && (!thermal || thermal->accepted_samples == 0)) ||
        !matches_clock_backup(confirmed_backup, dataset.context, quality))
      return false;
    // Keep the source slot intact. A verified next generation on the other
    // slot lets boot continue even while the original still looks too new.
    loaded = true;
    if (!save(dataset, quality, epoch, now_ms, 0, erase, write, read, thermal, thermal_epoch, nullptr, true)) {
      loaded = false;
      return false;
    }
    wait_for_clock_epoch_s = 0;
    waiting_slot_size = 0;
    return true;
  }

  bool save_due(uint64_t now_ms, size_t record_count, uint32_t revision, uint32_t thermal_samples = 0,
                uint32_t latest_end_epoch = 0, const SegmentAccumulator* daily = nullptr, bool force = false) const {
    if (!available || !loaded) return false;
    if (force) return true;
    const uint32_t daily_epoch = daily != nullptr && daily->active ? daily->last_epoch_s : 0;
    // Discarding or completing a day must durably clear its old checkpoint,
    // otherwise the next reboot could resurrect the discarded accumulator.
    if (persisted_daily_checkpoint_epoch != 0 &&
        (daily_epoch == 0 || daily->start_epoch_s != persisted_daily_start_epoch))
      return true;
    const bool daily_dirty = daily_epoch != persisted_daily_checkpoint_epoch;
    const bool history_dirty = record_count != persisted_records || latest_end_epoch != persisted_latest_end_epoch ||
                               revision != persisted_revision || thermal_samples != persisted_thermal_samples;
    const bool daily_due = last_daily_write_ms == 0 || (now_ms >= last_daily_write_ms &&
                                                        now_ms - last_daily_write_ms >= kJournalDailySaveIntervalMs);
    const bool history_due =
        last_write_ms == 0 || (now_ms >= last_write_ms && now_ms - last_write_ms >= kJournalSaveIntervalMs);
    return (daily_dirty && daily_due) || (history_dirty && history_due);
  }

  template <typename Erase, typename Write, typename Read>
  bool save(const LearningDatasetView& dataset, const QualityConfig& quality, uint32_t epoch, uint64_t now_ms,
            uint32_t revision, Erase erase, Write write, Read read, const ThermalModelState* thermal = nullptr,
            uint32_t thermal_epoch = 0, const SegmentAccumulator* daily = nullptr, bool force = false) {
    const uint32_t thermal_samples = thermal != nullptr ? thermal->accepted_samples : 0;
    // At full capacity, append+evict changes the newest record while the count
    // stays constant. Completed records are immutable and ordered by time.
    const uint32_t latest_end_epoch =
        dataset.records != nullptr && dataset.record_count > 0 && dataset.record_count <= kMaxSegmentRecords
            ? dataset.records[dataset.record_count - 1].end_epoch_s
            : 0;
    if (!save_due(now_ms, dataset.record_count, revision, thermal_samples, latest_end_epoch, daily, force))
      return false;
    if (sequence == UINT32_MAX) return fail("sequence_exhausted");
    // A break can discard and reseed in one tick. Clear the stored day first;
    // checkpointing the replacement still observes the 15-minute write budget.
    const SegmentAccumulator* checkpoint = daily;
    if (!force && persisted_daily_checkpoint_epoch != 0 && daily != nullptr && daily->active &&
        daily->start_epoch_s != persisted_daily_start_epoch)
      checkpoint = nullptr;
    const int slot = active_slot == 0 ? 1 : 0;
    size_t size = 0;
    if (encode_learning_journal(dataset, quality, sequence + 1, epoch, bytes[slot], sizeof(bytes[slot]), size, thermal,
                                thermal_epoch, checkpoint) != LearningJournalStatus::OK)
      return fail("encode_failed");
    // A write can be durable even if its acknowledgement or readback fails.
    known_empty = false;
    // The previous flash slot is untouched. Reuse its RAM cache for readback.
    if (!erase(slot) || !write(slot, bytes[slot], size) || !read(slot, bytes[1 - slot], size) ||
        memcmp(bytes[slot], bytes[1 - slot], size) != 0)
      return fail("save_failed");
    active_slot = slot;
    ++sequence;
    persisted_records = dataset.record_count;
    persisted_latest_end_epoch = latest_end_epoch;
    persisted_revision = revision;
    persisted_thermal_samples = thermal_samples;
    persisted_daily_checkpoint_epoch = checkpoint != nullptr && checkpoint->active ? checkpoint->last_epoch_s : 0;
    persisted_daily_start_epoch = checkpoint != nullptr && checkpoint->active ? checkpoint->start_epoch_s : 0;
    last_write_ms = now_ms;
    last_daily_write_ms = now_ms;
    status = "saved_verified";
    return true;
  }

  template <typename EraseAll, typename Read>
  bool reset(EraseAll erase_all, Read read) {
    loaded = true;
    wait_for_clock_epoch_s = 0;
    waiting_slot_size = 0;
    known_empty = false;
    if (!erase_learning_journal(erase_all, read)) return fail("reset_failed");
    known_empty = true;
    available = true;
    active_slot = -1;
    sequence = 0;
    persisted_records = 0;
    persisted_latest_end_epoch = 0;
    persisted_revision = 0;
    persisted_thermal_samples = 0;
    persisted_daily_checkpoint_epoch = 0;
    persisted_daily_start_epoch = 0;
    last_write_ms = 0;
    last_daily_write_ms = 0;
    status = "cleared";
    return true;
  }

 private:
  static LearningJournalSlotView slot_view_(const uint8_t* slot) {
    learning_journal_detail::Reader header{slot, kLearningJournalMaxBytes};
    header.position = 8;
    const size_t size = learning_journal_detail::read_u32(header);
    return {slot, size <= kLearningJournalMaxBytes ? size : 0};
  }

  bool fail(const char* reason) {
    available = false;
    status = reason;
    return false;
  }
};

// A one-use software-restart grant, separate from fallible flash invalidation.
// Keep this POD uninitialized in RTC memory; a boot consumes it before collecting.
struct DailyRestartTicket {
  // Mode-tagged grants cannot resume an older, ambiguous checkpoint on the
  // wrong heat path. Legacy grants discard only the unfinished day.
  static constexpr uint32_t kHeatPumpMagic = 0x4F514454U;
  static constexpr uint32_t kSystemMagic = 0x4F514453U;
  uint32_t magic;
  uint32_t sequence;
  uint32_t checkpoint_epoch;
  uint32_t journal_crc;

  void clear() volatile { magic = 0; }

  void remember_system_supply(bool observed) volatile {
    clear();
    sequence = checkpoint_epoch = journal_crc = 0;
    if (observed) magic = kSystemMagic;
  }

  void revoke_checkpoint() volatile { remember_system_supply(magic == kSystemMagic); }

  bool system_supply_observed() const { return magic == kSystemMagic; }

  bool valid_magic() const { return magic == kHeatPumpMagic || system_supply_observed(); }

  bool matches(uint32_t saved_sequence, const LearningJournalRecords& records) const {
    if (!valid_magic() || sequence != saved_sequence || !records.has_daily_checkpoint() ||
        checkpoint_epoch != records.daily_checkpoint_epoch() || records.slot.size < kLearningJournalCrcBytes)
      return false;
    learning_journal_detail::Reader reader{records.slot.bytes, records.slot.size};
    reader.position = records.slot.size - kLearningJournalCrcBytes;
    return journal_crc == learning_journal_detail::read_u32(reader) && reader.ok;
  }

  DailyRestartPolicy recovery_policy(uint32_t saved_sequence, const LearningJournalRecords& records,
                                     bool recovery_allowed) const {
    return recovery_allowed && matches(saved_sequence, records) ? DailyRestartPolicy::VERIFIED_SOFTWARE_RESTART
                                                                : DailyRestartPolicy::STANDARD;
  }

  DailyRestartTicket consume(bool software_restart) volatile {
    const DailyRestartTicket result = software_restart && (magic == kHeatPumpMagic || magic == kSystemMagic)
                                          ? DailyRestartTicket{magic, sequence, checkpoint_epoch, journal_crc}
                                          : DailyRestartTicket{};
    clear();
    return result;
  }

  void arm(const LearningJournalStore& store, bool verified_write, bool supply_observed = false) volatile {
    // Presence is fail-closed state, not permission to recover a checkpoint.
    // Preserve it even when no day is active or flash verification failed.
    remember_system_supply(supply_observed);
    if (!verified_write || !store.available || store.active_slot < 0 || store.active_slot > 1 ||
        store.persisted_daily_checkpoint_epoch == 0)
      return;
    learning_journal_detail::Reader reader{store.bytes[store.active_slot], kLearningJournalMaxBytes};
    reader.position = 8;
    const size_t size = learning_journal_detail::read_u32(reader);
    if (!reader.ok || size < kLearningJournalCrcBytes || size > reader.size) return;
    reader.position = size - kLearningJournalCrcBytes;
    journal_crc = learning_journal_detail::read_u32(reader);
    sequence = store.sequence;
    checkpoint_epoch = store.persisted_daily_checkpoint_epoch;
    if (reader.ok) magic = supply_observed ? kSystemMagic : kHeatPumpMagic;
  }
};
static_assert(sizeof(DailyRestartTicket) == 16U, "Daily restart grant must stay small");

}  // namespace oq_power_house::learning

#endif  // OQ_PH_LEARNING_CORE_AVAILABLE
