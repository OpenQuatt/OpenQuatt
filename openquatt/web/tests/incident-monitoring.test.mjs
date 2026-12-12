import assert from "node:assert/strict";
import test from "node:test";

import {
  combineInstallationMonitoringModel,
  createIncidentActionRequestId,
  formatIncidentOccurrenceTime,
  getFallbackBlockReasonLabel,
  getHeatPumpStatusPresentation,
  getIncidentActionPresentation,
  getIncidentDisplayLabel,
  getIncidentEffectLabels,
  getIncidentMonitoringFailureUpdate,
  getIncidentMonitoringSuccessUpdate,
  getIncidentMonitoringUnsupportedUpdate,
  getIncidentRecoveryLabel,
  getIncidentTechnicalCode,
  getLinkLossConsequenceForHeatPump,
  getPumpIncidentContextRows,
  normalizeIncidentMonitoringSnapshot,
  postIncidentActionRequest,
  summarizeIncidentMonitoring,
} from "../js/src/core/incident-monitoring.js";

function snapshot(overrides = {}) {
  return {
    schema_version: 1,
    generated_at_s: 1_721_234_567,
    system: {
      control_mode: 2,
      action: "none",
    },
    incidents: [],
    heat_pumps: [],
    ...overrides,
  };
}

test("incident snapshot parser rejects malformed and unsupported payloads without throwing", () => {
  assert.deepEqual(
    {
      valid: normalizeIncidentMonitoringSnapshot("{").valid,
      error: normalizeIncidentMonitoringSnapshot("{").error,
    },
    { valid: false, error: "invalid_payload" },
  );
  assert.equal(normalizeIncidentMonitoringSnapshot({}).error, "missing_schema_version");
  const unsupported = normalizeIncidentMonitoringSnapshot({ schema_version: 2 });
  assert.equal(unsupported.valid, false);
  assert.equal(unsupported.schemaVersion, 2);
  assert.equal(unsupported.error, "unsupported_schema_version");

  const rawPayloadWithValidityFlag = summarizeIncidentMonitoring({
    schema_version: 1,
    valid: true,
    system: { control_mode: 4, boiler_command_active: true },
  });
  assert.equal(rawPayloadWithValidityFlag.available, true);
  assert.equal(rawPayloadWithValidityFlag.systemAction, "boiler_fallback");
});

test("incident snapshot normalizes HP state, lifecycle and stable machine fields", () => {
  const normalized = normalizeIncidentMonitoringSnapshot(snapshot({
    heat_pumps: [{
      index: 1,
      link_state: "lost",
      protection_state: "fault_active",
      run_state: "stop_unconfirmed",
      availability: "unavailable",
      available_for_start: false,
      must_stop: true,
      primary_incident_id: "ODU_R2120_B4",
      incidents: [{
        definition: {
          id: 21,
          key: "evaporator_pressure_sensor_lock",
          category: "fault",
          severity: "fault",
          effects: ["stop_compressor", "mark_hp_unavailable", "allow_cm4", "allow_cm4"],
          effect_mask: 37,
          register_address: 2120,
          bit: 4,
        },
        runtime: {
          lifecycle: "active",
          raw_active: true,
          confirmed_active: true,
          first_seen_s: 1_721_234_500,
          last_seen_s: 1_721_234_560,
          occurrence_count: 3,
        },
      }],
    }],
  }));

  assert.equal(normalized.valid, true);
  assert.equal(normalized.heatPumps[0].linkState, "lost");
  assert.equal(normalized.heatPumps[0].runState, "stop_unconfirmed");
  assert.equal(normalized.heatPumps[0].mustStop, true);
  assert.equal(normalized.heatPumps[0].stopConfirmationPending, false);
  assert.deepEqual(
    normalized.heatPumps[0].incidents[0].effects,
    ["stop_compressor", "mark_hp_unavailable", "allow_cm4"],
  );
  assert.equal(normalized.heatPumps[0].incidents[0].effectMask, 37);
  assert.equal(normalized.heatPumps[0].incidents[0].active, true);
  assert.equal(normalized.heatPumps[0].incidents[0].occurrenceCount, 3);
});

