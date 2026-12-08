import { getBinaryEntityState, getEntityStateText, hasEntity, isEntityActive } from "../core/app-shared.js";
import { CHILL_BLOCKED_NONE, CHILL_FAN_HIGH, CHILL_FAN_LOW, CHILL_FAN_NORMAL, CHILL_MODE_AUTO, CHILL_MODE_COOL, CHILL_MODE_HEAT, CHILL_MODE_OFF, CHILL_SLOT_CONFIGS } from "../core/config.js";
import { formatValue, getEntityValue, getNumberMeta, normalizeNumber } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import {
  getChillCommandMode,
  getChillControllerInfo,
  getChillFanMode,
  getChillLinkState,
  getChillManualMode,
  getChillTelemetry,
  getChillUnitLabel,
  getChillWaterTank,
  getChillWaterTankLabel,
  renderChillLinkBadge,
} from "../features/chill-pairing.js";
import { chillNeedsCommissioning, renderChillCommissioning } from "../features/chill-commissioning.js";
import { renderChillTrouble } from "../features/chill-trouble.js";
import { formatNumericState } from "../core/formatting.js";
import { t } from "../i18n/index.js";
import { buildRefrigerantCircuit, HEAT_PUMP_READINGS, renderHeatPumpSchematic } from "./heatpump.js";

  // A unit's visual/thermal state from its firmware-published command.
  function chillUnitMode(panel) {
    return getChillCommandMode(panel) || "off";
  }

  // Telemetry values for display (the facts list and footer).
  function chillDegrees(value) {
    return value === null ? "—" : formatNumericState(value, 1, "°C");
  }

  function chillRpm(value) {
    return value === null ? "" : `${Math.round(value)} rpm`;
  }

  // Readings in the schematic use the heat pumps' notation.
  function schematicValue(value, decimals, unit) {
    return value === null ? "—" : formatNumericState(value, decimals, unit);
  }

  // The heat pumps' reading set, relabelled for a Chill: water out/in on the water side, the
  // Chill's pump instead of a flow meter, its air coil and room air on the air side. There is
  // no discharge pressure or inner-coil sensor on a Chill.
  const CHILL_READING_OVERRIDES = {
    supply: { valueKey: "waterOutText", labelKey: "chillView.schematicWaterOut", ariaKey: "", detailKey: "chillView.schematicWaterOut" },
    return: { valueKey: "waterInText", labelKey: "chillView.schematicWaterIn", ariaKey: "", detailKey: "chillView.schematicWaterIn" },
    flow: { valueKey: "pumpText", labelKey: "chillView.schematicPump", kickerKey: "chillView.schematicPump", detailKey: "chillView.pumpDetail" },
    "discharge-temp": {},
    "suction-pressure": {},
    "suction-temp": {},
    "evaporator-temp": { valueKey: "airCoilText", labelKey: "chillView.schematicCoil", detailKey: "chillView.coilDetail" },
    "outside-temp": { valueKey: "roomText", labelKey: "chillView.schematicRoom", captionKey: "chillView.schematicRoom", detailKey: "chillView.roomDetail" },
    "fan-speed": {},
  };
  const CHILL_READINGS = HEAT_PUMP_READINGS.filter((reading) => reading.bind in CHILL_READING_OVERRIDES).map((reading) => {
    const { kickerKey, detailKey, ...override } = CHILL_READING_OVERRIDES[reading.bind];
    return {
      ...reading,
      ...override,
      tooltip: { ...reading.tooltip, ...(kickerKey ? { kickerKey } : {}), ...(detailKey ? { detailKey } : {}) },
    };
  });

  // Same refrigerant circuit as the heat pumps: compressor, four-way valve, EEV, a water-side
  // exchanger and an air coil with fan. A Chill heating its room evaporates on the water side,
  // which is the heat pumps' reversed cycle. With telemetry every part moves on its real state;
  // without it the drawing falls back to the run state.
  function buildChillSchematicModel(panel) {
    const mode = chillUnitMode(panel);
    const telemetry = getChillTelemetry(panel);
    const running = hasEntity(panel.keys.running) ? getBinaryEntityState(panel.keys.running) === true : mode !== "off";
    const flowing = hasEntity(panel.keys.flowOk) ? getBinaryEntityState(panel.keys.flowOk) === true : running;
    const compressorOn = telemetry.compressor ?? running;
    const fanOn = telemetry.fanRpm !== null ? telemetry.fanRpm > 0 : mode !== "off" && running;
    const reverseCycle = telemetry.fourWay ?? mode === "heating";
    const waterOut = hasEntity(panel.keys.waterOut) ? getEntityValue(panel.keys.waterOut) : null;
    const waterOutValue = typeof waterOut === "number" && Number.isFinite(waterOut) ? waterOut : null;
    const compressorText = compressorOn ? t("chillView.powerOn") : t("chillView.powerOff");
    const compressorDetail = `${t("chillView.statusRunning")}: ${compressorOn ? t("common.yes") : t("common.no")}`;
    const position = (value) => t("heatpump.position", { value });
    const fourWay = telemetry.fourWay === null
      ? position("—")
      : position(telemetry.fourWay ? t("heatpump.positionHeating") : t("heatpump.positionCooling"));
    const room = telemetry.room !== null
      ? `${chillDegrees(telemetry.room)}${telemetry.humidity !== null ? ` · ${Math.round(telemetry.humidity)} %` : ""}`
      : "—";
    const delta = telemetry.waterIn !== null && waterOutValue !== null
      ? formatNumericState(telemetry.waterIn - waterOutValue, 1, "K")
      : "—";
    const modeLabel = mode === "cooling" ? t("chillView.modeCool") : mode === "heating" ? t("chillView.modeHeat") : t("chillView.powerOff");
    // Water colours follow the measured temperatures (warm red, cold blue): heating takes heat out
    // of the water (in warmer than out), cooling puts it in. Without a clear difference the
    // four-way valve decides.
    const circuit = buildRefrigerantCircuit(reverseCycle);
    const waterInWarmer = telemetry.waterIn !== null && waterOutValue !== null && Math.abs(telemetry.waterIn - waterOutValue) >= 0.3
      ? telemetry.waterIn > waterOutValue
      : reverseCycle;
    const waterOutTone = waterInWarmer ? "return" : "supply";
    const waterInTone = waterInWarmer ? "supply" : "return";
    return {
      title: t("chillView.unitTitle", { n: panel.slot }),
      boardClass: [
        "oq-hp-schematic-board",
        "oq-chill-schematic",
        compressorOn ? "is-running" : "",
        flowing ? "is-water-flowing" : "",
        fanOn ? "is-fan-running" : "",
        reverseCycle ? "is-reversed" : "",
      ].filter(Boolean).join(" "),
      reverseCycle,
      leftExchangerTitle: reverseCycle ? t("heatpump.exchangerEvaporator") : t("heatpump.exchangerCondenser"),
      rightExchangerTitle: reverseCycle ? t("heatpump.exchangerCondenser") : t("heatpump.exchangerEvaporator"),
      compressorFreqText: compressorText,
      compressorFreqDemandText: compressorDetail,
      compressorFreqAria: compressorDetail,
      fourWayPositionText: fourWay,
      eevPositionText: position(telemetry.eev === null ? "—" : `${Math.round(telemetry.eev)} %`),
      waterOutText: schematicValue(waterOutValue, 1, "°C"),
      waterInText: schematicValue(telemetry.waterIn, 1, "°C"),
      pumpText: telemetry.pumpRpm === null ? "—" : `${Math.round(telemetry.pumpRpm)} rpm`,
      dischargeTempText: schematicValue(telemetry.discharge, 1, "°C"),
      suctionPressureText: schematicValue(telemetry.suctionBar, 1, "bar"),
      suctionTempText: schematicValue(telemetry.suction, 1, "°C"),
      airCoilText: schematicValue(telemetry.airCoil, 1, "°C"),
      roomText: schematicValue(telemetry.room, 1, "°C"),
      fanRpmText: telemetry.fanRpm === null ? "—" : `${Math.round(telemetry.fanRpm)} rpm`,
      bottomPlateActive: false,
      crankcaseActive: false,
      defrostActive: false,
      readings: CHILL_READINGS,
      footerItems: [
        { label: t("heatpump.footerMode"), value: modeLabel },
        { label: t("chillView.statusRoom"), value: room },
        { label: t("chillView.statusFan"), value: telemetry.fanRpm === null ? "—" : `${Math.round(telemetry.fanRpm)} rpm` },
        { label: t("chillView.footerWaterDelta"), value: delta },
      ],
      ...circuit,
      waterReversed: waterInWarmer,
      supplyLineTone: waterOutTone,
      returnLineTone: waterInTone,
      pipes: {
        ...circuit.pipes,
        supply: { ...circuit.pipes.supply, tone: waterOutTone },
        return: { ...circuit.pipes.return, tone: waterInTone },
      },
    };
  }

  function renderChillSchematic(panel) {
    return renderHeatPumpSchematic(buildChillSchematicModel(panel));
  }

  function renderChillTextStat(key, label, tone = "") {
    return hasEntity(key) ? renderStatCard({ label, value: getEntityStateText(key, "—"), status: true, tone }) : "";
  }

  const FACT_CLASSES = {
    ok: "oq-chill-fact oq-chill-fact--ok",
    warn: "oq-chill-fact oq-chill-fact--warn",
    error: "oq-chill-fact oq-chill-fact--error",
    neutral: "oq-chill-fact",
  };

  function renderChillFact(label, value, tone = "neutral", valueHtml = "") {
    return `<div class="${FACT_CLASSES[tone] || FACT_CLASSES.neutral}"><dt>${escapeHtml(label)}</dt><dd>${valueHtml || escapeHtml(value)}</dd></div>`;
  }

  const FAN_MODE_LABELS = {
    low: () => t("chillView.fanLow"),
    normal: () => t("chillView.fanNormal"),
    high: () => t("chillView.fanHigh"),
  };

  function renderChillFanFact(telemetry, heating) {
    // Heating: the unit holds its fan until the air coil is warm (no cold draught).
    const waiting = heating ? t("chillView.fanWaitingCoil") : t("chillView.fanWaiting");
    if (telemetry.fanRpm === null) return "";
    const parts = [chillRpm(telemetry.fanRpm)];
    if (telemetry.fanTargetRpm !== null && telemetry.fanTargetRpm !== telemetry.fanRpm) {
      parts.push(telemetry.fanTargetRpm > 0 ? t("chillView.fanTargetSuffix", { rpm: Math.round(telemetry.fanTargetRpm) }) : waiting);
    } else if (telemetry.fanRpm === 0 && telemetry.compressor === true) {
      parts.push(waiting);  // the unit holds the fan back
    }
    if (telemetry.fanMode) parts.push(FAN_MODE_LABELS[telemetry.fanMode]());
    return renderChillFact(t("chillView.statusFan"), parts.join(" · "));
  }

  // Firmware version and a link to the controller's own page (address from its beacon).
  // The controller updates itself; OpenQuatt only shows that it found a newer version.
  function renderChillControllerFact(panel) {
    const { fw, ip, updateAvailable } = getChillControllerInfo(panel);
    if (!fw && !ip) return "";
    const link = ip
      ? `<a href="http://${escapeHtml(ip)}/" target="_blank" rel="noopener noreferrer">${escapeHtml(ip)}</a>`
      : "";
    const update = updateAvailable
      ? `<span class="oq-chill-update-badge" title="${escapeHtml(t("chillView.controllerUpdateHint"))}">${escapeHtml(t("chillView.controllerUpdate"))}</span>`
      : "";
    const html = [fw ? escapeHtml(fw) : "", link, update].filter(Boolean).join(" · ");
    return renderChillFact(t("chillView.statusController"), "", updateAvailable ? "warn" : "neutral", html);
  }

  function boolFact(key, label, { onTone, offTone }) {
    if (!hasEntity(key)) return "";
    const value = getBinaryEntityState(key);
    const text = value === null ? t("common.unknown") : value ? t("common.yes") : t("common.no");
    return renderChillFact(label, text, value === true ? onTone : value === false ? offTone : "neutral");
  }

  const TANK_TONES = { ok: "ok", half: "warn", full: "error", missing: "error", unknown: "neutral" };

  function renderChillFacts(panel) {
    const { keys } = panel;
    const tank = getChillWaterTank(panel);
    const command = getEntityStateText(keys.command, "");
    const setpoint = hasEntity(keys.commandSetpoint) ? getEntityStateText(keys.commandSetpoint, "") : "";
    const blocked = getEntityStateText(keys.blocked, "");
    const telemetry = getChillTelemetry(panel);
    const waterOut = hasEntity(keys.waterOut) ? getEntityValue(keys.waterOut) : null;
    const facts = [
      hasEntity(keys.waterOut)
        ? renderChillFact(t("chillView.statusWaterOut"), typeof waterOut === "number" && Number.isFinite(waterOut) ? chillDegrees(waterOut) : "—")
        : "",
      renderChillFanFact(telemetry, chillUnitMode(panel) === "heating"),
      // No flow is normal while idle: the Chill's own pump only runs when it is active.
      boolFact(keys.flowOk, t("chillView.statusFlow"), { onTone: "ok", offTone: command && command !== "off" ? "warn" : "neutral" }),
      boolFact(keys.running, t("chillView.statusRunning"), { onTone: "ok", offTone: "neutral" }),
      boolFact(keys.fault, t("chillView.statusFault"), { onTone: "error", offTone: "ok" }),
      hasEntity(keys.waterTank) ? renderChillFact(t("chillView.statusWaterTank"), getChillWaterTankLabel(tank), TANK_TONES[tank]) : "",
      command ? renderChillFact(t("chillView.statusCommand"), setpoint && setpoint !== "NA" ? `${command} · ${setpoint}` : command) : "",
      blocked && blocked !== CHILL_BLOCKED_NONE ? renderChillFact(t("chillView.statusBlocked"), blocked, "warn") : "",
      chillHookupReversed(panel) ? renderChillFact(t("chillView.statusHookup"), t("chillView.hookupReversed"), "warn") : "",
      renderChillControllerFact(panel),
    ].filter(Boolean);
    return facts.length ? `<dl class="oq-chill-facts">${facts.join("")}</dl>` : "";
  }

  function chillControlBusy(panel) {
    return state.loadingEntities || state.busyAction === `save-${panel.keys.manualMode}`;
  }

  function renderChillPower(panel, mode) {
    const on = mode !== CHILL_MODE_OFF;
    const label = getChillUnitLabel(panel);
    return `
      <button class="${on ? "oq-chill-power is-on" : "oq-chill-power"}" type="button" data-oq-action="chill-power" data-chill-slot="${panel.slot}" aria-pressed="${on ? "true" : "false"}" aria-label="${escapeHtml(t("chillView.powerAria", { name: label }))}" ${chillControlBusy(panel) ? "disabled" : ""}>
        <span class="oq-chill-power-icon" aria-hidden="true"></span>
        <span class="oq-chill-power-text">${escapeHtml(on ? t("chillView.powerOn") : t("chillView.powerOff"))}</span>
      </button>
    `;
  }

  function renderChillModeButtons(panel, mode) {
    const modes = [
      [CHILL_MODE_AUTO, t("chillView.modeAuto")],
      [CHILL_MODE_COOL, t("chillView.modeCool")],
      [CHILL_MODE_HEAT, t("chillView.modeHeat")],
    ];
    const buttons = modes.map(([value, label]) => `
      <button class="${value === mode ? "oq-chill-mode is-active" : "oq-chill-mode"}" type="button" data-oq-action="chill-mode" data-chill-slot="${panel.slot}" data-chill-mode="${value}" aria-pressed="${value === mode ? "true" : "false"}" ${chillControlBusy(panel) ? "disabled" : ""}>${escapeHtml(label)}</button>
    `).join("");
    return `<div class="oq-chill-modes" role="group" aria-label="${escapeHtml(t("chillView.modeLabel"))}">${buttons}</div>`;
  }

  // What the chosen mode means; shown with the details.
  function renderChillModeHint(mode) {
    const hint = mode === CHILL_MODE_OFF
      ? t("chillView.modeHintOff")
      : mode === CHILL_MODE_AUTO ? t("chillView.modeHintAuto") : t("chillView.modeHintManual");
    return `
      <div class="oq-chill-control-block">
        <span class="oq-chill-control-label">${escapeHtml(t("chillView.modeLabel"))}</span>
        <p class="oq-chill-control-hint">${escapeHtml(hint)}</p>
      </div>
    `;
  }

  function renderChillFanButtons(panel) {
    if (!hasEntity(panel.keys.fanMode)) return "";
    const current = getChillFanMode(panel);
    const options = [
      [CHILL_FAN_LOW, t("chillView.fanLow")],
      [CHILL_FAN_NORMAL, t("chillView.fanNormal")],
      [CHILL_FAN_HIGH, t("chillView.fanHigh")],
    ];
    const busy = state.loadingEntities || state.busyAction === `save-${panel.keys.fanMode}`;
    const buttons = options.map(([value, label]) => `
      <button class="${value === current ? "oq-chill-mode is-active" : "oq-chill-mode"}" type="button" data-oq-action="chill-fan" data-chill-slot="${panel.slot}" data-chill-fan="${value}" aria-pressed="${value === current ? "true" : "false"}" ${busy ? "disabled" : ""}>${escapeHtml(label)}</button>
    `).join("");
    return `
      <div class="oq-chill-control-block">
        <span class="oq-chill-control-label">${escapeHtml(t("chillView.fanLabel"))}</span>
        <div class="oq-chill-modes" role="group" aria-label="${escapeHtml(t("chillView.fanLabel"))}">${buttons}</div>
        <p class="oq-chill-control-hint">${escapeHtml(t("chillView.fanHint"))}</p>
      </div>
    `;
  }

  // Reuses the shared range markup: entity-actions updates the value live while
  // dragging and commits on release; a focused slider pauses entity syncs.
  // `now` is the measured value next to the label (the room temperature for the setpoint).
  function renderChillSlider(key, label, now = "") {
    if (!hasEntity(key)) return "";
    const meta = getNumberMeta(key);
    const raw = Object.prototype.hasOwnProperty.call(state.drafts || {}, key) ? state.drafts[key] : getEntityValue(key);
    const value = Math.max(meta.min, Math.min(meta.max, normalizeNumber(key, raw)));
    const unit = meta.uom || "";
    const nowMarkup = now ? `<span class="oq-chill-slider-now">${escapeHtml(t("chillView.roomNow"))} <strong>${escapeHtml(now)}</strong></span>` : "";
    return `
      <label class="oq-helper-slider-field oq-chill-slider">
        <span class="oq-chill-slider-head"><span class="oq-chill-control-label">${escapeHtml(label)}</span>${nowMarkup}</span>
        <div class="oq-helper-slider-meta"><span>${escapeHtml(`${meta.min}${unit}`)}</span><strong>${escapeHtml(formatValue(key, value))}</strong><span>${escapeHtml(`${meta.max}${unit}`)}</span></div>
        <input class="oq-helper-range" type="range" data-oq-field="${escapeHtml(key)}" min="${meta.min}" max="${meta.max}" step="${meta.step}" value="${value}" aria-label="${escapeHtml(label)}" ${state.loadingEntities ? "disabled" : ""}>
      </label>
    `;
  }

  // Power, mode and the target beside the room temperature stay on the card while it is collapsed.
  function renderChillQuickControls(panel) {
    const { keys } = panel;
    if (!hasEntity(keys.manualMode)) return "";
    const mode = getChillManualMode(panel) || CHILL_MODE_AUTO;
    const room = getChillTelemetry(panel).room;
    return `
      <div class="oq-chill-quick" role="group" aria-label="${escapeHtml(t("chillView.controlAria"))}">
        ${renderChillPower(panel, mode)}
        ${renderChillModeButtons(panel, mode)}
        ${renderChillSlider(keys.setpoint, t("chillView.targetTemperature"), room === null ? "" : chillDegrees(room))}
      </div>
    `;
  }

  // The rest of the controls, beside the status in the details.
  function renderChillMoreControls(panel) {
    if (!hasEntity(panel.keys.manualMode)) return "";
    return `
      <div class="oq-chill-card-controls">
        ${renderChillModeHint(getChillManualMode(panel) || CHILL_MODE_AUTO)}
        ${renderChillFanButtons(panel)}
      </div>
    `;
  }

  // What the unit is doing, readable on a collapsed card: a fault or a block first, else the
  // direction it was commanded in. Nothing while it is off.
  function renderChillStatusChip(panel) {
    const { keys } = panel;
    if (hasEntity(keys.fault) && getBinaryEntityState(keys.fault) === true) {
      return `<span class="oq-chill-link-badge oq-chill-link-badge--error">${escapeHtml(t("chillView.statusFault"))}</span>`;
    }
    const blocked = getEntityStateText(keys.blocked, "");
    if (blocked && blocked !== CHILL_BLOCKED_NONE) {
      return `<span class="oq-chill-link-badge oq-chill-link-badge--pending">${escapeHtml(t("chillView.blockedChip", { reason: blocked }))}</span>`;
    }
    const mode = chillUnitMode(panel);
    if (mode === "heating") return `<span class="oq-chill-link-badge oq-chill-link-badge--heat">${escapeHtml(t("chillView.modeHeat"))}</span>`;
    if (mode === "cooling") return `<span class="oq-chill-link-badge oq-chill-link-badge--cool">${escapeHtml(t("chillView.modeCool"))}</span>`;
    return "";
  }

  // Inlet on the return: the unit still runs, so only the firmware's water check gives it away.
  function chillHookupReversed(panel) {
    return hasEntity(panel.keys.hookupReversed) && getBinaryEntityState(panel.keys.hookupReversed) === true;
  }

  function renderChillHookupChip(panel) {
    if (!chillHookupReversed(panel)) return "";
    return `<span class="oq-chill-link-badge oq-chill-link-badge--pending">${escapeHtml(t("chillView.hookupChip"))}</span>`;
  }

  function renderChillTankChip(panel) {
    const tank = getChillWaterTank(panel);
    if (tank === "full") return `<span class="oq-chill-link-badge oq-chill-link-badge--error">${escapeHtml(t("chillView.tankFullChip"))}</span>`;
    if (tank === "missing") return `<span class="oq-chill-link-badge oq-chill-link-badge--error">${escapeHtml(t("chillView.tankMissingChip"))}</span>`;
    return "";
  }

  // Every card starts collapsed to its header and quick controls, so several Chills stay readable;
  // the title opens the schematic, the facts and the remaining controls. A unit awaiting
  // commissioning shows the wizard in place of the quick controls, open or not.
  function renderChillCard(panel) {
    const open = state.chillCardOpen?.[panel.slot] === true;
    const commissioning = chillNeedsCommissioning(panel);
    const bodyId = `oq-chill-card-body-${panel.slot}`;
    const more = open && !commissioning ? renderChillMoreControls(panel) : "";
    const body = open
      ? `
        <div class="${more ? "oq-chill-card-body" : "oq-chill-card-body oq-chill-card-body--status"}" id="${bodyId}">
          <div class="oq-chill-card-status">
            ${renderChillSchematic(panel)}
            ${renderChillFacts(panel)}
          </div>
          ${more}
        </div>
      `
      : "";
    return `
      <article class="${open ? "oq-chill-card is-open" : "oq-chill-card"}" data-oq-chill-slot="${panel.slot}">
        <header class="oq-chill-card-head">
          <h3 class="oq-chill-card-heading">
            <button class="oq-chill-card-toggle" type="button" data-oq-action="toggle-chill-card" data-chill-slot="${panel.slot}" aria-expanded="${open ? "true" : "false"}"${open ? ` aria-controls="${bodyId}"` : ""}>
              <span class="oq-chill-card-chevron" aria-hidden="true"></span>
              <span class="oq-chill-card-title">
                <span class="oq-helper-label">${escapeHtml(t("settingsChill.slotKicker", { n: panel.slot }))}</span>
                <span class="oq-chill-card-name">${escapeHtml(getChillUnitLabel(panel))}</span>
              </span>
            </button>
          </h3>
          <div class="oq-chill-card-badges">${renderChillStatusChip(panel)}${renderChillTankChip(panel)}${renderChillHookupChip(panel)}${renderChillLinkBadge(getChillLinkState(panel))}</div>
        </header>
        ${renderChillTrouble(panel)}
        ${commissioning ? renderChillCommissioning(panel) : renderChillQuickControls(panel)}
        ${body}
      </article>
    `;
  }

  export function renderChillView() {
    const panels = CHILL_SLOT_CONFIGS.filter((panel) => isEntityActive(panel.keys.enabled));
    const commissioning = getEntityStateText("chillCommissioningStatus", "");
    const active = getBinaryEntityState("chillCoordinationActive") === true;
    const summary = commissioning
      ? `<p class="oq-chill-summary">${active ? `<span class="oq-chill-link-badge oq-chill-link-badge--ok">${escapeHtml(t("chillView.coordinationActive"))}</span>` : ""}<span>${escapeHtml(commissioning)}</span></p>`
      : "";
    const cards = panels.map((panel) => renderChillCard(panel)).join("");
    return `
      <section class="oq-chill-page">
        <div class="oq-chill-page-head">
          <h2 class="oq-helper-section-title">${escapeHtml(t("chillView.title"))}</h2>
          <p class="oq-helper-section-copy">${escapeHtml(t("chillView.copy"))}</p>
          ${summary}
        </div>
        ${cards || `<p class="oq-helper-section-copy">${escapeHtml(t("chillView.emptyCopy"))}</p>`}
      </section>
    `;
  }
