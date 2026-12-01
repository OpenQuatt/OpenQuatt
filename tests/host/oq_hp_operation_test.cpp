#include <cassert>

#include "../../components/openquatt_incident_manager/OpenQuattIncidentPolicy.h"
#include "../../openquatt/includes/control/oq_cooling_dispatch_logic.h"
#include "../../openquatt/includes/control/oq_hp_operation.h"
#include "../../openquatt/includes/control/oq_hp_supervisory_logic.h"

using oq_hp_operation::mask;
using oq_hp_operation::Mode;
using oq_hp_operation::option;
using oq_hp_operation::parse;

static_assert(parse(option(Mode::AUTO)) == Mode::AUTO && mask(Mode::AUTO) == 3U);
static_assert(parse(option(Mode::HP1)) == Mode::HP1 && mask(Mode::HP1) == 1U);
static_assert(parse(option(Mode::HP2)) == Mode::HP2 && mask(Mode::HP2) == 2U);
static_assert(parse("invalid") == Mode::UNAVAILABLE && mask(Mode::UNAVAILABLE) == 0U);

static void operation_selection_blocks_heating_and_cooling_candidates() {
  oq_incidents::DerivedOutputs healthy;
  healthy.available_for_start = true;
  const auto excluded = oq_hp_candidate::candidate_state(healthy, 3, false);
  assert(!oq_hp_candidate::may_serve_candidate(excluded));

  const auto healthy_candidate = oq_hp_candidate::candidate_state(healthy, 3, true);
  assert(oq_hp_candidate::may_serve_candidate(healthy_candidate));
  const auto retained = oq_hp_candidate::preserve_active_topology_without_model(true, excluded, healthy_candidate);
  assert(retained.hp1_level == 0 && retained.hp2_level == 3 && retained.owner_hp == 2);

  oq_cooling::DispatchInput cooling;
  cooling.now_ms = 10000;
  cooling.duo = true;
  cooling.cooling_mode = true;
  cooling.raw_demand = cooling.demand_max = cooling.power_cap = 4;
  cooling.stored_owner = 1;
  cooling.hp1 = {excluded, 0, 0, true};
  cooling.hp2 = {oq_hp_candidate::candidate_state(healthy, 0, true), 0, 0, true};
  oq_cooling::DispatchState state;
  const auto dispatch = oq_cooling::update_dispatch(cooling, state);
  assert(dispatch.hp1_request == 0 && dispatch.hp2_request > 0 && dispatch.owner == 2);

  cooling.now_ms += cooling.cadence_ms;
  cooling.hp2.candidate.available_for_start = false;
  const auto selected_unit_failed = oq_cooling::update_dispatch(cooling, state);
  assert(selected_unit_failed.hp1_request == 0 && selected_unit_failed.hp2_request == 0);
}

static void selected_unit_failure_still_obeys_boiler_protection() {
  using namespace esphome::openquatt_incident_manager;
  oq_incidents::DerivedOutputs outputs[2]{};
  outputs[0].fallback_cause_present = true;
  outputs[1].available_for_start = true;
  assert(!all_unavailable_hps_allow_fallback(outputs, 2U));
  assert(all_unavailable_hps_allow_fallback(outputs, 2U, mask(Mode::HP1)));
  assert(!all_hp_fallback_output_gates_clear(outputs, 2U));
  outputs[1].active_effects = oq_incidents::effect_mask(oq_incidents::IncidentEffect::BLOCK_BOILER);
  assert(!all_unavailable_hps_allow_fallback(outputs, 2U, mask(Mode::HP1)));
}

static void storage_error_allows_boiler_fallback_once_outputs_are_safe() {
  using namespace esphome::openquatt_incident_manager;
  using oq_hp_supervisory::evaluate_fallback;
  oq_incidents::DerivedOutputs outputs[2]{};
  constexpr uint8_t allowed_mask = mask(Mode::UNAVAILABLE);
  assert(!all_unavailable_hps_allow_fallback(nullptr, 2U, allowed_mask));
  assert(!all_unavailable_hps_allow_fallback(outputs, 0U, allowed_mask));

  // Firmware reports zero available units and incomplete raw availability for this mask.
  oq_hp_supervisory::FallbackEvaluationInputs inputs;
  inputs.heating_demand = true;
  inputs.fallback_enabled = true;
  inputs.flow_valid = true;
  inputs.flow_sufficient = true;
  inputs.supply_temperature_valid = true;
  inputs.boiler_guards_clear = true;

  const auto evaluate = [&] {
    inputs.every_unavailable_hp_has_fallback_cause = all_unavailable_hps_allow_fallback(outputs, 2U, allowed_mask);
    inputs.all_hp_outputs_safe = all_hp_fallback_output_gates_clear(outputs, 2U);
    return evaluate_fallback(inputs);
  };

  outputs[0].stop_confirmed = true;
  assert(evaluate().fallback_requested);
  assert(!evaluate().decision.cm4_allowed);

  outputs[1].stop_confirmed = true;
  assert(evaluate().decision.cm4_allowed);

  inputs.fallback_enabled = false;
  assert(!evaluate().decision.cm4_allowed);
  inputs.fallback_enabled = true;
  inputs.flow_sufficient = false;
  assert(!evaluate().decision.cm4_allowed);
  inputs.flow_sufficient = true;

  inputs.current_mode = 3;
  outputs[1].active_effects = oq_incidents::effect_mask(oq_incidents::IncidentEffect::BLOCK_BOILER);
  const auto vetoed = evaluate();
  assert(!vetoed.fallback_requested);
  assert(!vetoed.cm3_handover_wait);
  assert(!vetoed.decision.cm4_allowed);
}

static void handover_waits_for_peer_but_allows_confirmed_link_loss() {
  using oq_hp_operation::peer_blocks_start;
  using oq_incidents::RunState;
  oq_incidents::DerivedOutputs peer;
  assert(!peer_blocks_start(false, false, peer));
  assert(peer_blocks_start(true, false, peer));
  for (const auto run_state :
       {RunState::START_REQUESTED, RunState::WAIT_MODE, RunState::WAIT_COMPRESSOR, RunState::STOPPING}) {
    peer.run_state = run_state;
    assert(peer_blocks_start(false, false, peer));
  }
  peer.stop_unconfirmed = true;
  assert(peer_blocks_start(false, false, peer));
  peer.confirmed_link_loss_active = true;
  assert(!peer_blocks_start(false, false, peer));
  assert(peer_blocks_start(false, true, peer));
  peer.running_confirmed = true;
  assert(peer_blocks_start(false, false, peer));
}

int main() {
  handover_waits_for_peer_but_allows_confirmed_link_loss();
  operation_selection_blocks_heating_and_cooling_candidates();
  selected_unit_failure_still_obeys_boiler_protection();
  storage_error_allows_boiler_fallback_once_outputs_are_safe();
}