test("incident snapshot accepts the engine definition/runtime shape and derives availability", () => {
  const normalized = normalizeIncidentMonitoringSnapshot(snapshot({
    heat_pumps: [{
      index: 2,
      link_state: "healthy",
      protection_state: "fault_active",
      run_state: "stopped",
      must_stop: true,
      fault_active: true,
      fallback_cause_present: true,
      fallback_eligible: true,
      incidents: [{
        definition: {
          id: 34,
          key: "odu_r2121_b1",
          category: "fault",
          severity: "warning",
          effects: ["display", "stop_compressor"],
          effect_mask: 9,
          register_address: 2121,
          bit: 1,
          recovery_condition: "confirmed_odu_power_cycle",
          user_action: "Power-cycle the outdoor unit and confirm.",
        },
        runtime: {
          lifecycle: "active",
          raw_active: true,
          confirmed_active: true,
          latched: true,
          first_seen_ms: 1_000,
          last_seen_ms: 2_000,
          occurrence_count: 2,
        },
      }],
    }],
  }));
  const heatPump = normalized.heatPumps[0];
  const incident = heatPump.incidents[0];

  assert.equal(heatPump.availability, "unavailable");
  assert.equal(heatPump.faultActive, true);
  assert.equal(incident.id, "34");
  assert.equal(incident.key, "odu_r2121_b1");
  assert.equal(incident.severity, "attention");
  assert.equal(incident.lifecycle, "active");
  assert.equal(incident.firstSeenMs, 1_000);
  assert.equal(incident.register, 2121);
  assert.equal(incident.recoveryCondition, "confirmed_odu_power_cycle");
  assert.equal(incident.userAction, "Power-cycle the outdoor unit and confirm.");
});

test("ODU source metadata and pump context preserve raw zero/false/null values", () => {
  const normalized = normalizeIncidentMonitoringSnapshot(snapshot({
    heat_pumps: [{
      index: 1,
      pump_context: {
        request_on: true,
        relay_on: true,
        flow_switch_on: false,
        ipwm_feedback_raw: 950,
        ipwm_status: "pump_off_failure",
        pump_power_w: null,
        flow_lph: 0,
      },
      incidents: [{
        definition: {
          id: 46,
          key: "dc_water_pump",
          category: "fault",
          severity: "fault",
          effects: ["display", "pump_unavailable"],
          register_address: 2121,
          bit: 13,
          source_description: "DC water pump failure",
        },
        runtime: {
          lifecycle: "active",
          confirmed_active: true,
          last_seen_ms: 12_000,
        },
      }],
    }],
  }));
  const heatPump = normalized.heatPumps[0];
  const incident = heatPump.incidents[0];

  assert.equal(getIncidentTechnicalCode(incident), "R2121.b13");
  assert.equal(incident.technicalDescription, "DC water pump failure");
  assert.equal(heatPump.pumpContext.flowSwitchOn, false);
  assert.equal(heatPump.pumpContext.flowLph, 0);
  assert.equal(heatPump.pumpContext.pumpPowerW, null);
  assert.deepEqual(getPumpIncidentContextRows(incident, heatPump.pumpContext), [
    ["Pompaanvraag (OpenQuatt) · R2010.b12", "AAN"],
    ["Pomprelais · R2108.b11", "AAN"],
    ["Flowswitch · R2115.b13", "UIT"],
    ["iPWM-feedback · R2137", "950 raw · PumpOffFailure"],
    ["Flow · R2138", "0 L/h"],
  ]);
  const unavailable = normalizeIncidentMonitoringSnapshot(snapshot({
    heat_pumps: [{
      index: 1,
      pump_context: {
        request_on: null,
        relay_on: null,
        flow_switch_on: null,
        ipwm_feedback_raw: null,
        pump_power_w: null,
        flow_lph: null,
      },
    }],
  })).heatPumps[0].pumpContext;
  assert.equal(unavailable.feedbackRaw, null);
  assert.equal(unavailable.flowLph, null);
  assert.equal(unavailable.requestOn, null);
});

test("status is not raised as a problem while protection and latched recovery remain distinct", () => {
  const summary = summarizeIncidentMonitoring(snapshot({
    heat_pumps: [{
      index: 1,
      incidents: [
        {
          definition: {
            id: 4,
            key: "compressor_oil_return",
            category: "status",
            severity: "info",
            display_label: "Olie-retour actief",
          },
          runtime: { lifecycle: "active", confirmed_active: true },
        },
        {
          definition: {
            id: 7,
            key: "first_start_preheat",
            category: "protection",
            severity: "warning",
            display_label: "Eerste-startvoorverwarming",
          },
          runtime: { lifecycle: "active", confirmed_active: true },
        },
        {
          definition: {
            id: 21,
            key: "evaporator_pressure_sensor_lock",
            category: "fault",
            severity: "fault",
            display_label: "Druksensorvergrendeling hersteld",
          },
          runtime: {
            lifecycle: "latched",
            latched: true,
            acknowledged: false,
          },
        },
      ],
    }],
  }));

  assert.equal(summary.active, true);
  assert.equal(summary.activeIncidentCount, 1);
  assert.equal(summary.recoveredIncidentCount, 1);
  assert.equal(summary.severity, "attention");
  assert.deepEqual(
    summary.problems.map((problem) => problem.incidentId),
    ["7", "21"],
  );
  assert.equal(summary.problems.some((problem) => problem.incidentId === "4"), false);
});

