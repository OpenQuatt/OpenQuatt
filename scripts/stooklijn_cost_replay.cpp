// Offline comparison of synthetic steady-state heating scenarios.
#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <string_view>

#include "openquatt/includes/odu/oq_odu_generation.h"
#include "openquatt/includes/performance/oq_stooklijn_cost_logic.h"

// The legacy header also defines firmware wrappers. This replay only uses the pure maps.
namespace {
struct UnusedGeneration {
  bool has_state() const { return false; }
  std::string_view current_option() const { return {}; }
};
}  // namespace
#define id(value) \
  UnusedGeneration {}
#include "openquatt/includes/performance/hp_perf_map.h"
#undef id

namespace {
using oq_odu::Variant;
using namespace std::string_view_literals;
namespace tariffs = oq_electricity_tariffs;
namespace cost = oq_stooklijn_cost;

struct Point {
  double heat_w{};
  double electrical_w{};
};

struct UnitEstimate {
  double electrical_w{};
  bool above_range{};
};

struct UnitConfig {
  Variant variant;
  int last_level;
};

Point v2_point(double hz, double outside_c, double outlet_c) {
  const auto p = oq_v2_model::predict_heating(hz, outside_c, outlet_c);
  return p.valid_running_point() ? Point{p.pth_w, p.pel_w} : Point{};
}

Point v1_point(int level, double outside_c, double outlet_c) {
  using namespace oq_perf_v1;
  // The legacy interpolator clamps outside its axes. Its cold low-supply
  // cells also contain extrapolated COPs. Exclude both from this replay.
  if (outside_c < T_amb_bp[0] || outside_c > T_amb_bp[N_AMB - 1] || outlet_c < T_sup_bp[0] ||
      outlet_c > T_sup_bp[N_SUP - 1] || (outlet_c < 35.0 && outside_c < 2.0)) {
    return {};
  }
  const double heat_w = interp_power_th_w(level, static_cast<float>(outside_c), static_cast<float>(outlet_c));
  const double cop = interp_cop(level, static_cast<float>(outside_c), static_cast<float>(outlet_c));
  if (std::isfinite(heat_w) && heat_w > 0.0 && std::isfinite(cop) && cop > 0.0) return {heat_w, heat_w / cop};
  return {};
}

UnitEstimate estimate_unit(UnitConfig unit, double outside_c, double outlet_c, double load_w) {
  const bool v2 = unit.variant == Variant::V2_OLD_MODEL || unit.variant == Variant::V2_NEW_MODEL;
  const double v2_cap_hz = oq_v2_model::reference_frequency_hz(unit.last_level);
  const auto& v2_frequencies = oq_v2_model::data::FREQUENCY_HZ;
  const int count = v2 ? oq_v2_model::data::N_FREQUENCY : unit.last_level;
  Point previous;
  double maximum_w = 0.0;
  bool complete_range = true;
  // Use all V2 map nodes up to the cap, so reference steps cannot skip a masked node.
  for (int index = 0; index < count; ++index) {
    const double hz = v2 ? std::min(v2_frequencies[index], v2_cap_hz) : 0.0;
    const Point point = v2 ? v2_point(hz, outside_c, outlet_c) : v1_point(index + 1, outside_c, outlet_c);
    if (point.heat_w == 0.0) complete_range = false;
    if (point.heat_w == load_w) return {point.electrical_w, false};
    // Interpolate electrical input at equal heat. A missing level breaks the bracket.
    if (previous.heat_w > 0.0 && previous.heat_w < load_w && load_w < point.heat_w) {
      const double weight = (load_w - previous.heat_w) / (point.heat_w - previous.heat_w);
      return {previous.electrical_w + weight * (point.electrical_w - previous.electrical_w), false};
    }
    if (point.heat_w > maximum_w) maximum_w = point.heat_w;
    previous = point;
    if (v2 && hz == v2_cap_hz) break;
  }
  // An incomplete Solo map cannot establish that the request requires Duo.
  return {0.0, complete_range && load_w > maximum_w};
}

struct Result {
  std::string_view status;
  std::string_view cheaper_source{"-"};
  std::string_view stage{"-"};
  double cop{};
  double hp_eur_per_kwh_heat{};
  double boiler_eur_per_kwh_heat{};
  cost::Band hp_range{};
  cost::Band boiler_range{};
};

Result compare_costs(double load_w, double electrical_w, double alternate_w, std::string_view stage,
                     const tariffs::ResolvedPrice& electricity, double boiler_heat, double relative_error) {
  const auto comparison = cost::compare(load_w, electrical_w, alternate_w, electricity, boiler_heat, relative_error);
  if (!cost::positive(comparison.cop)) return {"invalid_inputs"};
  const std::string_view cheaper =
      comparison.status == cost::Status::EQUAL ? "-" : cost::status_code(comparison.status);
  return {cheaper == "-" ? "overlapping_costs" : "synthetic_comparison",
          cheaper,
          stage,
          comparison.cop,
          comparison.hp_eur_per_kwh_heat,
          comparison.boiler_eur_per_kwh_heat,
          comparison.hp_range,
          comparison.boiler_range};
}

constexpr std::array variant_names{"V1"sv, "V1.5"sv, "V2-old"sv, "V2-new"sv};
constexpr std::array variants{
    Variant::V1,
    Variant::V1_5,
    Variant::V2_OLD_MODEL,
    Variant::V2_NEW_MODEL,
};

Variant variant_for(std::string_view name) {
  for (size_t i = 0; i < variant_names.size(); ++i)
    if (name == variant_names[i]) return variants[i];
  return Variant::UNKNOWN;
}

double number(std::string_view cell) {
  if (cell.empty() || cell.find_first_not_of("0123456789.+-eE") != cell.npos)
    return std::numeric_limits<double>::quiet_NaN();
  const std::string text(cell);
  char* end = nullptr;
  errno = 0;
  const double value = std::strtod(text.c_str(), &end);
  if (errno == ERANGE || end != text.c_str() + text.size() || !std::isfinite(value))
    return std::numeric_limits<double>::quiet_NaN();
  return value;
}

float tariff_number(std::string_view cell) {
  const double value = number(cell);
  if (!(std::abs(value) <= std::numeric_limits<float>::max())) return NAN;
  const auto rounded = static_cast<float>(value);
  return value != 0.0 && rounded == 0.0f ? NAN : rounded;
}

int reference_level(std::string_view cell) {
  const double level = number(cell);
  if (!(level >= 1.0 && level <= oq_perf_v1::N_LVL) || std::trunc(level) != level) return 0;
  return static_cast<int>(level);
}

uint32_t epoch_seconds(std::string_view cell) {
  if (cell.empty()) return 0;
  uint32_t epoch = 0;
  const auto* end = cell.data() + cell.size();
  const auto result = std::from_chars(cell.data(), end, epoch);
  return result.ec == std::errc{} && result.ptr == end ? epoch : 0;
}

struct CapturedTariffs {
  tariffs::ResolvedPrice electricity;
  double gas_eur_m3;
};
using TariffProfiles = std::map<std::string, CapturedTariffs, std::less<>>;

std::string_view tariff_status(const CapturedTariffs& prices, uint32_t epoch) {
  const auto& electricity = prices.electricity;
  if (!cost::valid_gas_price(prices.gas_eur_m3)) return "missing_tariff";
  const auto status = cost::price_status(electricity, epoch, false);
  if (status == cost::Status::READY) return {};
  if (status == cost::Status::STALE_PRICE) return "tariff_not_current";
  if (status == cost::Status::UNBOUNDED_PRICE) return "unbounded_tariff";
  return "missing_tariff";
}

constexpr auto header =
    "case\tactual_source\tregime\tevidence\ttarget_source\toutside_c\teffective_target_c\tload_w\t"
    "flow_lph\todu1\todu1_last_ref_level\todu2\todu2_last_ref_level\ttariff_profile\tevaluated_at_epoch\t"
    "relative_cost_error"sv;
using Row = std::array<std::string_view, 16>;

Result replay(const Row& row, const TariffProfiles& tariff_profiles) {
  const auto& [name, actual, regime, evidence, target_source, outside, target, load, flow, first, first_level, second,
               second_level, tariff_profile, evaluated_at, cost_error] = row;
  if (evidence != "synthetic_ready") return {"low_confidence"};
  if (regime != "maintain" && regime != "recovery_steady") return {"unsupported_regime"};
  if ((actual != "boiler" && actual != "heat_pump" && actual != "hybrid") ||
      (target_source != "local" && target_source != "external")) {
    return {"low_confidence"};
  }
  const UnitConfig first_odu{variant_for(first), reference_level(first_level)};
  const UnitConfig second_odu{variant_for(second), reference_level(second_level)};
  const bool duo = second != "none";
  if (first_odu.variant == Variant::UNKNOWN || (duo && second_odu.variant == Variant::UNKNOWN)) return {"unknown_odu"};

  const double outside_c = number(outside);
  const double target_c = number(target);
  const double load_w = number(load);
  const auto epoch = epoch_seconds(evaluated_at);
  const double relative_error = number(cost_error);
  if (!std::isfinite(outside_c) || !std::isfinite(target_c) || !(load_w > 0.0) || !epoch ||
      !(relative_error > 0.0 && relative_error < 1.0) || first_odu.last_level == 0 ||
      (duo ? second_odu.last_level == 0 : second_level != "-")) {
    return {"invalid_inputs"};
  }
  const auto profile = tariff_profiles.find(tariff_profile);
  if (profile == tariff_profiles.end()) return {"missing_tariff"};
  const auto& prices = profile->second;
  if (const auto status = tariff_status(prices, epoch); !status.empty()) return {status};
  const auto& electricity = prices.electricity;
  const double boiler_heat = prices.gas_eur_m3 / cost::useful_boiler_heat_kwh_per_m3;
  if (boiler_heat <= 0.0) return {"invalid_inputs"};

  const auto solo_first = estimate_unit(first_odu, outside_c, target_c, load_w);
  const auto solo_second = duo ? estimate_unit(second_odu, outside_c, target_c, load_w) : UnitEstimate{};
  if (solo_first.electrical_w > 0.0)
    return compare_costs(load_w, solo_first.electrical_w, solo_second.electrical_w, "solo", electricity, boiler_heat,
                         relative_error);
  if (solo_second.electrical_w > 0.0)
    return compare_costs(load_w, solo_second.electrical_w, 0.0, "solo", electricity, boiler_heat, relative_error);
  if (!duo || !solo_first.above_range || !solo_second.above_range) return {"unsupported_load_or_temperature"};

  // Balanced heat split in the HP1 -> HP2 water circuit. Each map sees its own outlet.
  const double flow_lph = number(flow);
  if (!(flow_lph >= 300.0 && flow_lph <= 3000.0)) return {"missing_duo_flow"};
  const double half_load_w = load_w / 2.0;
  const double upstream_c = target_c - half_load_w / (flow_lph * 4186.0 / 3600.0);
  const auto upstream = estimate_unit(first_odu, outside_c, upstream_c, half_load_w);
  const auto downstream = estimate_unit(second_odu, outside_c, target_c, half_load_w);
  if (upstream.electrical_w <= 0.0 || downstream.electrical_w <= 0.0) return {"unsupported_load_or_temperature"};
  return compare_costs(load_w, upstream.electrical_w + downstream.electrical_w, 0.0, "duo", electricity, boiler_heat,
                       relative_error);
}

template <size_t N>
bool split_row(std::string_view text, std::array<std::string_view, N>& row) {
  for (size_t i = 0; i < row.size() - 1; ++i) {
    const auto tab = text.find('\t');
    if (tab == text.npos) return false;
    row[i] = text.substr(0, tab);
    text.remove_prefix(tab + 1);
  }
  row.back() = text;
  constexpr auto safe_id = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
  return text.find('\t') == text.npos && !row.front().empty() && row.front().front() != '-' &&
         row.front().find_first_not_of(safe_id) == text.npos;
}

bool read_line(std::istream& input, std::string& line) {
  if (!std::getline(input, line)) return false;
  if (!line.empty() && line.back() == '\r') line.pop_back();
  return true;
}

constexpr auto tariff_header =
    "profile\tsource\telectricity_eur_kwh\tprice_epoch\tcontract_extras_eur_kwh\tgas_eur_m3"sv;

bool read_tariff_profiles(std::istream& input, TariffProfiles& profiles) {
  std::string line;
  if (!read_line(input, line) || line != tariff_header) return false;
  while (read_line(input, line)) {
    std::array<std::string_view, 6> row;
    if (!split_row(line, row)) return false;
    const auto& [profile, source, electricity, price_epoch, extras, gas] = row;
    tariffs::ResolvedPrice price;
    // Same producer as the tariff runtime. A dynamic fixture supplies a market price before VAT.
    if (source == "fixed")
      price = tariffs::resolve_fixed(tariff_number(electricity));
    else if (source == "dynamic")
      price = tariffs::resolve_dynamic(tariff_number(electricity), epoch_seconds(price_epoch), tariff_number(extras));
    else if (source != "disabled")
      return false;
    if (!profiles.emplace(std::string(profile), CapturedTariffs{price, number(gas)}).second) return false;
  }
  return input.eof() && !input.bad();
}
}  // namespace

