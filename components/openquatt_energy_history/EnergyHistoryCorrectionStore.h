#pragma once

#include <cstring>
#include <new>

#include "EnergyHistoryCorrectionReader.h"

namespace esphome::openquatt_energy_history::correction {

// Versie 2 gebruikt de zes vrije bytes voor methode, daluren en dalprijs.
// Version 3 uses two spare bits for the hourly pricing basis. The blob size is unchanged.
static_assert(static_cast<uint8_t>(Method::REPRICE_AVERAGE) < 8);
struct BoundRule {
  uint64_t selection{};
  uint32_t from{}, until{};
  int32_t rate{};
  uint32_t epoch{};
  uint8_t carrier{};
  uint8_t from_contract{}, reserved[6]{};

  Rule rule() const {
    Rule out{from, until, rate, static_cast<Carrier>(carrier), from_contract == 1U};
    out.method = static_cast<Method>(reserved[0] >> 5);
    out.off_start = reserved[0] & 31U;
    out.off_end = reserved[1] & 31U;
    out.basis = static_cast<DualBasis>(reserved[1] >> 5);
    std::memcpy(&out.off_rate, reserved + 2, sizeof(out.off_rate));
    return out;
  }
};

struct RuleRecord {
  static constexpr uint32_t MAGIC = 0x3152434f;  // OCR1
  uint32_t magic{MAGIC};
  uint16_t version{1};
  uint8_t count{}, reserved{};
  uint32_t revision{}, archive_epoch{1};
  std::array<BoundRule, MAX_RULES> entries{};
  uint32_t reserved_tail{}, checksum{};
};

static_assert(sizeof(BoundRule) == 32);
static_assert(sizeof(RuleRecord) == 536 && offsetof(RuleRecord, checksum) == 532);

inline uint32_t record_checksum(const RuleRecord& record) {
  return costs::crc32_bytes(reinterpret_cast<const uint8_t*>(&record), offsetof(RuleRecord, checksum));
}

inline bool valid_record(const RuleRecord& record) {
  if (record.magic != RuleRecord::MAGIC || (record.version < 1 || record.version > 3) || record.reserved ||
      record.reserved_tail || record.count > MAX_RULES || !record.archive_epoch ||
      record.checksum != record_checksum(record))
    return false;
  uint16_t version = 1;
  for (size_t i = 0; i < MAX_RULES; ++i) {
    const auto& entry = record.entries[i];
    if (i >= record.count) {
      const BoundRule empty{};
      if (std::memcmp(&entry, &empty, sizeof(entry))) return false;
      continue;
    }
    const auto rule = entry.rule();
    if (rule.basis != DualBasis::LEGACY)
      version = 3;
    else if (rule.method != Method::LEGACY && version < 2)
      version = 2;
    if (!entry.epoch || entry.epoch > record.archive_epoch || entry.from_contract > 1U ||
        rule.method == Method::COMPARE || !rule.valid(21000101U))
      return false;
    for (size_t j = 0; j < i; ++j) {
      const auto& prior = record.entries[j];
      if (entry.carrier == prior.carrier && entry.from < prior.until && prior.from < entry.until) return false;
    }
  }
  return record.version == version;
}

enum class LoadResult : uint8_t { FOUND, MISSING, ERROR };
enum class SaveResult : uint8_t { SAVED, UNCHANGED, STALE, INVALID, CONFLICT, UNAVAILABLE, UNCONFIRMED, BUSY };

struct RuleListing {
  struct Entry {
    Rule rule;
    bool needs_review{};  // A new archive epoch always needs a new preview.
  };
  uint32_t revision{};
  size_t count{};
  std::array<Entry, MAX_RULES> entries{};
};

struct PendingCorrection {
  Rule rule;
  std::optional<Rule> replace;
  ArchiveEvidence evidence;
  uint32_t revision{}, archive_epoch{};
};

// Store contract (NVS donor): load reads active blob with a fresh handle and
// rejects wrong length; stage writes one whole blob, commit closes transaction.
// Adapter must discard/close a failed stage or commit. The controller serializes
// writers; the caller must revalidate archive evidence and block energy writers
// through confirmation, before exposing a committed result.
class Corrections {
 public:
  template <typename Store>
  bool restore(Store& store) {
    usable_ = false;
    switch (store.load(record_)) {
      case LoadResult::MISSING:
        new (&record_) RuleRecord{};
        break;
      case LoadResult::FOUND:
        if (!valid_record(record_)) return false;
        break;
      case LoadResult::ERROR:
        return false;
    }
    return usable_ = true;
  }

  std::optional<uint32_t> revision() const {
    return usable_ ? std::optional<uint32_t>{record_.revision} : std::nullopt;
  }

  bool list(RuleListing& output) const {
    output.count = 0;
    output.revision = 0;
    if (!usable_) return false;
    output.revision = record_.revision;
    output.count = record_.count;
    for (size_t i = 0; i < output.count; ++i) {
      const auto& entry = record_.entries[i];
      output.entries[i] = {entry.rule(), entry.epoch != record_.archive_epoch};
    }
    return true;
  }

  bool has_bound_rules() const {
    return usable_ && std::any_of(record_.entries.begin(), record_.entries.begin() + record_.count,
                                  [this](const auto& entry) { return entry.epoch == record_.archive_epoch; });
  }

  std::optional<PendingCorrection> preview(const Rule& rule, std::optional<Rule> replace,
                                           const ArchiveEvidence& evidence, uint32_t today) const {
    if (!usable_ || rule.method == Method::COMPARE || !rule.valid(today) || !evidence.priceable ||
        !(evidence.rule == rule))
      return {};
    return PendingCorrection{rule, replace, evidence, record_.revision, record_.archive_epoch};
  }