test("CM3 assist and CM4 fallback have separate machine actions and presentation", () => {
  const assist = summarizeIncidentMonitoring(snapshot({
    system: {
      control_mode: 3,
      action: "none",
      boiler_role: "fallback",
      boiler_command_active: true,
    },
  }));
  assert.equal(assist.systemAction, "boiler_assist");
  assert.equal(assist.boilerRole, "assist");
  assert.equal(assist.active, false);
  assert.equal(assist.systemActionLabel, "CV ondersteunt tijdelijk");

  const fallback = summarizeIncidentMonitoring(snapshot({
    system: {
      control_mode: 4,
      action: "none",
      boiler_role: "assist",
      previous_boiler_role: "assist",
      boiler_command_active: true,
      boiler_output_continuous: true,
    },
  }));
  assert.equal(fallback.systemAction, "boiler_fallback");
  assert.equal(fallback.boilerRole, "fallback");
  assert.equal(fallback.boilerTransition, "assist_to_fallback_continuous");
  assert.equal(fallback.active, true);
  assert.equal(fallback.severity, "fault");
  assert.equal(fallback.title, "Ketel neemt verwarming over");
  assert.match(fallback.copy, /geen uit\/aan-puls/);
  assert.equal(fallback.problems.some((problem) => problem.key === "system-action:boiler_assist"), false);

  const unknownContinuity = summarizeIncidentMonitoring(snapshot({
    system: {
      control_mode: 4,
      previous_boiler_role: "assist",
      boiler_output_continuous: "unknown",
    },
  }));
  assert.equal(unknownContinuity.boilerTransition, "assist_to_fallback");
  assert.doesNotMatch(unknownContinuity.copy, /bleef tijdens de rolwisseling actief/);
});

test("selected CM4 keeps a neutral incident overview before the first boiler command and while heating", () => {
  for (const active of [false, true]) {
    const data = snapshot({
      system: {
        control_mode: 4,
        action: "none",
        boiler_role: "boiler_only",
        previous_boiler_role: "assist",
        boiler_command_active: active,
      },
    });
    const parsed = normalizeIncidentMonitoringSnapshot(data);
    assert.equal(parsed.system.boilerCommandActive, active);
    const summary = summarizeIncidentMonitoring(data);
    assert.equal(summary.systemAction, "none");
    assert.equal(summary.boilerRole, "boiler_only");
    assert.equal(summary.boilerTransition, "none");
    assert.equal(summary.active, false);
  }
});

test("CM4 with no command still reports a blocked fault fallback when it is not selected CM4", () => {
  const summary = summarizeIncidentMonitoring(snapshot({
    system: {
      control_mode: 4,
      action: "none",
      boiler_role: "off",
      previous_boiler_role: "boiler_only",
      boiler_command_active: false,
    },
  }));
  assert.equal(summary.systemAction, "fallback_blocked");
  assert.equal(summary.boilerRole, "fallback");
  assert.equal(summary.severity, "fault");
});

test("fallback blocked remains separate from inactive CM4 and explains the system action", () => {
  const summary = summarizeIncidentMonitoring(snapshot({
    system: {
      control_mode: 1,
      action: "fallback_blocked",
      boiler_role: "off",
      boiler_command_active: false,
    },
  }));

  assert.equal(summary.systemAction, "fallback_blocked");
  assert.equal(summary.boilerRole, "off");
  assert.equal(summary.severity, "fault");
  assert.equal(summary.title, "Ketelfallback niet vrijgegeven");
  assert.equal(summary.problems[0].key, "system-action:fallback_blocked");
});

test("CM3 preserves an explicit fallback block during safe handover", () => {
  const summary = summarizeIncidentMonitoring(snapshot({
    system: {
      control_mode: 3,
      action: "fallback_blocked",
      boiler_role: "assist",
      boiler_command_active: true,
      fallback_block_reason: 10,
    },
  }));

  assert.equal(summary.systemAction, "fallback_blocked");
  assert.equal(summary.boilerRole, "assist");
  assert.equal(summary.title, "Ketelfallback niet vrijgegeven");
  assert.match(summary.copy, /Stopstatus warmtepomp/);
});

