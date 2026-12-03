#include <cassert>

#include "openquatt/includes/tariffs/oq_external_tariff_logic.h"

using namespace oq_external_tariffs;

int main() {
  constexpr uint32_t now = 1796300000;
  const auto electricity = parse_quote(Commodity::ELECTRICITY, "-0.123456,EUR-kWh,1796300000,1796300900");
  const auto gas = parse_quote(Commodity::GAS, "1.123,EUR-m3,1796300000,1796300900");
  assert(std::abs(electricity.value + 0.123456) < 1e-12);
  assert(electricity.issued_at == now && electricity.valid_until == now + MAX_VALIDITY_S);
  assert(std::abs(gas.value - 1.123) < 1e-12);
  assert(parse_quote(Commodity::ELECTRICITY, "-10,EUR-kWh,1796300000,1796300001").value == -10);
  assert(parse_quote(Commodity::ELECTRICITY, "10,EUR-kWh,1796300000,1796300001").value == 10);
  assert(parse_quote(Commodity::GAS, "25,EUR-m3,1796300000,1796300001").value == 25);
  const auto zero_gas = parse_quote(Commodity::GAS, "0,EUR-m3,1796300000,1796300001");
  for (const auto payload :
       {"10.000001,EUR-kWh,1796300000,1796300001", "12,EUR-kWh,1796300000,1796300001",
        "0.25,EUR-m3,1796300000,1796300001", "0.25,ct/kWh,1796300000,1796300001", "1e-1,EUR-kWh,1796300000,1796300001",
        "NaN,EUR-kWh,1796300000,1796300001", "0.25,EUR-kWh,4294967296,1796300001",
        "0.25,EUR-kWh,1796300000,1796300001,", "unavailable", "0,25,EUR-kWh,1796300000,1796300001"}) {
    assert(!std::isfinite(parse_quote(Commodity::ELECTRICITY, payload).value));
  }
  assert(!std::isfinite(parse_quote(Commodity::GAS, "-0.01,EUR-m3,1796300000,1796300001").value));

  Channel power, fuel;
  assert(power.ingest(Source::HA, electricity, now, 0) == Ingest::NOT_SELECTED);
  power.select(Source::HA, now);
  fuel.select(Source::API, now);
  assert(!power.current(now, 0).valid() && power.current(now, 0).source == Source::HA);
  assert(power.ingest(Source::API, electricity, now, 50) == Ingest::NOT_SELECTED);
  assert(fuel.ingest(Source::HA, gas, now, 50) == Ingest::NOT_SELECTED);
  assert(power.ingest(Source::HA, electricity, 0, 100) == Ingest::NO_CLOCK);
  assert(power.ingest(Source::HA, electricity, now + 1, 200) == Ingest::ACCEPTED);
  assert(fuel.ingest(Source::API, gas, now + 1, 200) == Ingest::ACCEPTED);
  const auto accepted = power.current(now + 2, 1200);
  assert(accepted.source == Source::HA && accepted.eur_per_unit == electricity.value);
  assert(accepted.valid_from == now + 1 && accepted.valid_until == now + MAX_VALIDITY_S);
  assert(power.ingest(Source::API, {}, now + 2, 1201) == Ingest::NOT_SELECTED);
  assert(power.current(now + 2, 1202).valid());
  assert(power.ingest(Source::HA, electricity, now + 2, 1203) == Ingest::ACCEPTED);
  assert(power.ingest(Source::HA, {-0.21f, now, now + 900}, now + 2, 1203) == Ingest::STALE);
  assert(power.ingest(Source::HA, {-0.25f, now + 2, now + 902}, now + 2, 1204) == Ingest::ACCEPTED);
  assert(power.ingest(Source::HA, electricity, now + 3, 1205) == Ingest::STALE);
  assert(power.current(now + 3, 1206).eur_per_unit == -0.25f);
  assert(power.ingest(Source::HA, {}, now + 4, 1207) == Ingest::INVALID);
  assert(!power.current(now + 4, 1208).valid());
  assert(power.ingest(Source::HA, {-0.25f, now + 2, now + 902}, now + 4, 1209) == Ingest::STALE);
  assert(fuel.current(now + 4, 1210).valid());

  power.select(Source::API, now + 5);
  assert(power.ingest(Source::HA, {-0.25f, now + 5, now + 905}, now + 5, 1211) == Ingest::NOT_SELECTED);
  assert(power.ingest(Source::API, electricity, now + 5, 1212) == Ingest::STALE);
  assert(!power.current(now + 5, 1213).valid());
  assert(power.ingest(Source::API, {-0.30f, now + 5, now + 906}, now + 5, 1214) == Ingest::INVALID);
  assert(power.ingest(Source::API, {-0.30f, now + 6, now + 15}, now + 6, 2000) == Ingest::ACCEPTED);
  assert(power.current(now + 14, 10999).valid());
  assert(!power.current(now + 14, 11000).valid());  // monotonic hard expiry with a slow wall clock
  assert(!power.current(now + 15, 11000).valid());
  assert(!fuel.current(now + 900, 11000).valid());  // UTC can expire a quote before its monotonic cap
  assert(!fuel.current(now + 899, 11000).valid());  // clock correction cannot revive it

  Channel milliseconds;
  milliseconds.select(Source::API, now);
  assert(milliseconds.ingest(Source::API, {0.24f, now, now + 1}, now, 0, 900) == Ingest::ACCEPTED);
  assert(milliseconds.current(now, 99).valid());
  assert(!milliseconds.current(now, 100).valid());
  assert(milliseconds.ingest(Source::API, {0.24f, now + 1, now + 8}, now + 1, 200) == Ingest::ACCEPTED);
  assert(milliseconds.ingest(Source::API, {}, now + 2, 201, 0, true) == Ingest::REVOKED);
  assert(!milliseconds.current(now + 2, 202).valid());
  assert(milliseconds.ingest(Source::API, {0.24f, now + 1, now + 8}, now + 2, 203) == Ingest::STALE);

  Channel restarted;
  restarted.select(Source::HA, 0);
  assert(!restarted.current(now + 900, 0).valid());
  assert(restarted.ingest(Source::HA, electricity, now + 900, 1) == Ingest::STALE);
  assert(restarted.ingest(Source::HA, {-0.25f, now + 902, now + 910}, now + 901, 1) == Ingest::INVALID);
  assert(restarted.ingest(Source::HA, {-0.25f, now + 902, now + 910}, now + 902, 2) == Ingest::ACCEPTED);

  Channel zero;
  zero.select(Source::HA, now);
  assert(!zero.current(now, 0).valid());
  assert(zero.ingest(Source::HA, zero_gas, now, 0) == Ingest::ACCEPTED);
  const auto zero_price = zero.current(now, 0);
  assert(zero_price.valid() && zero_price.eur_per_unit == 0);
  assert(!zero.current(now + 1, 1000).valid());
}