  template <typename Store>
  SaveResult confirm(Store& store, const PendingCorrection& preview, const ArchiveEvidence& fresh, uint32_t today) {
    if (!usable_) return SaveResult::UNAVAILABLE;
    if (preview.rule.method == Method::COMPARE || !preview.rule.valid(today) || !fresh.priceable ||
        !(fresh.rule == preview.rule))
      return SaveResult::INVALID;
    if (!(preview.evidence == fresh) || preview.archive_epoch != record_.archive_epoch) return SaveResult::STALE;
    const auto& rule = preview.rule;
    size_t index = record_.count, identical = record_.count;
    for (size_t i = 0; i < record_.count; ++i) {
      const auto& old = record_.entries[i];
      if (old.rule() == rule && old.epoch == record_.archive_epoch && old.selection == fresh.selection) {
        identical = i;
        continue;
      }
      if (preview.replace && old.rule() == *preview.replace)
        index = i;
      else if (old.rule().carrier == rule.carrier && rule.from < old.until && old.from < rule.until)
        return SaveResult::CONFLICT;
    }
    if (identical != record_.count) return index == record_.count ? SaveResult::UNCHANGED : SaveResult::CONFLICT;
    if (preview.revision != record_.revision) return SaveResult::STALE;
    if (index == record_.count && (preview.replace || record_.count == MAX_RULES)) return SaveResult::CONFLICT;
    auto& next = candidate_;
    next = record_;
    if (index == next.count) ++next.count;
    next.entries[index] = {fresh.selection,
                           rule.from,
                           rule.until,
                           rule.rate,
                           record_.archive_epoch,
                           static_cast<uint8_t>(rule.carrier),
                           static_cast<uint8_t>(rule.from_contract),
                           {}};
    auto* extension = next.entries[index].reserved;
    extension[0] = (static_cast<uint8_t>(rule.method) << 5) | rule.off_start;
    extension[1] = (static_cast<uint8_t>(rule.basis) << 5) | rule.off_end;
    std::memcpy(extension + 2, &rule.off_rate, sizeof(rule.off_rate));
    return save_(store, next);
  }

  template <typename Store>
  SaveResult undo(Store& store, const Rule& expected, uint32_t revision) {
    if (!usable_) return SaveResult::UNAVAILABLE;
    if (revision != record_.revision) return SaveResult::STALE;
    auto& next = candidate_;
    next = record_;
    for (size_t i = 0; i < next.count; ++i) {
      if (!(next.entries[i].rule() == expected)) continue;
      next.entries[i] = next.entries[--next.count];
      next.entries[next.count] = {};
      return save_(store, next);
    }
    return SaveResult::UNCHANGED;
  }

  // Preflight hard gate for a destructive clear/replacement restore. Only
  // proceed with the archive mutation if the new epoch was confirmed.
  template <typename Store>
  SaveResult invalidate_archive(Store& store, uint32_t revision) {
    if (!usable_) return SaveResult::UNAVAILABLE;
    if (revision != record_.revision) return SaveResult::STALE;
    if (record_.archive_epoch == UINT32_MAX) return SaveResult::INVALID;
    auto& next = candidate_;
    next = record_;
    ++next.archive_epoch;
    return save_(store, next);
  }

  std::optional<Rule> find(Carrier carrier, uint32_t date) const {
    if (!usable_) return {};
    for (size_t i = 0; i < record_.count; ++i) {
      const auto& entry = record_.entries[i];
      if (entry.rule().carrier == carrier && entry.from <= date && date < entry.until) return entry.rule();
    }
    return {};
  }

  // Before using an overlay, obtain FRESH READY evidence for the entire stored
  // interval. The local date alone and the volatile archive revision are not
  // durable identity. Dormant rules stay removable or explicitly replaceable.
  bool applies(const Rule& rule, const ArchiveEvidence& evidence) const {
    if (!usable_ || !evidence.priceable || !(evidence.rule == rule)) return false;
    for (size_t i = 0; i < record_.count; ++i) {
      const auto& entry = record_.entries[i];
      if (entry.rule() == rule && entry.epoch == record_.archive_epoch && entry.selection == evidence.selection)
        return true;
    }
    return false;
  }

 private:
  template <typename Store>
  SaveResult save_(Store& store, RuleRecord& next) {
    if (next.revision == UINT32_MAX) return SaveResult::INVALID;
    ++next.revision;
    next.version = 1;
    for (size_t i = 0; i < next.count; ++i) {
      const auto rule = next.entries[i].rule();
      if (rule.basis != DualBasis::LEGACY)
        next.version = 3;
      else if (rule.method != Method::LEGACY && next.version < 2)
        next.version = 2;
    }
    next.checksum = record_checksum(next);
    if (!valid_record(next)) return SaveResult::INVALID;
    if (!store.stage(next) || !store.commit() || store.load(record_) != LoadResult::FOUND ||
        std::memcmp(&record_, &next, sizeof(next)) != 0) {
      // A transport/commit/read-back failure does not prove which whole
      // version persisted. Do not use any overlay until explicit reload.
      usable_ = false;
      return SaveResult::UNCONFIRMED;
    }
    return SaveResult::SAVED;
  }

  RuleRecord record_{};
  // The controller stores Corrections in PSRAM and serializes all writers.
  RuleRecord candidate_{};
  bool usable_{};
};

}  // namespace esphome::openquatt_energy_history::correction