test("CM4 role without active boiler command is presented as blocked, not as delivered heat", () => {
  const summary = summarizeIncidentMonitoring(snapshot({
    system: {
      control_mode: 4,
      action: "boiler_fallback",
      boiler_role: "fallback",
      boiler_command_active: false,
      fallback_block_reason: 12,
    },
  }));

  assert.equal(summary.systemAction, "fallback_blocked");
  assert.equal(summary.snapshot.system.boilerRole, "fallback");
  assert.equal(summary.snapshot.system.boilerCommandActive, false);
  assert.match(summary.copy, /Waterflow onvoldoende/);
  assert.equal(getFallbackBlockReasonLabel(12), "Waterflow onvoldoende");
});

function linkLossSnapshot(linkState, extraHeatPumps = [], stopUnconfirmedDueToLinkLoss = true) {
  const incident = (id, key, label) => ({
    definition: {
      id,
      key,
      category: "fault",
      severity: "fault",
      display_label: label,
    },
    runtime: { lifecycle: "active", confirmed_active: true },
  });
  return snapshot({
    heat_pumps: [
      {
        index: 1,
        link_state: linkState,
        stop_unconfirmed_due_to_link_loss: stopUnconfirmedDueToLinkLoss,
        incidents: [
          incident(1001, "hp_link_loss", "Verbinding met warmtepomp bevestigd weg"),
          incident(1003, "hp_stop_unconfirmed", "Warmtepompstop niet bevestigd"),
        ],
      },
      ...extraHeatPumps,
    ],
  });
}

test("link-loss stop consequence is grouped under the connection outage", () => {
  const summary = summarizeIncidentMonitoring(linkLossSnapshot("lost"));

  // Internally both incidents stay visible for counts and severity ...
  assert.equal(summary.activeIncidentCount, 2);
  assert.equal(summary.severity, "fault");
  // ... but the problem list shows one grouped entry, and the user-facing
  // copy counts what is actually displayed.
  assert.equal(summary.problemCount, 1);
  assert.deepEqual(
    summary.problems.map((problem) => problem.incidentId),
    ["1001"],
  );
  assert.match(summary.problems[0].label, /Verbinding met warmtepomp bevestigd weg/);
  assert.match(summary.problems[0].copy, /stopstatus kon daardoor niet opnieuw worden bevestigd/);
  assert.match(summary.problems[0].copy, /ketel als fallback/);
  assert.deepEqual(summary.problems[0].groupedIncidentIds, ["1001", "1003"]);
  assert.match(summary.copy, /1 actief incident zichtbaar/);
});

test("link-loss grouping holds during recovery and stays per heat pump", () => {
  const recovering = summarizeIncidentMonitoring(linkLossSnapshot("recovering"));
  assert.deepEqual(
    recovering.problems.map((problem) => problem.incidentId),
    ["1001"],
  );
  assert.deepEqual(recovering.problems[0].groupedIncidentIds, ["1001", "1003"]);

  const duo = summarizeIncidentMonitoring(linkLossSnapshot("lost", [{
    index: 2,
    link_state: "healthy",
    incidents: [{
      definition: {
        id: 1003,
        key: "hp_stop_unconfirmed",
        category: "fault",
        severity: "fault",
        display_label: "Warmtepompstop niet bevestigd",
      },
      runtime: { lifecycle: "active", confirmed_active: true },
    }],
  }]));
  // HP1 grouped, HP2 (reachable) keeps its standalone stop entry.
  assert.deepEqual(
    duo.problems.map((problem) => problem.incidentId),
    ["1001", "1003"],
  );
  assert.deepEqual(
    duo.problems.map((problem) => problem.key),
    ["incident:hp1:1001", "incident:hp2:1003"],
  );
  assert.equal(duo.problems[1].copy, undefined);
  // Three firmware-active incidents, one hidden consequence: the copy
  // reports the two displayed problems.
  assert.equal(duo.activeIncidentCount, 3);
  assert.match(duo.copy, /2 actief incidenten zichtbaar/);
});

test("stop unconfirmed without link loss stays a standalone problem", () => {
  const summary = summarizeIncidentMonitoring(snapshot({
    heat_pumps: [{
      index: 1,
      link_state: "healthy",
      incidents: [{
        definition: {
          id: 1003,
          key: "hp_stop_unconfirmed",
          category: "fault",
          severity: "fault",
          display_label: "Warmtepompstop niet bevestigd",
        },
        runtime: { lifecycle: "active", confirmed_active: true },
      }],
    }],
  }));

  assert.equal(summary.problemCount, 1);
  assert.equal(summary.problems[0].incidentId, "1003");
  assert.match(summary.problems[0].label, /Warmtepompstop niet bevestigd/);
  assert.equal(summary.problems[0].copy, undefined);
  assert.equal(summary.problems[0].groupedIncidentIds, undefined);
});

