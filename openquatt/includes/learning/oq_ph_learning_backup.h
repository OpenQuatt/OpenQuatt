#pragma once

#include "oq_ph_learning_journal.h"

#if OQ_PH_LEARNING_CORE_AVAILABLE

namespace oq_power_house::learning {

struct LearningBackupMerge {
  SegmentRecord records[kMaxSegmentRecords];
  size_t count = 0;
  uint16_t added = 0, existing = 0, skipped = 0;

  bool prepare(const LearningDatasetView& current, const LearningJournalRecords& backup, uint32_t now,
               uint32_t active_day_start) {
    if (current.record_count > kMaxSegmentRecords || (current.record_count && current.records == nullptr)) return false;
    count = current.record_count;
    added = existing = skipped = 0;
    for (size_t i = 0; i < count; ++i) records[i] = current.records[i];
    return add_backup(backup, now, current.context.context_revision, active_day_start);
  }

  bool add_backup(const LearningJournalRecords& backup, uint32_t now, uint32_t context_revision,
                  uint32_t active_day_start) {
    if (backup.record_count > kMaxSegmentRecords) return false;
    for (size_t i = backup.record_count; i > 0; --i) {
      auto incoming = backup[i - 1];
      if (incoming.end_epoch_s > now || now - incoming.end_epoch_s > kMaxRecordAgeS ||
          (active_day_start && incoming.end_epoch_s > active_day_start)) {
        ++skipped;
        continue;
      }
      size_t position = 0;
      while (position < count && records[position].end_epoch_s <= incoming.start_epoch_s) ++position;
      if (position < count && records[position].start_epoch_s < incoming.end_epoch_s) {
        if (records[position].start_epoch_s == incoming.start_epoch_s &&
            records[position].end_epoch_s == incoming.end_epoch_s)
          ++existing;
        else
          ++skipped;
        continue;
      }
      if (count == kMaxSegmentRecords) {
        ++skipped;
        continue;
      }
      for (size_t j = count++; j > position; --j) records[j] = records[j - 1];
      incoming.context_revision = context_revision;
      records[position] = incoming;
      ++added;
    }
    return true;
  }
};

inline bool learning_backup_installation_matches(const LearningJournalSlotView& slot,
                                                 const LearningJournalMetadata& metadata,
                                                 const PassiveContextView& destination) {
  return metadata.context_size == destination.size && destination.bytes && slot.bytes &&
         kLearningJournalHeaderBytes + destination.size <= slot.size &&
         memcmp(slot.bytes + kLearningJournalHeaderBytes, destination.bytes, destination.size) == 0;
}

}  // namespace oq_power_house::learning

#endif