int main(int argc, char** argv) {
  std::string line;
  if (argc != 2 || !read_line(std::cin, line) || line != header) {
    std::cerr << "Usage: replay TARIFF_FIXTURE < SCENARIO_FIXTURE\n"
              << "Scenario fixture header:\n"
              << header << '\n';
    return 2;
  }
  TariffProfiles tariff_profiles;
  std::ifstream tariff_input(argv[1]);
  if (!read_tariff_profiles(tariff_input, tariff_profiles)) {
    std::cerr << "Invalid tariff fixture. Expected header:\n" << tariff_header << '\n';
    return 2;
  }
  std::cout << "case\tstatus\tlower_cost_source\thp_stage\tcop\thp_eur_per_kwh_heat\tboiler_eur_per_kwh_heat\t"
               "hp_cost_low\thp_cost_high\tboiler_cost_low\tboiler_cost_high\n"
            << std::setprecision(9);
  size_t line_number = 1;
  while (read_line(std::cin, line)) {
    ++line_number;
    Row row;
    if (!split_row(line, row)) {
      std::cerr << "Invalid TSV row " << line_number << '\n';
      return 2;
    }
    const auto result = replay(row, tariff_profiles);
    std::cout << row.front() << '\t' << result.status << '\t' << result.cheaper_source << '\t' << result.stage;
    if (result.cop > 0.0)
      std::cout << '\t' << result.cop << '\t' << result.hp_eur_per_kwh_heat << '\t' << result.boiler_eur_per_kwh_heat
                << '\t' << result.hp_range.low << '\t' << result.hp_range.high << '\t' << result.boiler_range.low
                << '\t' << result.boiler_range.high;
    else
      std::cout << "\t-\t-\t-\t-\t-\t-\t-";
    std::cout << '\n';
  }
  if (!std::cin.eof() || std::cin.bad() || line_number == 1 || !std::cout.flush()) return 2;
  return 0;
}