test("link-loss consequence helper only pairs a live outage with its consequence", () => {
  const grouped = normalizeIncidentMonitoringSnapshot(linkLossSnapshot("lost"));
  assert.equal(grouped.heatPumps[0].stopUnconfirmedDueToLinkLoss, true);
  const pair = getLinkLossConsequenceForHeatPump(grouped.heatPumps[0]);
  assert.equal(pair.linkLoss.id, "1001");
  assert.equal(pair.consequence.id, "1003");
  assert.match(pair.copy, /stopstatus kon daardoor niet opnieuw worden bevestigd/);

  // Reachable HP: never grouped.
  const healthy = normalizeIncidentMonitoringSnapshot(linkLossSnapshot("healthy"));
  assert.equal(getLinkLossConsequenceForHeatPump(healthy.heatPumps[0]), null);

  // Stop failure predating the loss (firmware reports no causal provenance):
  // both stay visible on their own, even with an active outage.
  const predatingFailure = normalizeIncidentMonitoringSnapshot(linkLossSnapshot("lost", [], false));
  assert.equal(predatingFailure.heatPumps[0].stopUnconfirmedDueToLinkLoss, false);
  assert.equal(getLinkLossConsequenceForHeatPump(predatingFailure.heatPumps[0]), null);
  const predatingSummary = summarizeIncidentMonitoring(linkLossSnapshot("lost", [], false));
  assert.deepEqual(
    predatingSummary.problems.map((problem) => problem.incidentId),
    ["1001", "1003"],
  );
  assert.equal(predatingSummary.problems[0].copy, undefined);
  assert.match(predatingSummary.copy, /2 actief incidenten zichtbaar/);

  // Stop entry already recovered while the outage is live: no grouping.
  const recoveredStop = normalizeIncidentMonitoringSnapshot(snapshot({
    heat_pumps: [{
      index: 1,
      link_state: "recovering",
      stop_unconfirmed_due_to_link_loss: true,
      incidents: [
        {
          definition: { id: 1001, key: "hp_link_loss", category: "fault", severity: "fault" },
          runtime: { lifecycle: "active", confirmed_active: true },
        },
        {
          definition: { id: 1003, key: "hp_stop_unconfirmed", category: "fault", severity: "fault" },
          runtime: { lifecycle: "cleared", latched: true, acknowledged: false },
        },
      ],
    }],
  }));
  assert.equal(getLinkLossConsequenceForHeatPump(recoveredStop.heatPumps[0]), null);
  const recoveredStopSummary = summarizeIncidentMonitoring(snapshot({
    heat_pumps: [{
      index: 1,
      link_state: "recovering",
      stop_unconfirmed_due_to_link_loss: true,
      incidents: [
        {
          definition: { id: 1001, key: "hp_link_loss", category: "fault", severity: "fault" },
          runtime: { lifecycle: "active", confirmed_active: true },
        },
        {
          definition: { id: 1003, key: "hp_stop_unconfirmed", category: "fault", severity: "fault" },
          runtime: { lifecycle: "cleared", latched: true, acknowledged: false },
        },
      ],
    }],
  }));
  assert.deepEqual(
    recoveredStopSummary.problems.map((problem) => problem.incidentId),
    ["1001", "1003"],
  );
  assert.match(recoveredStopSummary.copy, /1 actief incident zichtbaar/);

  // Outage already cleared (latched history) while the stop entry is still
  // open: no grouping, both stay visible on their own.
  const clearedOutage = normalizeIncidentMonitoringSnapshot(snapshot({
    heat_pumps: [{
      index: 1,
      link_state: "recovering",
      incidents: [
        {
          definition: { id: 1001, key: "hp_link_loss", category: "fault", severity: "fault" },
          runtime: { lifecycle: "cleared", latched: true, acknowledged: false },
        },
        {
          definition: { id: 1003, key: "hp_stop_unconfirmed", category: "fault", severity: "fault" },
          runtime: { lifecycle: "active", confirmed_active: true },
        },
      ],
    }],
  }));
  assert.equal(getLinkLossConsequenceForHeatPump(clearedOutage.heatPumps[0]), null);
  const clearedSummary = summarizeIncidentMonitoring(clearedOutage);
  assert.deepEqual(
    clearedSummary.problems.map((problem) => problem.incidentId),
    ["1001", "1003"],
  );

  assert.equal(getLinkLossConsequenceForHeatPump(null), null);
  assert.equal(getLinkLossConsequenceForHeatPump({}), null);
});

