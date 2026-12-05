#include <cassert>
#include <string_view>

namespace {
struct FakeGeneration {
  bool has_state() const { return false; }
  std::string_view current_option() const { return {}; }
};
}  // namespace
#define id(value) \
  FakeGeneration {}
#include "openquatt/includes/performance/oq_stooklijn_cost_model.h"
#undef id

namespace {
using namespace oq_stooklijn_cost;

const Unit v1{oq_odu::Variant::V1, {30, 39, 49, 55, 61, 67, 72, 79, 85, 90}, true};
const Unit v2{oq_odu::Variant::V2_NEW_MODEL, {20, 26, 30, 36, 40, 45, 48, 52, 55, 60, 65, 68, 72}, true};

Measurements sample(uint64_t ms) {
  Measurements input;
  input.inlet.observe(32.0f, ms, true);
  input.supply.observe(35.0f, ms, true);
  input.flow.observe(1000.0f, ms, true);
  input.target_c = 35.0f;
  input.outside_c = 7.0f;
  input.regime = 2;
  input.source_mode = 28;  // Boiler heat supplies the same hydronic boundary.
  input.outside_fresh = true;
  return input;
}

void check_stable_and_stale_load() {
  StableLoad load;
  for (uint64_t ms = 5000; ms < 65000; ms += 5000)
    assert(load.update(ms, sample(ms), 4186.0f).status == Status::WAITING_STABLE);
  const auto steady = load.update(65000, sample(65000), 4186.0f);
  assert(steady.status == Status::READY);
  assert(std::abs(steady.watts - 3488.33f) < 1.0f);

  auto expired = sample(70000);
  expired.inlet.received_ms = 39999;
  assert(load.update(70000, expired, 4186.0f).status == Status::STALE_COP);
  assert(load.update(75000, sample(75000), 4186.0f).status == Status::WAITING_STABLE);

  auto incomplete = sample(80000);
  incomplete.supply.revoke(80000);
  assert(load.update(80000, incomplete, 4186.0f).status == Status::MISSING_COP);
  auto held_outside = sample(85000);
  held_outside.outside_fresh = false;
  held_outside.outside_stale = true;
  assert(load.update(85000, held_outside, 4186.0f).status == Status::STALE_COP);

  for (uint64_t ms = 90000; ms < 150000; ms += 5000)
    assert(load.update(ms, sample(ms), 4186.0f).status == Status::WAITING_STABLE);
  auto external = sample(150000);
  external.external_target = true;
  assert(load.update(150000, external, 4186.0f).status == Status::WAITING_STABLE);
  assert(load.update(170000, external, 4186.0f).status == Status::WAITING_STABLE);
}

void check_model_costs() {
  const auto price = tariffs::resolve_fixed(0.32f);
  const auto w35 = model_at_load(v1, {}, 7, 35, 3500, 1000, 4186);
  const auto w55 = model_at_load(v1, {}, 7, 55, 3500, 1000, 4186);
  assert(w35.active_units == 1 && w55.active_units == 1);
  const auto hp = compare(3500, w35.electric_w, 0, price, 0.09, 0.10);
  const auto boiler = compare(3500, w55.electric_w, 0, price, 0.09, 0.10);
  assert(hp.status == Status::HEAT_PUMP && boiler.status == Status::BOILER);
  assert(std::abs(hp.hp_eur_per_kwh_heat - 0.067624) < 0.00001);
  assert(std::abs(boiler.hp_eur_per_kwh_heat - 0.119300) < 0.00001);
  assert(compare(3500, w35.electric_w, 0, price, 0.07, 0.10).status == Status::EQUAL);
  assert(compare(3500, 0, 0, price, 0.09, 0.10).status == Status::MISSING_COP);

  assert(model_at_load(v1, v1, 7, 35, 7200, 1000, 4186).active_units == 2);
  assert(model_at_load(v2, v2, 7, 45, 10000, 1200, 4186).active_units == 2);
  assert(model_at_load(v1, {}, 7, 56, 3500, 1000, 4186).active_units == 0);
  assert(model_at_load(v1, {}, 0, 30, 3500, 1000, 4186).active_units == 0);
  assert(model_at_load(v2, {}, 7, 71, 3500, 1000, 4186).active_units == 0);
  auto excluded = v1;
  excluded.hz[3] = 0;
  assert(model_at_load(excluded, {}, 7, 35, 3500, 1000, 4186).active_units == 0);
}

void check_tariff_availability() {
  const uint32_t quarter = tariffs::kStart2027;
  const auto dynamic = tariffs::resolve_dynamic(0.10f, quarter, 0.199f);
  assert(price_status(dynamic, quarter, false) == Status::READY);
  assert(price_status(dynamic, quarter - 1, false) == Status::STALE_PRICE);
  assert(price_status(dynamic, quarter + tariffs::kQuarterSeconds, true) == Status::STALE_PRICE);
  assert(price_status({}, quarter, false) == Status::MISSING_PRICE);
  assert(price_status({}, quarter, true) == Status::STALE_PRICE);
  for (const auto start : {tariffs::kStart2026, tariffs::kStart2027}) {
    assert(price_status(tariffs::resolve_dynamic(0.1f, start, 0), start, false) == Status::READY);
  }
  assert(price_status(tariffs::resolve_dynamic(0.1f, tariffs::kStart2028, 0), tariffs::kStart2028, false) ==
         Status::MISSING_PRICE);
  const auto negative = tariffs::resolve_dynamic(-0.2f, quarter, 0.03f);
  assert(negative.eur_kwh < 0 && price_status(negative, quarter, false) == Status::READY);
  assert(compare(3500, 1000, 0, negative, 0.09, 0.10).hp_eur_per_kwh_heat < 0);
  const auto zero = tariffs::resolve_dynamic(-0.1f, quarter, 0.1f * tariffs::kVatMultiplier);
  assert(zero.eur_kwh == 0 && price_status(zero, quarter, false) == Status::READY);
  assert(price_status(tariffs::resolve_fixed(0), quarter, false) == Status::MISSING_PRICE);
  assert(price_status(tariffs::resolve_fixed(-0.1f), quarter, false) == Status::MISSING_PRICE);
  assert(price_status(tariffs::resolve_dynamic(-0.2f, quarter, -0.01f), quarter, false) == Status::MISSING_PRICE);
  auto corrupt = dynamic;
  corrupt.source = static_cast<tariffs::PriceSource>(255);
  assert(price_status(corrupt, quarter, true) == Status::MISSING_PRICE);
  corrupt = dynamic;
  corrupt.range.low_eur_kwh = corrupt.eur_kwh + 0.01f;
  assert(price_status(corrupt, quarter, false) == Status::UNBOUNDED_PRICE);
  assert(valid_gas_price(0.7911) && valid_gas_price(25));
  assert(!valid_gas_price(0) && !valid_gas_price(-1) && !valid_gas_price(25.01) && !valid_gas_price(NAN));
}
}  // namespace

int main() {
  check_stable_and_stale_load();
  check_model_costs();
  check_tariff_availability();
}
