#include <cassert>

#include "../../components/openquatt_energy_history/EnergyHistoryCorrectionStore.h"
using namespace esphome::openquatt_energy_history::correction;

struct FakeNvs {
  std::optional<RuleRecord> durable, staged;
  bool stage_fail{}, commit_fail{}, ambiguous_commit{}, read_fail{}, bad_readback{};
  unsigned commits{};

  LoadResult load(RuleRecord& record) const {
    if (read_fail) return LoadResult::ERROR;
    if (!durable) return LoadResult::MISSING;
    record = *durable;
    if (bad_readback) record.revision ^= 1U;
    return LoadResult::FOUND;
  }

  bool stage(const RuleRecord& record) {
    if (stage_fail) return false;
    staged = record;
    return true;
  }

  bool commit() {
    assert(staged);
    ++commits;
    if (!commit_fail || ambiguous_commit) durable = staged;
    staged.reset();
    return !commit_fail;
  }
};

int main() {
  constexpr uint32_t today = 20270101;
  constexpr Rule electricity{20261229, 20261231, 0, Carrier::ELECTRICITY, false, Method::AVERAGE},
      gas{20261229, 20261231, -1, Carrier::GAS, false, Method::AVERAGE};
  constexpr Rule overlap{20261230, today, 1, Carrier::ELECTRICITY, false, Method::AVERAGE},
      adjacent{20261231, today, 1, Carrier::ELECTRICITY, false, Method::AVERAGE};
  const auto evidence = [](const Rule& rule, uint64_t source = 100U) {
    return ArchiveEvidence{rule, source, 1, 2, 3, true};
  };
  {
    FakeNvs store;
    Corrections current;
    assert(current.restore(store));
    for (uint32_t day = 1; day <= MAX_RULES; ++day) {
      const Rule rule{20261200 + day, 20261201 + day, 0, Carrier::ELECTRICITY, false, Method::AVERAGE};
      const auto proposal = current.preview(rule, evidence(rule), today);
      assert(proposal && current.confirm(store, *proposal, evidence(rule), today) == SaveResult::SAVED);
    }
    const Rule extra{20261217, 20261218, 0, Carrier::ELECTRICITY, false, Method::AVERAGE},
        existing{20261201, 20261202, 0, Carrier::ELECTRICITY, false, Method::AVERAGE};
    const auto full = current.preview(extra, evidence(extra), today);
    assert(full && current.confirm(store, *full, evidence(extra), today) == SaveResult::CONFLICT);
    const auto same = current.preview(existing, evidence(existing), today);
    assert(same && current.confirm(store, *same, evidence(existing), today) == SaveResult::UNCHANGED);
    assert(store.commits == MAX_RULES);
  }
  {
    FakeNvs store;
    Corrections current;
    assert(current.restore(store));
    const auto save = [&](const Rule& rule) {
      auto proposal = current.preview(rule, evidence(rule), today);
      assert(proposal && current.confirm(store, *proposal, evidence(rule), today) == SaveResult::SAVED);
    };
    save(gas);
    assert(store.durable->version == 3);
    auto legacy = store;
    legacy.durable->version = 2;
    legacy.durable->checksum = record_checksum(*legacy.durable);
    assert(!current.restore(legacy));
    assert(current.restore(store) && current.applies(gas, evidence(gas)));
    auto newer_evidence = evidence(gas);
    newer_evidence.portable = 9999U;
    assert(current.applies(gas, newer_evidence));  // A slot-bound saved correction still works on this archive.

    constexpr Rule dual{20261229, 20261231, 300000, Carrier::ELECTRICITY,         true, Method::NL,
                        23,       7,        -10000, DualBasis::HOURLY_OR_ESTIMATE};
    constexpr Rule compare{20261229, 20261231, 300000, Carrier::ELECTRICITY, false, static_cast<Method>(3)};
    assert(!current.preview(compare, evidence(compare), today));
    save(dual);
    assert(store.durable->version == 3);
    Corrections rebooted;
    assert(rebooted.restore(store) && rebooted.applies(dual, evidence(dual)) && rebooted.applies(gas, evidence(gas)));
    assert(rebooted.undo(store, dual, *rebooted.revision()) == SaveResult::SAVED && store.durable->version == 3);
    assert(current.restore(store) && current.applies(gas, evidence(gas)) && !current.applies(dual, evidence(dual)));
    auto hourly = dual;
    hourly.basis = DualBasis::HOURLY;
    save(hourly);
    assert(store.durable->version == 3);
    auto previous_format = *store.durable;
    previous_format.version = 2;
    previous_format.checksum = record_checksum(previous_format);
    assert(!valid_record(previous_format));
    assert(rebooted.restore(store) && rebooted.applies(hourly, evidence(hourly)) &&
           !rebooted.applies(dual, evidence(dual)));
    assert(rebooted.undo(store, hourly, *rebooted.revision()) == SaveResult::SAVED && store.durable->version == 3);
  }
  for (const auto method : {Method::REPRICE_FIXED, Method::REPRICE_AVERAGE}) {
    const Rule reprice{20261229, 20261231, 300000, Carrier::ELECTRICITY, true, method};
    FakeNvs store;
    Corrections current;
    assert(current.restore(store));
    auto proposal = current.preview(reprice, evidence(reprice), today);
    assert(proposal && current.confirm(store, *proposal, evidence(reprice), today) == SaveResult::SAVED);
    assert(store.durable->version == 3 && store.durable->entries[0].rule() == reprice);
    Corrections restored;
    assert(restored.restore(store) && restored.applies(reprice, evidence(reprice)));
    assert(!restored.applies(reprice, evidence(reprice, 101)));
    auto conflict = restored.preview(electricity, evidence(electricity), today);
    assert(conflict && restored.confirm(store, *conflict, evidence(electricity), today) == SaveResult::CONFLICT);
    assert(restored.undo(store, reprice, *restored.revision()) == SaveResult::SAVED);
    assert(current.restore(store) && !current.find(Carrier::ELECTRICITY, 20261229));
  }
  {
    FakeNvs store;
    Corrections current;
    assert(current.restore(store));
    auto proposal = current.preview(gas, evidence(gas), today);
    assert(proposal && current.confirm(store, *proposal, evidence(gas), today) == SaveResult::SAVED);
    constexpr Rule repriced{20261229, 20261231, 300000, Carrier::ELECTRICITY, true, Method::REPRICE_NL,
                            23,       7,        210000, DualBasis::HOURLY};
    proposal = current.preview(repriced, evidence(repriced), today);
    assert(proposal && current.confirm(store, *proposal, evidence(repriced), today) == SaveResult::SAVED);
    assert(store.durable->version == 4 && store.durable->entries[1].rule() == repriced);
    RuleRecord backup;
    assert(current.snapshot(backup));
    FakeNvs restored_store;
    Corrections copied;
    assert(copied.restore(restored_store));
    assert(copied.restore_snapshot(restored_store, backup, 0) == SaveResult::SAVED);
    assert(restored_store.durable->version == 4 && copied.applies(repriced, evidence(repriced)) &&
           copied.applies(gas, evidence(gas)));
    auto invalid = backup;
    invalid.version = 3;
    invalid.checksum = record_checksum(invalid);
    assert(!valid_record(invalid));
    Corrections rebooted;
    assert(rebooted.restore(store) && rebooted.applies(repriced, evidence(repriced)) &&
           rebooted.applies(gas, evidence(gas)));
    assert(rebooted.undo(store, repriced, *rebooted.revision()) == SaveResult::SAVED);
    assert(store.durable->version == 3 && current.restore(store) && current.applies(gas, evidence(gas)));
    assert(!current.applies(repriced, evidence(repriced)));
  }
  FakeNvs nv;
  Corrections rules;
  assert(!rules.revision() && !rules.preview(electricity, evidence(electricity), today));
  assert(rules.restore(nv) && rules.revision() == 0U);
  const auto p = rules.preview(electricity, evidence(electricity), today);
  assert(p && !nv.durable && !rules.applies(electricity, evidence(electricity)));
  assert(!rules.preview(electricity, evidence(gas), today));
  auto unknown = evidence(electricity);
  unknown.priceable = false;
  assert(!rules.preview(electricity, unknown, today));
  auto changed = evidence(electricity);
  ++changed.revision;
  assert(rules.confirm(nv, *p, changed, today) == SaveResult::STALE && !nv.durable);
  ++changed.generation;
  assert(rules.confirm(nv, *p, changed, today) == SaveResult::STALE && !nv.durable);
  changed = evidence(electricity);
  ++changed.sequence;
  assert(rules.confirm(nv, *p, changed, today) == SaveResult::STALE && !nv.durable);
  assert(rules.confirm(nv, *p, evidence(electricity), today) == SaveResult::SAVED && nv.commits == 1);
  assert(rules.confirm(nv, *p, evidence(electricity), today) == SaveResult::UNCHANGED && nv.commits == 1);
  assert(rules.find(Carrier::ELECTRICITY, 20261230) == electricity);
  assert(!rules.find(Carrier::ELECTRICITY, 20261231));
  assert(rules.applies(electricity, changed));  // after re-reading, volatiles may differ
  assert(!rules.applies(electricity, evidence(electricity, 101)));

  const auto stage = [&](const Rule& rule) {
    const auto request = rules.preview(rule, evidence(rule), today);
    assert(request);
    return rules.confirm(nv, *request, evidence(rule), today);
  };
  assert(stage(overlap) == SaveResult::CONFLICT && nv.commits == 1);
  assert(stage(adjacent) == SaveResult::SAVED);
  assert(stage(gas) == SaveResult::SAVED);
  RuleListing listing;
  assert(rules.list(listing) && listing.count == 3 && listing.revision == 3);
  assert(listing.entries[0].rule == electricity && listing.entries[1].rule == adjacent);
  assert(listing.entries[2].rule == gas && !listing.entries[0].needs_review);

  assert(stage(overlap) == SaveResult::CONFLICT);
  assert(rules.undo(nv, adjacent, *rules.revision()) == SaveResult::SAVED);
  assert(rules.undo(nv, electricity, *rules.revision()) == SaveResult::SAVED);
  assert(stage(overlap) == SaveResult::SAVED);
  assert(!rules.applies(electricity, evidence(electricity)));
  assert(rules.undo(nv, overlap, *rules.revision() - 1) == SaveResult::STALE);
  const auto before_reboot = *rules.revision();

  Corrections reboot;
  assert(reboot.restore(nv) && reboot.revision() == before_reboot);
  assert(reboot.applies(gas, evidence(gas)));
  assert(reboot.undo(nv, overlap, before_reboot) == SaveResult::SAVED);
  assert(!reboot.applies(overlap, evidence(overlap)));
  const auto before_restore = *reboot.revision();
  const auto old_gas = reboot.preview(gas, evidence(gas), today);
  assert(reboot.invalidate_archive(nv, before_restore) == SaveResult::SAVED);
  assert(!reboot.applies(gas, evidence(gas)));  // even a byte-identical archive restored intentionally
  assert(reboot.confirm(nv, *old_gas, evidence(gas), today) == SaveResult::STALE);
  Corrections restored;
  assert(restored.restore(nv) && !restored.applies(gas, evidence(gas)));
  assert(restored.undo(nv, gas, *restored.revision()) == SaveResult::SAVED);
  const auto rebind = restored.preview(gas, evidence(gas, 101), today);
  assert(restored.confirm(nv, *rebind, evidence(gas, 101), today) == SaveResult::SAVED);
  assert(!restored.applies(gas, evidence(gas)) && restored.applies(gas, evidence(gas, 101)));

  // Verify failure and power-cut semantics without touching archived data:
  // old OR new whole record, never a partial set of active overlays.
  for (int failure = 0; failure < 4; ++failure) {
    FakeNvs fault = nv;
    Corrections test;
    assert(test.restore(fault));
    const auto req = test.preview(adjacent, evidence(adjacent), today);
    fault.stage_fail = failure == 0;
    fault.commit_fail = failure == 1 || failure == 3;
    fault.ambiguous_commit = failure == 3;
    fault.bad_readback = failure == 2;
    assert(test.confirm(fault, *req, evidence(adjacent), today) == SaveResult::UNCONFIRMED);
    assert(!test.revision() && !test.applies(gas, evidence(gas, 101)));
    fault.bad_readback = false;
    assert(test.restore(fault));
    assert(test.applies(gas, evidence(gas, 101)));
    assert(test.applies(adjacent, evidence(adjacent)) == (failure >= 2));
  }
  auto record = *nv.durable;
  nv.durable->entries[0].rate ^= 1;
  assert(!rules.restore(nv) && !rules.applies(gas, evidence(gas, 101)));
  nv.durable = record;
  nv.durable->version = 1;
  nv.durable->checksum = record_checksum(*nv.durable);
  assert(!rules.restore(nv));
  nv.durable = record;
  nv.read_fail = true;
  assert(!rules.restore(nv));
}