test("catalog and synthetic incident fallbacks never expose a bare incident id", () => {
  assert.equal(
    getIncidentDisplayLabel({ id: 22 }),
    "Condensordruksensor",
  );
  assert.equal(
    getIncidentDisplayLabel({ id: 1001 }),
    "Verbinding met warmtepomp bevestigd weg",
  );
  assert.equal(
    getIncidentDisplayLabel({ id: 1004 }),
    "Opslag van handmatige resetstatus mislukt",
  );
  assert.equal(
    getIncidentDisplayLabel({ id: 1005 }),
    "ODU-frequentietabel moet opnieuw worden gevalideerd",
  );
  assert.equal(
    getIncidentDisplayLabel({ id: 26 }),
    "Niet-geclassificeerde ODU-melding (R2120.b9)",
  );
  assert.equal(
    getIncidentDisplayLabel({
      id: 29,
      key: "unclassified_odu_fault",
      register: 2120,
      bit: 12,
    }),
    "Niet-geclassificeerde ODU-melding (R2120.b12)",
  );
  assert.notEqual(
    getIncidentDisplayLabel({ id: 26, key: "unclassified_odu_fault" }),
    getIncidentDisplayLabel({ id: 29, key: "unclassified_odu_fault" }),
  );
  assert.equal(
    getIncidentDisplayLabel({ key: "future_fault_name" }),
    "ODU-melding: Future fault name",
  );
  assert.deepEqual(getIncidentEffectLabels(["display"]), ["alleen tonen"]);
  assert.deepEqual(
    getIncidentEffectLabels(["display", "block_start", "stop_compressor"]),
    ["start blokkeren", "compressor stoppen"],
  );
  assert.equal(
    getIncidentRecoveryLabel("after_stable_reads"),
    "automatisch na meerdere stabiele metingen",
  );
  assert.match(formatIncidentOccurrenceTime(1_721_234_500, 0), /\d{2}:\d{2}/);
  assert.equal(formatIncidentOccurrenceTime(0, 5_400_000), "1u 30m na controllerstart");
});

test("a suspect HP link is shown as confirmation in progress instead of an outage", () => {
  const presentation = getHeatPumpStatusPresentation({
    linkState: "suspect",
    protectionState: "clear",
    runState: "running",
    availability: "unknown",
  });

  assert.equal(presentation.label, "Status wordt bepaald");
  assert.equal(presentation.tone, "clear");
  assert.match(presentation.note, /eerst bevestigd/);
});

test("stop revalidation is presented as a neutral pending status", () => {
  const normalized = normalizeIncidentMonitoringSnapshot(snapshot({
    heat_pumps: [{
      index: 1,
      link_state: "healthy",
      protection_state: "clear",
      run_state: "stopping",
      stop_confirmation_pending: true,
    }],
  }));
  const heatPump = normalized.heatPumps[0];
  const presentation = getHeatPumpStatusPresentation(heatPump);

  assert.equal(heatPump.stopConfirmationPending, true);
  assert.equal(presentation.label, "Status wordt bepaald");
  assert.equal(presentation.note, "Verbinding gezond · Stopstatus wordt opnieuw bevestigd");
  assert.equal(presentation.tone, "warning");
});

test("incident polling keeps last-good data through transient failures and cleanly handles 404", () => {
  const success = getIncidentMonitoringSuccessUpdate({}, snapshot({
    heat_pumps: [{ index: 1, link_state: "healthy", available_for_start: true }],
  }), 1000);
  const firstFailure = getIncidentMonitoringFailureUpdate(success, new Error("timeout"), 2000);
  const secondFailure = getIncidentMonitoringFailureUpdate(firstFailure, new Error("timeout"), 3000);
  const thirdFailure = getIncidentMonitoringFailureUpdate(secondFailure, new Error("timeout"), 4000);

  assert.equal(firstFailure.incidentMonitoringSnapshot.valid, true);
  assert.equal(firstFailure.incidentMonitoringError, "");
  assert.equal(firstFailure.changed, false);
  assert.equal(secondFailure.incidentMonitoringError, "");
  assert.equal(thirdFailure.incidentMonitoringError, "timeout");
  assert.equal(thirdFailure.incidentMonitoringSnapshot.valid, true);

  const unsupported = getIncidentMonitoringUnsupportedUpdate({}, 5000);
  assert.equal(unsupported.incidentMonitoringUnsupported, true);
  assert.equal(unsupported.incidentMonitoringSnapshot, null);
  assert.equal(unsupported.incidentMonitoringError, "");
});

