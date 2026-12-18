#pragma once

#include <cstddef>
#include <cstring>
#include <string_view>

#include "ContractTariffs.h"

namespace esphome::openquatt_energy_history::costs {

// One timeline within the NVS catalogue. The calendar remains in its original
// zone, and the meter uses its already resolved UTC boundaries.
struct ContractTariffRecord {
  static constexpr uint32_t VERSION = 2U;
  static constexpr size_t CAPACITY = 8U;
  uint32_t version{VERSION};
  uint32_t revision{};
  uint32_t floor{};
  uint32_t count{};
  char zone[48]{};
  FixedContract entries[CAPACITY]{};

  const FixedContract* latest_plan(uint32_t epoch) const {
    for (size_t i = count; i > 0; --i) {
      const auto& row = entries[i - 1];
      if (row.scheduled() && row.starts_at <= epoch) return &row;
    }
    return nullptr;
  }

  const FixedContract* at(uint32_t epoch) const {
    for (size_t i = count; i > 0; --i) {
      const auto& row = entries[i - 1];
      if (row.starts_at <= epoch) return !row.ends_at || epoch < row.ends_at ? &row : nullptr;
    }
    return nullptr;
  }
};
static_assert(sizeof(FixedContract) == 20 && sizeof(ContractTariffRecord) == 224);

inline std::string_view contract_record_zone(const ContractTariffRecord& record) {
  const size_t size = strnlen(record.zone, sizeof(record.zone));
  return size == sizeof(record.zone) ? std::string_view{} : std::string_view(record.zone, size);
}

inline bool valid_contract_record(const ContractTariffRecord& record, std::string_view zone, TariffPeriod* schedule) {
  if (record.version != ContractTariffRecord::VERSION || record.revision == 0 || zone.empty() ||
      contract_record_zone(record) != zone ||
      !compile_fixed_contracts(record.entries, record.count, schedule, ContractTariffRecord::CAPACITY))
    return false;
  for (size_t i = 0; i < record.count; ++i)
    if (record.entries[i].type != ContractType::FIXED && !record.entries[i].history_only) return false;
  if (record.floor == 0) return true;
  for (size_t i = 0; i < record.count; ++i) {
    if (record.floor == record.entries[i].starts_at || record.floor == record.entries[i].ends_at) return true;
  }
  return false;
}

inline bool same_contract_entries(const ContractTariffRecord& record, const FixedContract* entries, size_t count) {
  if (record.count != count || count > ContractTariffRecord::CAPACITY || (count && !entries)) return false;
  for (size_t i = 0; i < count; ++i) {
    const auto& a = record.entries[i];
    const auto& b = entries[i];
    if (a.starts_at != b.starts_at || a.ends_at != b.ends_at || !a.same_rate(b)) return false;
  }
  return true;
}

// Verwijder precies één opgeslagen periode. Neem de andere regels met hun
// interne kenmerken over zonder ze opnieuw uit formulierwaarden op te bouwen.
inline bool stage_contract_removal(const ContractTariffRecord& current, uint32_t start, ContractTariffRecord& staged) {
  if (!start || !current.count || current.count > ContractTariffRecord::CAPACITY) return false;
  const auto count = current.count - 1U;
  size_t i = 0;
  while (i < current.count && current.entries[i].starts_at != start) ++i;
  if (i == current.count) return false;
  staged = current;
  for (; i < count; ++i) staged.entries[i] = current.entries[i + 1];
  staged.entries[count] = FixedContract{};
  --staged.count;
  return true;
}

// Bij een correctie mag alleen de gekozen regel veranderen. Een opvolger
// begrenst ook een periode waarvoor geen einddatum werd ingevuld.
inline bool stage_contract_row_edit(const ContractTariffRecord& current, uint32_t original_start, uint32_t now,
                                    const FixedContract* entries, size_t count, ContractTariffRecord& staged,
                                    bool past) {
  if (!entries || count != current.count || count > ContractTariffRecord::CAPACITY || now < current.floor) return false;
  for (size_t i = 0; i < count; ++i) {
    if (current.entries[i].starts_at != original_start) continue;
    const auto expired = [&](const FixedContract& row) {
      const auto end = i + 1 < count && (!row.ends_at || current.entries[i + 1].starts_at < row.ends_at)
                           ? current.entries[i + 1].starts_at
                           : row.ends_at;
      return end && end <= now;
    };
    if (past) {
      if (!expired(current.entries[i]) || !expired(entries[i]) || (entries[i].ends_at > now)) return false;
    } else if (current.at(now) != &current.entries[i] || !current.entries[i].history_only) {
      return false;
    }
    staged = current;
    staged.entries[i] = entries[i];
    // Verplaatsen naar de toekomst stopt het huidige tarief. Een nieuwe planning is een aparte keuze.
    staged.entries[i].history_only =
        current.entries[i].scheduled() && entries[i].starts_at <= now ? FixedContract::SCHEDULED : 1U;
    return same_contract_entries(staged, entries, count);
  }
  return false;
}

// Stage, don't apply. Only a verified single-key commit may replace the
// runtime copy. The caller must pass the controller's qualified time, and
// require the caller's expected revision to prevent a lost edit.
inline bool stage_contract_edit(const ContractTariffRecord& current, uint32_t expected_revision, uint32_t now_utc,
                                std::string_view zone, const FixedContract* entries, size_t count,
                                ContractTariffRecord& staged, uint32_t schedule_start = 0) {
  if ((!current.revision && (current.count || current.floor)) || current.revision != expected_revision ||
      current.revision == UINT32_MAX || now_utc == 0 || now_utc == UINT32_MAX || now_utc < current.floor ||
      zone.empty() || zone.size() >= sizeof(current.zone) || zone.find('\0') != std::string_view::npos)
    return false;
  TariffPeriod schedule[ContractTariffRecord::CAPACITY];
  if (count > ContractTariffRecord::CAPACITY || (count && !entries) || (schedule_start && schedule_start <= now_utc))
    return false;
  if (current.revision && !valid_contract_record(current, zone, schedule)) return false;

  // Een nieuwe lopende periode is een registratie. Activering is een aparte keuze.
  size_t old_index = 0;
  for (size_t i = 0; i < count && entries[i].starts_at <= now_utc; ++i) {
    const auto& next = entries[i];
    if (old_index < current.count && current.entries[old_index].starts_at == next.starts_at) {
      const auto& old = current.entries[old_index++];
      if (!old.same_rate(next) || (old.ends_at != next.ends_at && ((old.ends_at && old.ends_at <= now_utc) ||
                                                                   (next.ends_at && next.ends_at <= now_utc))))
        return false;
    } else if (old_index < current.count && current.entries[old_index].starts_at < next.starts_at) {
      return false;
    }
  }
  if (old_index < current.count && current.entries[old_index].starts_at <= now_utc) return false;

  ContractTariffRecord candidate;
  candidate.revision = current.revision + 1U;
  candidate.floor = current.floor;
  candidate.count = static_cast<uint32_t>(count);
  std::memcpy(candidate.zone, zone.data(), zone.size());
  old_index = 0;
  bool scheduled = false;
  for (size_t i = 0; i < count; ++i) {
    auto& next = candidate.entries[i] = entries[i];
    while (old_index < current.count && current.entries[old_index].starts_at < next.starts_at) ++old_index;
    const auto* old = old_index < current.count && current.entries[old_index].starts_at == next.starts_at
                          ? &current.entries[old_index]
                          : nullptr;
    next.history_only = old ? old->history_only : 1U;
    if (next.starts_at == schedule_start) {
      next.history_only = FixedContract::SCHEDULED;
      scheduled = true;
    } else if (old && old->scheduled() && next.starts_at > now_utc &&
               (next.ends_at != old->ends_at || !next.same_rate(*old))) {
      next.history_only = 1U;
    } else if (next.type != ContractType::FIXED && !next.history_only) {
      next.history_only = 1U;
    }
  }
  if (schedule_start && !scheduled) return false;
  if (!valid_contract_record(candidate, zone, schedule)) return false;
  staged = candidate;
  return true;
}

// One durable value for both timelines, so a change to both has one commit point.
struct ContractUse {
  uint32_t since{};
  uint16_t millis{};
  uint8_t expired{};
  uint8_t reserved{};

