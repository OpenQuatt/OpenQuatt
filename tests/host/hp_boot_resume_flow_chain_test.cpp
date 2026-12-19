#define OQ_TOPOLOGY_DUO 1
#define OQ_HARDWARE_HEATPUMP_CONTROLLER_Q 1
#include <cassert>
#include <cmath>
#include <string>
#include "openquatt/includes/sources/oq_source_receipt_runtime.h"
#include "openquatt/includes/control/oq_input_source_logic.h"
#include "openquatt/includes/control/oq_flow_control_logic.h"

#define id(x) x
struct {
  bool v1{false};
  bool has_state() const { return true; }
  std::string current_option() const { return v1 ? "V1" : "V1.5"; }
} hp_generation;
struct {
  oq_sources::RawFloatReceipt flow_rate_receipt() const { return {}; }
} cic_component;
bool cic_feed_valid() { return false; }
bool hp1_is_online = true, hp2_is_online = true;
struct Runtime {
  oq_input_source::FlowSelection selected;
  auto flow_selection() const { return selected; }
#include "oq_sensor_source_methods.inc"
};

int main() {
  using namespace oq_input_source;
  auto& hp1 = oq_sources::hp1.flow;
  auto& hp2 = oq_sources::hp2.flow;
  auto& controller = oq_sources::controller_flow;
  hp1.observe(650, 10000, true);
  hp2.observe(650, 10000, true);
  controller.observe(800, 10000, true);
  oq_sources::controller_filtered_flow.observe(800, 10000, true);
  Runtime runtime;
  auto& selected = runtime.selected;
  selected = {650, FlowRoute::HP1, true};
  const auto flow = [&](uint64_t now) { return runtime.verified_flow_lph(now, 15000, 150); };
  assert(flow(25000) == 650);
  assert(std::isnan(flow(25001)));  // A cached selected value must not renew a physical receipt.
  hp2.revoke(11000);
  assert(flow(11000) == 650);  // The unrelated ODU does not invalidate a selected HP1 flowmeter.
  selected.route = FlowRoute::HP2;
  assert(std::isnan(flow(11000)));
  selected.route = FlowRoute::AGGREGATE;
  assert(std::isnan(flow(11000)));  // Both physical contributors must be fresh in Duo.
  hp2.observe(650, 11000, true);
  assert(flow(11000) == 650);
  hp1.revoke(12000);
  assert(std::isnan(flow(12000)));
  hp_generation.v1 = true;
  assert(flow(12000) == 725);  // Q V1 uses the controller and HP2.
  selected.route = FlowRoute::HP1;
  assert(std::isnan(flow(12000)));  // A controller receipt cannot validate the ODU register route.
  selected.route = FlowRoute::CONTROLLER;
  assert(flow(12000) == 800);
  controller.revoke(13000);
  assert(std::isnan(flow(13000)));
  for (auto route : {FlowRoute::CIC, FlowRoute::PUMPS_STOPPED, FlowRoute::NONE}) {
    selected.route = route;
    assert(std::isnan(flow(13000)));
  }
  hp_generation.v1 = false;
  hp1.observe(650, 14000, true);
  hp2.observe(650, 14000, true);
  selected.route = FlowRoute::AGGREGATE;
  assert(flow(14000) == 650);
  // Both active pumps are faster than the remembered 440. Do not replay it.
  for (auto* unit : {&oq_sources::hp1, &oq_sources::hp2}) unit->status_2108.observe(0x0800, 14000, true);
  oq_sources::hp1.pump_pwm.observe(210, 14000, true);
  oq_sources::hp2.pump_pwm.observe(230, 14000, true);
  const auto mixed = runtime.postflow_sample(14000);
  assert(mixed.pumps == 3 && !mixed.confirmed_pwm);
  assert(mixed.start_pwm(0) == 210);
  assert(!mixed.needs_write(210) && !mixed.needs_write(440) && mixed.needs_write(200));
  oq_sources::hp2.pump_pwm.revoke(14000);
  const auto partial = runtime.postflow_sample(14000);
  assert(!partial.confirmed_pwm && partial.start_pwm(0) == 210 && !partial.needs_write(440));
  oq_sources::hp2.pump_pwm.observe(50, 14000, true);
  const auto maximum = runtime.postflow_sample(14000);
  assert(maximum.start_pwm(0) == 50 && !maximum.needs_write(50));
  oq_flow_control::PostflowRecovery recovery;
  assert(recovery.update(maximum, 400) == 0);
  assert(recovery.update(maximum, 700) == 50);  // Independent low-flow protection still owns the write.

  // The aggregate template still reports 650 until its next 1 s tick.
  hp1.observe(100, 15000, true);
  hp2.observe(100, 15000, true);
  assert(flow(15000) == 100);
  hp1.observe(0, 15000, true);
  hp2.observe(0, 15000, true);
  assert(flow(15000) == 0);
  hp1.observe(100, 15000, true);
  hp2.observe(600, 15000, true);
  assert(flow(15000) == 600);
  const auto conservative = runtime.postflow_sample(15000);
  assert(conservative.flow.fresh(15000, 15000));
  assert(conservative.flow.value == 100);
  selected.route = FlowRoute::HP1;
  assert(flow(15000) == 100);
  selected.valid = false;
  assert(std::isnan(flow(15000)));
}