test("incident polling marks a stale authentication session immediately", () => {
  const success = getIncidentMonitoringSuccessUpdate({}, snapshot({
    heat_pumps: [{ index: 1, link_state: "healthy", available_for_start: true }],
  }), 1000);
  const unauthorized = getIncidentMonitoringFailureUpdate(
    success,
    new Error("Incident monitoring HTTP 401"),
    2000,
  );

  assert.equal(unauthorized.incidentMonitoringFailureCount, 1);
  assert.equal(unauthorized.incidentMonitoringError, "Incident monitoring HTTP 401");
  assert.equal(unauthorized.incidentMonitoringSnapshot.valid, true);
  assert.equal(unauthorized.changed, true);
});

test("incident polling ignores the transport timestamp when the state is unchanged", () => {
  const first = getIncidentMonitoringSuccessUpdate({}, snapshot({
    generated_at_s: 100,
    heat_pumps: [{ index: 1, link_state: "healthy", available_for_start: true }],
  }), 1000);
  const second = getIncidentMonitoringSuccessUpdate(first, snapshot({
    generated_at_s: 102,
    heat_pumps: [{ index: 1, link_state: "healthy", available_for_start: true }],
  }), 3000);

  assert.equal(first.changed, true);
  assert.equal(second.changed, false);
  assert.equal(second.incidentMonitoringSnapshot.generatedAtS, 102);
});

test("incident snapshot normalizes action token and deferred result", () => {
  const normalized = normalizeIncidentMonitoringSnapshot(snapshot({
    action_csrf_token: "token-1",
    heat_pumps: [{
      index: 1,
      last_action_result: {
        sequence: 8,
        request_id: 17,
        action: "start_failure_retry",
        ok: true,
        result: "start_failure_cleared",
        at_ms: 1234,
      },
    }],
  }));

  assert.equal(normalized.actionCsrfToken, "token-1");
  assert.deepEqual(normalized.heatPumps[0].lastActionResult, {
    sequence: 8,
    requestId: 17,
    action: "start_failure_retry",
    ok: true,
    result: "start_failure_cleared",
    atMs: 1234,
  });
});

test("incident action retries one 403 with a refreshed token and validates the 202 contract", async () => {
  const calls = [];
  const fetcher = async (_endpoint, init) => {
    const body = new URLSearchParams(init.body);
    calls.push({
      csrf: body.get("csrf_token"),
      requestId: body.get("request_id"),
    });
    if (calls.length === 1) {
      return { status: 403, json: async () => ({ accepted: false, result: "forbidden" }) };
    }
    return {
      status: 202,
      json: async () => ({
        accepted: true,
        hp: 2,
        action: "start_failure_retry",
        action_id: 91,
      }),
    };
  };

  const accepted = await postIncidentActionRequest(
    fetcher,
    "/openquatt/incidents/retry-start",
    2,
    91,
    "stale-token",
    async () => "fresh-token",
  );
  assert.deepEqual(calls, [
    { csrf: "stale-token", requestId: "91" },
    { csrf: "fresh-token", requestId: "91" },
  ]);
  assert.equal(accepted.actionId, 91);
  assert.equal(accepted.action, "start_failure_retry");
});

test("power-cycle consent survives a lost HTTP response but cannot move to another boot", async () => {
  const requests = [];
  const path = "/openquatt/incidents/confirm-odu-power-cycle";
  const fetcher = async (_url, init) => {
    requests.push(Object.fromEntries(new URLSearchParams(init.body)));
    if (requests.length === 1) throw new TypeError("response lost");
    return { status: 403, json: async () => ({ accepted: false, result: "forbidden" }) };
  };
  const refresh = () => assert.fail("consent carried to a fresh boot");
  await assert.rejects(postIncidentActionRequest(fetcher, path, 1, 83, "original-boot", refresh, 42),
    (error) => error.incidentActionDefinitive === true);
  assert.deepEqual(requests, Array(2).fill({ hp: "1", request_id: "83", csrf_token: "original-boot", confirmation_revision: "42" }));
  await assert.rejects(postIncidentActionRequest(fetcher, path, 1, 84, "original-boot", refresh),
    (error) => error.incidentActionDefinitive === true);
  assert.equal(requests.length, 2);
});

test("incident action retries a lost response with the same idempotency id", async () => {
  const requestIds = [];
  let callCount = 0;
  const accepted = await postIncidentActionRequest(
    async (_endpoint, init) => {
      requestIds.push(new URLSearchParams(init.body).get("request_id"));
      callCount += 1;
      if (callCount === 1) throw new Error("connection reset");
      return {
        status: 202,
        json: async () => ({
          accepted: true,
          duplicate: true,
          hp: 1,
          action: "start_failure_retry",
          action_id: 77,
        }),
      };
    },
    "/openquatt/incidents/retry-start",
    1,
    77,
    "csrf",
  );
  assert.deepEqual(requestIds, ["77", "77"]);
  assert.equal(accepted.actionId, 77);
});