  uint64_t boundary_ms() const { return uint64_t(since) * 1000U + millis; }

  const FixedContract* selected(const ContractTariffRecord& record, uint64_t utc_ms) const {
    if (!since || expired || utc_ms < boundary_ms() || utc_ms / 1000U >= UINT32_MAX) return nullptr;
    const auto* row = record.at(since);
    return row == record.at(static_cast<uint32_t>(utc_ms / 1000U)) ? row : nullptr;
  }
};

struct ContractTariffCatalog {
  static constexpr uint32_t VERSION = 4U;
  uint32_t version{VERSION};
  ContractTariffRecord records[2]{};
  ContractUse use[2]{};

  void dynamic_source(size_t i, bool& enabled, int32_t& fee) const {
    if (!use[i].since) return;
    const auto* row = records[i].at(use[i].since);
    enabled = !use[i].expired && row && row->type == ContractType::ENERGYZERO;
    fee = enabled ? row->price : NO_PRICE;
  }

  uint32_t revision() const { return std::max(records[0].revision, records[1].revision); }

  bool valid(std::string_view zone) const {
    if (version != VERSION || !revision()) return false;
    TariffPeriod schedule[ContractTariffRecord::CAPACITY];
    for (const auto& record : records) {
      if (record.revision ? !valid_contract_record(record, zone, schedule)
                          : record.version != ContractTariffRecord::VERSION || record.count || record.floor)
        return false;
    }
    for (size_t i = 0; i < 2; ++i) {
      const auto& link = use[i];
      if (link.reserved) return false;
      if (link.millis >= 1000 || link.expired > 1 || (!link.since && (link.millis || link.expired))) return false;
      if (link.since && !link.expired && (!records[i].at(link.since) || !records[i].at(link.since)->history_only))
        return false;
    }
    for (size_t i = 0; i < records[1].count; ++i)
      if (records[1].entries[i].dual()) return false;
    return true;
  }
};
static_assert(offsetof(ContractTariffCatalog, use) == 452 && sizeof(ContractTariffCatalog) == 468);

// A schedule is applied only once, on a qualified clock, and before pricing either carrier.
inline bool stage_contract_switches(const ContractTariffCatalog& current, uint64_t utc_ms, ContractClockInterval clock,
                                    ContractTariffCatalog& next) {
  if (!clock.permits() || utc_ms / 1000U >= UINT32_MAX) return false;
  const auto epoch = static_cast<uint32_t>(utc_ms / 1000U);
  bool changed = false;
  next = current;
  for (size_t i = 0; i < 2; ++i) {
    const auto& use = current.use[i];
    if (utc_ms < use.boundary_ms() || epoch < current.records[i].floor) continue;
    const auto& record = current.records[i];
    const auto* planned = record.latest_plan(epoch);
    if (planned && planned->starts_at > use.since) {
      const bool current_plan = planned == record.at(epoch);
      next.use[i] = {planned->starts_at, 0, static_cast<uint8_t>(!current_plan)};
      // Also bound the predecessor when the controller missed this plan while offline.
      for (size_t j = 1; j <= static_cast<size_t>(planned - record.entries); ++j) {
        const auto& successor = record.entries[j];
        if (!successor.scheduled() || successor.starts_at <= use.since) continue;
        auto& predecessor = next.records[i].entries[j - 1];
        if (!predecessor.ends_at || predecessor.ends_at > successor.starts_at)
          predecessor.ends_at = successor.starts_at;
      }
      changed = true;
    } else if (use.since && !use.expired && !use.selected(current.records[i], utc_ms)) {
      next.use[i].expired = 1;
      changed = true;
    }
  }
  if (!changed || current.revision() == UINT32_MAX) return false;
  for (size_t i = 0; i < 2; ++i)
    if (next.use[i].since != current.use[i].since) next.records[i].revision = current.revision() + 1U;
  return true;
}

}  // namespace esphome::openquatt_energy_history::costs
