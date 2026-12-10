#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string_view>
#include <string>
#include <vector>

#include "../../../components/openquatt_energy_history/EnergyZeroTariffs.h"
#include "../../../components/openquatt_weather/OpenQuattWeatherJson.h"

using namespace esphome::openquatt_energy_history::costs;
using namespace esphome::openquatt_energy_history::costs::energyzero;

size_t parse(const std::string& payload, Carrier kind, int32_t fee, TariffPeriod* periods, size_t capacity,
             size_t scratch = 96 * 1024) {
  std::vector<uint8_t> memory(scratch);
  oq_weather::JsonArena arena(memory.data(), memory.size());
  std::string_view remaining(payload);
  BodyReader reader(
      [](void* context, char* chunk, size_t budget) {
        auto& remaining = *static_cast<std::string_view*>(context);
        const auto count = std::min({remaining.size(), budget, size_t{237}});
        if (count != 0) std::memcpy(chunk, remaining.data(), count);
        remaining.remove_prefix(count);
        return static_cast<int>(count);
      },
      &remaining);
  return parse_periods(reader, arena, kind, fee, periods, capacity);
}

int main(int argc, char** argv) {
  assert(epoch("2026-03-29T01:00:00Z") - epoch("2026-03-29T00:45:00Z") == 900);
  assert(epoch("2026-10-25T01:00:00Z") - epoch("2026-10-25T00:45:00Z") == 900);
  assert(epoch("2027-01-01T00:00:00Z") - epoch("2026-12-31T23:45:00Z") == 900);
  assert(epoch("2026-02-29T05:00:00Z") == 0 && epoch("2028-02-29T05:00:00Z") != 0);
  assert(epoch("2026-01-01T06:00:00+01:00") == 0);
  assert(contract_price("-0.03456789", 30250) == -4318);
  assert(contract_price("0.15", 30250) == 180250);
  for (const auto* invalid : {" 0.1", "12.0.2", "1.", ".5", "NaN", "1e-4", "0x2", "-"}) {
    assert(contract_price(invalid, 0) == NO_PRICE);
  }
  TariffPeriod periods[MAX_QUARTERS]{};
  const std::string gas = R"({"base_with_vat":[
    {"start":"2026-03-28T05:00:00Z","end":"2026-03-29T04:00:00Z","price":{"value":"0.46711"}},
    {"start":"2026-03-29T04:00:00Z","end":"2026-03-30T04:00:00Z","price":{"value":"0.56711"}}],"all_in_with_vat":[
    {"start":"2026-03-28T05:00:00Z","end":"2026-03-29T04:00:00Z","price":{"value":"1.16711"}},
    {"start":"2026-03-29T04:00:00Z","end":"2026-03-30T04:00:00Z","price":{"value":"1.26711"}}]})";
  assert(parse(gas, Carrier::GAS, 88354, periods, MAX_GAS_DAYS) == 2);
  assert(periods[0].ends_at - periods[0].starts_at == 23 * 3600 && periods[0].price == 1255464);
  assert(parse(gas, Carrier::GAS, 0, periods, MAX_GAS_DAYS, 32) == 0);
  const std::string long_gas_day =
      R"({"base_with_vat":[{"start":"2026-10-24T04:00:00Z","end":"2026-10-25T05:00:00Z","price":{"value":"0.4"}}],"all_in_with_vat":[
    {"start":"2026-10-24T04:00:00Z","end":"2026-10-25T05:00:00Z","price":{"value":"1.1"}}]})";
  assert(parse(long_gas_day, Carrier::GAS, 0, periods, MAX_GAS_DAYS) == 1);
  const std::string year = R"({"base_with_vat":[
    {"start":"2025-12-31T05:00:00Z","end":"2026-01-01T05:00:00Z","price":{"value":"0.40"}},
    {"start":"2026-01-01T05:00:00Z","end":"2026-01-02T05:00:00Z","price":{"value":"0.50"}}],"all_in_with_vat":[
    {"start":"2025-12-31T05:00:00Z","end":"2026-01-01T05:00:00Z","price":{"value":"1.10"}},
    {"start":"2026-01-01T05:00:00Z","end":"2026-01-02T05:00:00Z","price":{"value":"1.23"}}]})";
  assert(parse(year, Carrier::GAS, 0, periods, MAX_GAS_PERIODS) == 3);
  assert(periods[0].ends_at == epoch("2025-12-31T23:00:00Z") && periods[0].price == 1'100'000);
  assert(periods[1].starts_at == periods[0].ends_at && periods[1].price == 1'130'000);
  assert(periods[2].starts_at == epoch("2026-01-01T05:00:00Z") && periods[2].price == 1'230'000);
  const std::string electricity = R"({"all_in_with_vat":[
    {"start":"2026-12-31T23:45:00Z","end":"2027-01-01T00:00:00Z","price":{"value":"-0.07"}}]})";
  assert(parse(electricity, Carrier::ELECTRICITY, 0, periods, MAX_QUARTERS) == 1);
  assert(periods[0].price == -70'000);
  assert(parse(electricity + " false", Carrier::ELECTRICITY, 0, periods, MAX_QUARTERS) == 0);
  assert(parse(electricity.substr(0, electricity.size() - 3), Carrier::ELECTRICITY, 0, periods, MAX_QUARTERS) == 0);
  assert(parse(R"({"all_in_with_vat":[]})", Carrier::ELECTRICITY, 0, periods, MAX_QUARTERS) == 0);

  assert(parse(electricity + std::string(MAX_RESPONSE_BYTES, ' '), Carrier::ELECTRICITY, 0, periods, MAX_QUARTERS) ==
         0);
  BodyReader bad_reader([](void*, char*, size_t) { return -1; }, nullptr);
  assert(!bad_reader.finish());

  // Optional live-response fixtures supplied locally: no network dependency in this executable.
  for (int i = 1; i < argc; ++i) {
    const bool is_gas = std::string(argv[i]).find("gas") != std::string::npos;
    std::ifstream file(argv[i]);
    assert(file.good());
    const std::string payload{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    assert(payload.size() <= MAX_RESPONSE_BYTES);
    const auto kind = is_gas ? Carrier::GAS : Carrier::ELECTRICITY;
    const auto n = parse(payload, kind, 0, periods, MAX_QUARTERS);
    assert(n > 0);
    size_t minimum = 1024;
    while (minimum <= 96 * 1024 && parse(payload, kind, 0, periods, MAX_QUARTERS, minimum) != n) minimum += 1024;
    assert(minimum <= 96 * 1024);
    std::printf("%s: %zu periods, %zu response bytes, %zu-byte parser arena\n", is_gas ? "gas" : "electricity", n,
                payload.size(), minimum);
  }
}