test("incident action request ids never use zero", () => {
  const requestId = createIncidentActionRequestId({
    getRandomValues(values) {
      values[0] = 0;
      return values;
    },
  });
  assert.ok(requestId > 0);
});

test("incident action result resolves only the exact request id", () => {
  const action = {
    hp: 1,
    kind: "start_failure_retry",
    requestId: 17,
    pending: true,
    ok: null,
    result: "",
  };
  const wrong = getIncidentMonitoringSuccessUpdate(
    { incidentAction: action },
    snapshot({
      heat_pumps: [{
        index: 1,
        last_action_result: {
          sequence: 9,
          request_id: 16,
          action: "start_failure_retry",
          ok: true,
          result: "start_failure_cleared",
          at_ms: 200,
        },
      }],
    }),
  );
  assert.equal(wrong.incidentAction, action);
  assert.equal(wrong.incidentAction.pending, true);

  const matching = getIncidentMonitoringSuccessUpdate(
    wrong,
    snapshot({
      heat_pumps: [{
        index: 1,
        last_action_result: {
          sequence: 10,
          request_id: 17,
          action: "start_failure_retry",
          ok: false,
          result: "stop_not_confirmed",
          at_ms: 300,
        },
      }],
    }),
  );
  assert.equal(matching.incidentAction.pending, false);
  assert.equal(matching.incidentAction.ok, false);
  assert.equal(matching.incidentAction.result, "stop_not_confirmed");
  assert.match(getIncidentActionPresentation(matching.incidentAction, 1).copy, /veilig als gestopt/);
});

test("incident action result can resolve from bounded result history", () => {
  const action = {
    hp: 1,
    kind: "start_failure_retry",
    requestId: 17,
    pending: true,
    ok: null,
    result: "",
  };
  const update = getIncidentMonitoringSuccessUpdate(
    { incidentAction: action },
    snapshot({
      heat_pumps: [{
        index: 1,
        last_action_result: {
          sequence: 11,
          request_id: 18,
          action: "confirm_odu_power_cycle",
          ok: true,
          result: "odu_power_cycle_confirmed",
          at_ms: 400,
        },
        action_results: [{
          sequence: 10,
          request_id: 17,
          action: "start_failure_retry",
          ok: true,
          result: "start_failure_cleared",
          at_ms: 300,
        }],
      }],
    }),
  );
  assert.equal(update.incidentAction.pending, false);
  assert.equal(update.incidentAction.requestId, 17);
  assert.equal(update.incidentAction.ok, true);
});

test("incident action presentation distinguishes pending, success and refusal", () => {
  assert.equal(getIncidentActionPresentation({
    hp: 1,
    kind: "start_failure_retry",
    pending: true,
  }, 1).tone, "warning");
  assert.equal(getIncidentActionPresentation({
    hp: 1,
    kind: "start_failure_retry",
    pending: false,
    ok: true,
    result: "start_failure_cleared",
  }, 1).tone, "clear");
  assert.equal(getIncidentActionPresentation({
    hp: 1,
    kind: "confirm_odu_power_cycle",
    pending: false,
    ok: false,
    result: "persistence_write_failed",
  }, 1).tone, "fault");
});

test("incident summary combines with existing installation monitoring without mutating it", () => {
  const base = {
    active: true,
    title: "Aandacht nodig",
    copy: "1 aandachtspunt zichtbaar.",
    problems: [{ key: "lowflowFaultActive", label: "Te lage flow" }],
    cyclingAlertLatched: false,
  };
  const merged = combineInstallationMonitoringModel(base, snapshot({
    system: {
      control_mode: 4,
      previous_boiler_role: "assist",
      boiler_command_active: true,
      boiler_output_continuous: true,
    },
    heat_pumps: [{
      index: 1,
      incidents: [{
        definition: {
          id: 37,
          key: "compressor_driver",
          category: "fault",
          severity: "fault",
          display_label: "Compressor driverstoring",
        },
        runtime: { lifecycle: "active", confirmed_active: true },
      }],
    }],
  }));

  assert.equal(base.problems.length, 1);
  assert.equal(merged.active, true);
  assert.equal(merged.severity, "fault");
  assert.equal(merged.title, "Ketel neemt verwarming over");
  assert.deepEqual(
    merged.problems.map((problem) => problem.key),
    [
      "system-action:boiler_fallback",
      "incident:hp1:37",
      "lowflowFaultActive",
    ],
  );
  assert.equal(merged.incidentMonitoring.systemAction, "boiler_fallback");
});
