import { formatOverviewStatValue, getEntityNumericValue, getEntityReadingText, getEntityStateText, getLiveHeatingCopValue, getTotalCopDefrostNote, hasEntity, isChillConfigured, isEntityActive, isTrendHistoryEnabled } from "../core/app-shared.js";
import { CHILL_HELP_CHILL_ONLY, CHILL_HELP_WITH_HOUSE, CHILL_SLOT_CONFIGS, COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY, COOLING_SCHEDULE_SOURCE_KEY, COOLING_SCHEDULE_TIME_KEYS, HP_PANEL_CONFIGS, renderOqIcon, STRATEGY_OPTION_POWER_HOUSE } from "../core/config.js";
import { isCurveMode } from "../core/domain-helpers.js";
import { isAuxiliaryOnlyMode } from "../core/incident-monitoring.js";
import { formatOpenQuattResumeDateTime, getEntityValue, hasOpenQuattResumeSchedule, parseDeviceClockMinutes, parseLooseNumber } from "../core/entity-store.js";
import { getOverviewControlsRenderSignature, getRenderSignature } from "../core/render-signatures.js";
import { formatDurationFromMinutes, formatNumericState } from "../core/formatting.js";
import { escapeHtml } from "../core/html.js";
import { formatDateTime, formatNumber, optionLabel, t } from "../i18n/index.js";
import { DEFAULT_TREND_WINDOW_HOURS, state, TREND_WINDOW_HOURS_OPTIONS } from "../core/state.js";
import { isTrendHistoryFlashEnabled, normalizeTrendWindowHours, setTrendWindowHours } from "../core/trend-window.js";
import { getInstallationMonitoringModel } from "../core/installation-monitoring.js";
import { getWarmupProgressText } from "../features/warmup-progress.js";
import { getChillCommandMode, getChillTelemetry, getChillUnitLabel } from "../features/chill-pairing.js";
import { setViewPatchControls } from "../core/view-patch-controls.js";
import { formatCoolingBlockReason, getCoolingCompressorRunning, getCoolingStartBlockModel } from "../settings/cooling.js";
import { getInstallationTopology } from "../features/device-context.js";
import { render } from "../core/render-scheduler.js";
import { isSystemInStandby, replaceOuterHtmlIfSignatureChanged, setInnerHtmlIfChanged } from "./view-utils.js";
import { renderStatCard } from "./stat-card.js";

  const MATRIX_TARGET_BY_KEY = { flowSelected: "flow", totalCop: "cop", totalEer: "cop" };
  export function renderOverviewStatCardMarkup({ label, value, valueSuffix, tone, note, status = false, key = "" }) {
    const matrixTarget = MATRIX_TARGET_BY_KEY[key];
    return renderStatCard({ label, value, valueSuffix, tone, note, status, ...(matrixTarget ? { valueData: { "oq-matrix-target": matrixTarget } } : {}) });
  }

  export function renderOverviewStatCards(cards, status = false) {
    return cards.map((card) => renderOverviewStatCardMarkup({
      ...card,
      value: Object.prototype.hasOwnProperty.call(card, "key") ? formatOverviewStatValue(card.key) : card.value,
      status,
    })).join("");
  }

  export function renderOverviewSectionHead(title) {
    return `
      <div class="oq-overview-sectionhead">
        <h3>${escapeHtml(title)}</h3>
      </div>
    `;
  }

  export function renderOverviewInstallationMonitoringNotice() {
    const monitoring = getInstallationMonitoringModel();
    return `
      <aside class="oq-overview-monitoring-notice${monitoring.active ? " is-warning" : " is-hidden"}${monitoring.active && monitoring.severity === "fault" ? " is-fault" : ""}" data-oq-monitoring-notice data-render-signature="${escapeHtml(getRenderSignature(monitoring))}">
        <div>
          <p>${escapeHtml(t("overview.monitoringTitle"))}</p>
          <strong>${escapeHtml(monitoring.title)}</strong>
          <span>${escapeHtml(monitoring.problems.map((problem) => problem.label).join(" · "))}</span>
        </div>
        <button type="button" data-oq-action="open-installation-monitoring">${escapeHtml(t("overview.monitoringCta"))}</button>
      </aside>
    `;
  }

  export function renderOverviewShell({ className, title, copy = "", body, signature = "" }) {
    const signatureAttr = signature ? ` data-render-signature="${escapeHtml(signature)}"` : "";
    return `
      <section class="${escapeHtml(className)}"${signatureAttr}>
        ${title ? `<div class="oq-overview-system-copy"><h3>${escapeHtml(title)}</h3>${copy ? `<p>${escapeHtml(copy)}</p>` : ""}</div>` : ""}
        ${body}
      </section>
    `;
  }

  function formatOverviewPermissionSource(source) {
    const value = String(source || "").trim();
    const labels = {
      None: t("overview.permNone"),
      Manual: t("overview.permManual"),
      Disabled: t("overview.permManual"),
      "HA input": t("overview.permHa"),
      MQTT: t("overview.permMqtt"),
      "OT thermostat": t("overview.permOt"),
      Schedule: t("overview.permSchedule"),
      "HA input + Manual": t("overview.permHaManual"),
      "MQTT + Manual": t("overview.permMqttManual"),
      "OT thermostat + Manual": t("overview.permOtManual"),
      "Schedule + Manual": t("overview.permScheduleManual"),
    };
    return labels[value] || value;
  }

  function appendCoolingPermissionSource(copy, sourceLabel) {
    if (!sourceLabel || sourceLabel === t("overview.permNone")) {
      return copy;
    }
    return `${copy} ${t("overview.permissionVia", { source: sourceLabel })}`;
  }

  export function getHeatPumpPanelStatusLabel(mode, running) {
    if (mode === t("heatpump.modeDefrost") || mode === t("heatpump.modeDefrostTransition")) {
      return mode;
    }
    if (running) {
      return t("overview.statusActive");
    }
    if (mode === "Stand-by") {
      return t("overview.statusStandby");
    }
    if (mode === "Onbekend") {
      return t("overview.statusUnknown");
    }
    return t("overview.statusInactive");
  }

  export function renderHpPanelStatusChip(mode, running) {
    const label = getHeatPumpPanelStatusLabel(mode, running);
    const tone = label === t("overview.statusActive") ? "active" : "neutral";
    return `<span class="oq-overview-chip oq-overview-chip--${escapeHtml(tone)}" data-oq-bind="panel-status">${escapeHtml(label)}</span>`;
  }

  export function renderHpPanelWarningChip(failureText) {
    return `
      <span
        class="oq-overview-chip oq-overview-chip--warning"
        data-oq-bind="panel-warning"
        tabindex="0"
        aria-label="${escapeHtml(t("overview.warningPrefix", { text: failureText }))}"
      >
        <svg class="oq-overview-chip-warning-icon" viewBox="0 0 20 18" aria-hidden="true">
          <path d="M10 1.6 L18.2 16.4 H1.8 Z" />
          <rect x="9.1" y="5.4" width="1.8" height="5.8" rx="0.9" />
          <circle cx="10" cy="13.6" r="1.1" />
        </svg>
        <span>${escapeHtml(t("overview.warningLabel"))}</span>
        <span class="oq-overview-chip-warning-tooltip" role="tooltip">${escapeHtml(failureText)}</span>
      </span>
    `;
  }

  export function renderHpPanelStatusRow(mode, running, warningActive, failureText) {
    return `${warningActive ? renderHpPanelWarningChip(failureText) : ""}${renderHpPanelStatusChip(mode, running)}`;
  }

  export function patchHpPanelStatusRow(headStatus, mode, running, warningActive, failureText) {
    if (!headStatus) {
      return;
    }
    const signature = getRenderSignature({ mode, running, warningActive, failureText });
    if (headStatus.dataset.renderSignature !== signature) {
      setInnerHtmlIfChanged(headStatus, renderHpPanelStatusRow(mode, running, warningActive, failureText));
      headStatus.dataset.renderSignature = signature;
    }
  }

  const getOverviewReading = getEntityReadingText;

  export function renderTempRow(label, key, explicitValue = "") {
    return `
      <div class="oq-overview-row">
        <span>${escapeHtml(label)}</span>
        <strong>${escapeHtml(explicitValue || getOverviewReading(key))}</strong>
      </div>
    `;
  }

  const OVERVIEW_MODE_LABEL_KEYS = {
    CM0: "overview.modeStandby",
    CM1: "overview.modeHolding",
    CM2: "overview.modeHeating",
    CM3: "overview.modeHeatingBoiler",
    CM4: "overview.modeBoilerOnly",
    CM5: "overview.modeCooling",
    CM98: "overview.modeFrost",
    CM100: "overview.modeService",
  };

  const OVERVIEW_HERO_TONE_CLASSES = {
    green: "oq-overview-cardhero--green",
    orange: "oq-overview-cardhero--orange",
    sky: "oq-overview-cardhero--sky",
  };

  // One focal value per card, with a short line that says what it means.
  export function renderOverviewCardHero(value, detail = "", tone = "", comparison = "", correction = "") {
    const toneClass = OVERVIEW_HERO_TONE_CLASSES[tone] ? ` ${OVERVIEW_HERO_TONE_CLASSES[tone]}` : "";
    return `
      <div class="oq-overview-cardhero${toneClass}">
        <strong>${escapeHtml(value)}</strong>
        ${detail ? `<span>${escapeHtml(detail)}</span>` : ""}
        ${comparison ? `<small>${escapeHtml(comparison)}</small>` : ""}
        ${correction ? `<small class="oq-overview-hero-correction">${escapeHtml(correction)}</small>` : ""}
      </div>
    `;
  }

  export function renderOverviewMetricCard(label, value, tone = "blue", note = "") {
    return renderStatCard({ label, value, tone, note, accent: true });
  }

  export function formatSignedTemperature(value) {
    if (Number.isNaN(value)) {
      return "—";
    }
    const formatted = formatNumber(value, { minimumFractionDigits: 1, maximumFractionDigits: 1 }).replace(/^-/, "");
    return `${value > 0 ? "+" : value < 0 ? "−" : ""}${formatted} °C`;
  }

  export const formatOverviewTrendDurationLabel = formatDurationFromMinutes;

  export function parseOverviewClockMinutes(rawValue) {
    return parseDeviceClockMinutes(rawValue);
  }

  export function formatOverviewTrendClockLabel(totalMinutes) {
    const clockMinutes = parseOverviewClockMinutes(getEntityStateText("timeNowHhmm", ""));
    if (!Number.isFinite(clockMinutes)) {
      return "";
    }
    const offsetMinutes = Math.round(totalMinutes);
    const sampleMinutes = ((clockMinutes - offsetMinutes) % 1440 + 1440) % 1440;
    const hours = Math.floor(sampleMinutes / 60);
    const minutes = sampleMinutes % 60;
    return `${String(hours).padStart(2, "0")}:${String(minutes).padStart(2, "0")}`;
  }

  export function formatOverviewTrendPointTime(sampleTimestamp, endTime) {
    const ageMinutes = Math.max(0, (Number(endTime) - Number(sampleTimestamp)) / 60000);
    const ageLabel = formatOverviewTrendDurationLabel(ageMinutes);
    const clockLabel = formatOverviewTrendClockLabel(ageMinutes);
    if (clockLabel) {
      return {
        value: clockLabel,
        note: t("overview.trendPointAgo", { label: ageLabel }),
      };
    }
    return {
      value: t("overview.trendPointAgo", { label: ageLabel }),
      note: t("overview.trendNoSync"),
    };
  }

  export function formatSignedPower(value) {
    const numeric = Number(value);
    if (Number.isNaN(numeric)) {
      return "—";
    }
    const prefix = numeric > 0 ? "+" : numeric < 0 ? "−" : "";
    return `${prefix}${formatNumber(Math.abs(numeric), { maximumFractionDigits: 0 })} W`;
  }

  export function getOverviewOutsideTempKey() {
    return ["outsideTempSelected", "hp1OutsideTemp", "hp2OutsideTemp"].find((key) => hasEntity(key)) || "";
  }

  export function getOverviewReturnTempKey() {
    return ["hp1WaterIn", "hp2WaterIn"].find((key) => hasEntity(key)) || "";
  }

  export function isCoolingControlMode(modeLabel = getEntityStateText("controlModeLabel", "")) {
    const normalized = String(modeLabel || "").toLowerCase();
    return normalized.includes("cm5") || normalized.includes("cooling") || normalized.includes("koeling");
  }

  export function isCoolingOverviewActive() {
    return isCoolingControlMode();
  }

  export function isCoolingWaitingForRoomRequest(reason, requestActive) {
    const normalized = String(reason || "").trim().toLowerCase();
    if (
      normalized === "waiting for room request" ||
      normalized === "wacht op kamervraag" ||
      normalized === "cooling enabled, waiting for room temperature above cooling setpoint" ||
      normalized === "koeling toegestaan, wacht op kamertemperatuur boven koel-setpoint"
    ) {
      return true;
    }
    if (requestActive) {
      return false;
    }
    return normalized === "flow too low" || normalized === "flow te laag" || normalized === "flow unavailable";
  }

  export function getOverviewStrategyLabel() {
    return isCoolingOverviewActive() ? t("overview.strategyCooling") : isCurveMode() ? t("overview.strategyCurve") : optionLabel(STRATEGY_OPTION_POWER_HOUSE);
  }

  export function getPowerHouseRequestedPower() {
    const keys = ["phouseReq", "strategyRequestedPower"];
    for (const key of keys) {
      const numeric = parseLooseNumber(getEntityValue(key));
      if (Number.isFinite(numeric)) {
        return numeric;
      }
    }
    return Number.NaN;
  }

  export function getOverviewHeatingCapacity() {
    const entity = state.entities.hpCapacity;
    const numeric = entity ? parseLooseNumber(entity.value ?? entity.state) : Number.NaN;
    return Number.isFinite(numeric) && numeric >= 0 ? numeric : Number.NaN;
  }

  function hasPowerHouseSafetyCorrection() {
    const topology = getInstallationTopology();
    if (topology !== "single" && topology !== "duo") return true;
    const panels = HP_PANEL_CONFIGS.slice(0, topology === "duo" ? 2 : 1);
    return panels.some(({ keys }) => {
      if (!hasEntity(keys.failures)) return true;
      const failures = getEntityStateText(keys.failures, "").trim().toLowerCase();
      return failures !== "none" || isEntityActive(keys.defrost);
    });
  }

  function getPowerHouseRunExtensionLevel() {
    const topology = getInstallationTopology();
    if (topology !== "single" && topology !== "duo") return "";
    const panels = HP_PANEL_CONFIGS.slice(0, topology === "duo" ? 2 : 1);
    const levels = panels.map(({ keys }) => {
      const level = parseLooseNumber(getEntityValue(keys.compressor));
      return Number.isInteger(level) && level >= 0
        ? formatNumber(level, { maximumFractionDigits: 0 })
        : "";
    });
    if (levels.some((level) => !level)) return "";
    return levels.length === 1
      ? levels[0]
      : t("overview.phRunExtensionLevels", { hp1: levels[0], hp2: levels[1] });
  }

  export function getPowerHouseOverviewModel() {
    const requested = getPowerHouseRequestedPower();
    const house = getEntityNumericValue("phouseHouse");
    const delivered = parseLooseNumber(getEntityValue("totalHeat"));
    const capacity = getOverviewHeatingCapacity();
    const minimumOffRemaining = getEntityNumericValue("heatingMinimumOffTimeRemaining");
    const roomCorrection = Number.isNaN(requested) || Number.isNaN(house) ? Number.NaN : requested - house;
    const hasRequest = Number.isFinite(requested);
    const hasDelivery = Number.isFinite(delivered);

    let statusTitle = t("overview.phBuildingTitle");
    let statusComparison = "";
    const formatPower = (watts) => `${formatNumber(watts / 1000, { minimumFractionDigits: 2, maximumFractionDigits: 2 })}\u00a0kW`;

    if (hasRequest && requested > capacity + 150) {
      const minimumOffTimeBlocked = Number.isFinite(minimumOffRemaining) && minimumOffRemaining > 0;
      statusTitle = minimumOffTimeBlocked
        ? t("overview.startBlockedTitle", { seconds: formatNumber(Math.ceil(minimumOffRemaining), { maximumFractionDigits: 0 }) })
        : t("overview.phCapacityTitle");
      if (!minimumOffTimeBlocked) {
        statusComparison = t("overview.phCapacityComparison", {
          requested: formatPower(requested),
          capacity: formatPower(capacity),
        });
      }
    } else if (hasRequest && hasDelivery && delivered < requested - 250) {
      statusTitle = t("overview.phBelowTitle");
      statusComparison = t("overview.phBelowComparison", {
        requested: formatPower(requested),
        delivered: formatPower(delivered),
      });
    } else if (hasRequest && hasDelivery && delivered > requested + 250) {
      statusTitle = t("overview.phAboveTitle");
    } else if (hasRequest && hasDelivery) {
      statusTitle = t("overview.phBalancedTitle");
    }

    if ((statusTitle === t("overview.phBelowTitle") || statusTitle === t("overview.phBalancedTitle")) &&
        getEntityStateText("phRunExtensionStatus", "").trim().toLowerCase() === "extending" &&
        !hasPowerHouseSafetyCorrection()) {
      const level = getPowerHouseRunExtensionLevel();
      if (level) {
        statusTitle = t("overview.phRunExtensionTitle", { level });
        statusComparison = "";
      }
    }

    let statusCorrection = "";
    const correctionKeys = [
      "phHydronicCorrectionMeasured",
      "phHydronicCorrectionModelBefore",
      "phHydronicCorrectionModelAfter",
      "phHydronicCorrectionHp1Level",
      "phHydronicCorrectionHp2Level",
    ];
    const values = correctionKeys.map((key) => getEntityNumericValue(key));
    const [measured, modelBefore, modelAfter, hp1Level, hp2Level] = values;
    const scaleFactor = getEntityNumericValue("phHydronicCorrectionScaleFactor");
    if (correctionKeys.every((key) => hasEntity(key)) && values.every(Number.isFinite) &&
        measured >= 0 && modelBefore >= 0 && modelAfter >= 0 && hp1Level >= 0 && hp2Level >= 0) {
      statusCorrection = t("overview.phHydronicCorrection", {
        measured: formatPower(measured),
        before: formatPower(modelBefore),
        after: formatPower(modelAfter),
        scale: Number.isFinite(scaleFactor)
          ? formatNumber(scaleFactor, { minimumFractionDigits: 2, maximumFractionDigits: 3 })
          : "—",
        hp1: formatNumber(hp1Level, { maximumFractionDigits: 0 }),
        hp2: formatNumber(hp2Level, { maximumFractionDigits: 0 }),
      });
    }

    return {
      requestedText: formatNumericState(requested, 0, "W"),
      houseText: formatNumericState(house, 0, "W"),
      correctionText: formatSignedPower(roomCorrection),
      capacityText: formatNumericState(getOverviewHeatingCapacity(), 0, "W"),
      statusTitle,
      statusComparison,
      statusCorrection,
    };
  }

  export function getCurveOverviewModel() {
    // The strategy target is the effective target: the local curve, or the
    // external supply target while one is driving. The curve target alone
    // would misreport delta and status under an external target (issue #649).
    const strategyTarget = hasEntity("strategySupplyTarget") ? getEntityNumericValue("strategySupplyTarget") : Number.NaN;
    const curveTarget = hasEntity("curveSupplyTarget") ? getEntityNumericValue("curveSupplyTarget") : Number.NaN;
    const targetKey = Number.isNaN(strategyTarget) ? "curveSupplyTarget" : "strategySupplyTarget";
    const target = Number.isNaN(strategyTarget) ? curveTarget : strategyTarget;
    const supply = hasEntity("supplyTemp") ? getEntityNumericValue("supplyTemp") : Number.NaN;
    const outsideKey = getOverviewOutsideTempKey();
    const outside = outsideKey ? getEntityNumericValue(outsideKey) : Number.NaN;
    const targetDelta = Number.isNaN(target) || Number.isNaN(supply) ? Number.NaN : supply - target;
    const fallbackActive = Boolean(outsideKey) && Number.isNaN(outside);
    const activeSource = getEntityStateText("heatingSupplyTargetActiveSource", "");
    const externalActive = activeSource === "external";
    const selectedSource = getEntityStateText("heatingSupplyTargetSource", "");
    const knownExternalSource = ["OT thermostat", "HA input", "API input", "MQTT"].includes(selectedSource);
    let targetCopy = t("overview.curveTargetUnavailable");
    if (externalActive && !Number.isNaN(strategyTarget)) {
      targetCopy = t("overview.curveTargetExternal", {
        source: knownExternalSource ? optionLabel(selectedSource) : t("overview.curveTargetUnknownSource"),
        curve: formatOverviewStatValue("curveSupplyTarget"),
      });
    } else if (!Number.isNaN(curveTarget) && (activeSource === "curve" || (!hasEntity("heatingSupplyTargetActiveSource") && !hasEntity("strategySupplyTarget")))) {
      targetCopy = fallbackActive ? t("overview.curveTargetFallback") : t("overview.curveTargetLocal");
      if (hasEntity("maxWater") && !Number.isNaN(getEntityNumericValue("maxWater"))) {
        targetCopy += ` ${t("overview.curveTargetMaximum", { maximum: formatOverviewStatValue("maxWater") })}`;
      }
    }

    let statusTitle = externalActive ? t("overview.curveExternalTitle") : t("overview.curveOutdoorTitle");
    let statusCopy = externalActive
      ? t("overview.curveExternalCopy")
      : t("overview.curveOutdoorCopy");

    if (fallbackActive && !externalActive) {
      statusTitle = t("overview.curveFallbackTitle");
      statusCopy = t("overview.curveFallbackCopy");
    } else if (!Number.isNaN(targetDelta) && targetDelta < -1.0) {
      statusTitle = t("overview.curveBelowTitle");
      statusCopy = t("overview.curveBelowCopy");
    } else if (!Number.isNaN(targetDelta) && targetDelta > 1.0) {
      statusTitle = t("overview.curveAboveTitle");
      statusCopy = t("overview.curveAboveCopy");
    } else if (!Number.isNaN(targetDelta)) {
      statusTitle = t("overview.curveNearTitle");
      statusCopy = t("overview.curveNearCopy");
    }

    return {
      targetText: formatOverviewStatValue(targetKey),
      targetCopy,
      supplyText: formatOverviewStatValue("supplyTemp"),
      deltaText: formatSignedTemperature(targetDelta),
      capacityText: formatNumericState(getOverviewHeatingCapacity(), 0, "W"),
      statusTitle,
      statusCopy,
    };
  }

  export function getCoolingStartBlockTitle(reasonRaw) {
    const reason = String(reasonRaw || "").trim();
    if (reason === "Cooling minimum off-time") {
      return t("overview.coolingStartWaitTitle");
    }
    if (reason === "Compressor restart protection" || reason === "Startup inhibit after reboot") {
      return t("overview.coolingStartRestartTitle");
    }
    if (reason === "Compressor start limit (6/hour)") {
      return t("overview.coolingStartLimitTitle");
    }
    if (reason === "Waiting for confirmed cooling stop") {
      return t("overview.coolingStartStopTitle");
    }
    return t("overview.coolingStartBlockedTitle");
  }

  export function isCoolingPreflowForCooling() {
    const modeLabel = String(getEntityStateText("controlModeLabel", "") || "").toLowerCase();
    if (!modeLabel.includes("cm1")) {
      return false;
    }
    return isEntityActive("coolingRequestActive") && isEntityActive("coolingPermitted");
  }

  export function getCoolingOverviewModel() {
    const supply = getEntityNumericValue("supplyTemp");
    const guardMode = getEntityStateText("coolingGuardMode", "");
    const fallbackNightMin = getEntityStateText("coolingFallbackNightMinOutdoorTemp", "—");
    const supplyError = getEntityNumericValue("coolingSupplyError");
    const rawDemand = getEntityNumericValue("coolingDemandRaw");
    const permitted = isEntityActive("coolingPermitted");
    const requestActive = isEntityActive("coolingRequestActive");
    const blockReasonRaw = getEntityStateText("coolingBlockReason", t("overview.statusUnknown"));
    const blockReason = formatCoolingBlockReason(blockReasonRaw);
    const waitingForRoomRequest = isCoolingWaitingForRoomRequest(blockReasonRaw, requestActive);
    const startBlock = getCoolingStartBlockModel();
    const compressorRunning = getCoolingCompressorRunning();

    let statusTitle = t("overview.coolingWaitingTitle");
    let statusCopy = t("overview.coolingWaitingCopy");

    if (waitingForRoomRequest) {
      statusTitle = t("overview.coolingWaitingTitle");
      statusCopy = t("overview.coolingWaitingRoomCopy");
    } else if (!permitted) {
      statusTitle = t("overview.coolingBlockedTitle");
      statusCopy = t("overview.coolingBlockedCopy", { reason: blockReason });
    } else if (!requestActive) {
      statusTitle = t("overview.coolingReadyTitle");
      statusCopy = t("overview.coolingReadyCopy");
    } else if (startBlock.available && startBlock.blocked && !compressorRunning) {
      statusTitle = getCoolingStartBlockTitle(startBlock.reasonRaw);
      statusCopy = t("overview.coolingStartBlockedCopy", { detail: startBlock.display });
    } else if (!compressorRunning && isCoolingPreflowForCooling()) {
      statusTitle = t("overview.coolingPreflowTitle");
      statusCopy = t("overview.coolingPreflowCopy");
    } else if (!Number.isNaN(rawDemand) && rawDemand <= 0.0) {
      statusTitle = t("overview.coolingHoldingTitle");
      statusCopy = t("overview.coolingHoldingCopy");
    } else if (!Number.isNaN(supplyError) && supplyError > 1.0) {
      statusTitle = t("overview.coolingPullingTitle");
      statusCopy = t("overview.coolingPullingCopy");
    } else if (!Number.isNaN(supplyError) && supplyError > 0.2) {
      statusTitle = t("overview.coolingApproachingTitle");
      statusCopy = t("overview.coolingApproachingCopy");
    } else if (!Number.isNaN(supplyError)) {
      statusTitle = t("overview.coolingCalmTitle");
      statusCopy = t("overview.coolingCalmCopy");
    }

    return {
      targetText: formatOverviewStatValue("coolingSupplyTarget"),
      supplyText: formatOverviewStatValue("supplyTemp"),
      safeFloorText: formatOverviewStatValue("coolingEffectiveMinSupplyTemp"),
      guardMode,
      fallbackNightMin,
      demandText: formatOverviewStatValue("coolingDemandRaw"),
      statusTitle,
      statusCopy,
      permitted,
      requestActive,
      blockReason,
      waitingForRoomRequest,
      startBlock,
      compressorRunning,
    };
  }

  export function getOverviewStrategySectionModel() {
    if (isCoolingOverviewActive()) {
      const model = getCoolingOverviewModel();
      const guardMode = model.guardMode.toLowerCase();
      const unguardedMode = guardMode.includes("user responsibility");
      const fallbackMode = guardMode.includes("fallback");
      return {
        title: t("overview.strategyCoolingTitle"),
        copy: unguardedMode ? t("overview.strategyCoolingUnguardedCopy") : "",
        focusLabel: t("overview.strategyCoolingFocus"),
        focusValue: model.targetText,
        focusCopy: model.statusCopy,
        metrics: [
          { label: t("overview.strategyCoolingSupplyLabel"), value: model.supplyText, tone: "orange", note: t("overview.strategyCoolingSupplyNote") },
          {
            label: unguardedMode ? t("overview.strategyCoolingLimitUnguarded") : (fallbackMode ? t("overview.strategyCoolingLimitFallback") : t("overview.strategyCoolingLimitSafe")),
            value: model.safeFloorText,
            tone: "blue",
            note: unguardedMode
              ? t("overview.strategyCoolingLimitUnguardedNote")
              : (fallbackMode ? t("overview.strategyCoolingLimitFallbackNote", { value: model.fallbackNightMin }) : t("overview.strategyCoolingLimitSafeNote")),
          },
          { label: t("overview.strategyCoolingDemandLabel"), value: model.demandText, tone: "sky", note: t("overview.strategyCoolingDemandNote") },
        ],
      };
    }

    if (isCurveMode()) {
      const model = getCurveOverviewModel();
      return {
        title: t("overview.strategyCurveTitle"),
        focusLabel: t("overview.strategyCurveFocus"),
        focusValue: model.targetText,
        focusCopy: model.targetCopy,
        metrics: [
          { label: t("overview.strategyCurveSupplyLabel"), value: model.supplyText, tone: "orange", note: t("overview.strategyCurveSupplyNote") },
          { label: t("overview.strategyCurveDeltaLabel"), value: model.deltaText, tone: "blue", note: t("overview.strategyCurveDeltaNote") },
          { label: t("overview.strategyCapacityLabel"), value: model.capacityText, tone: "sky", note: t("overview.strategyCapacityNote") },
        ],
      };
    }

    const model = getPowerHouseOverviewModel();
    return {
      title: t("overview.strategyPhTitle"),
      focusLabel: t("overview.strategyPhFocus"),
      focusValue: model.requestedText,
      focusCopy: t("overview.strategyPhFocusCopy"),
      focusAction: "open-power-house-request-modal",
      focusActionLabel: t("overview.phRequestDetailAction"),
      metrics: [
        { label: t("overview.strategyPhHouseLabel"), value: model.houseText, tone: "blue", note: t("overview.strategyPhHouseNote") },
        { label: t("overview.strategyPhCorrectionLabel"), value: model.correctionText, tone: "orange", note: t("overview.strategyPhCorrectionNote") },
        { label: t("overview.strategyCapacityLabel"), value: model.capacityText, tone: "sky", note: t("overview.strategyCapacityNote") },
      ],
    };
  }

  export function renderOverviewNarrativePanel(model) {
    return renderOverviewShell({
      className: "oq-overview-system",
      title: model.title,
      copy: model.copy,
      signature: getRenderSignature(model),
      body: `
        <div class="oq-overview-hero">
          <div class="oq-overview-hero-main">
            <span class="oq-overview-focus-label">${escapeHtml(model.focusLabel)}</span>
            <strong>${escapeHtml(model.focusValue)}</strong>
            <p>${escapeHtml(model.focusCopy)}${model.focusAction
              ? ` <button type="button" class="oq-overview-focus-action" data-oq-action="${escapeHtml(model.focusAction)}">${escapeHtml(model.focusActionLabel || model.focusLabel)}</button>`
              : ""}</p>
          </div>
        </div>
        <div class="oq-overview-metrics oq-overview-metrics--three-column">
          ${model.metrics.map((metric) => renderOverviewMetricCard(metric.label, metric.value, metric.tone, metric.note)).join("")}
        </div>
      `,
    });
  }

  export function getOverviewPrimarySignal() {
    if (!isEntityActive("openquattEnabled")) {
      return {
        label: t("overview.primaryLabel"),
        value: t("overview.primaryOff"),
        tone: "orange",
      };
    }
    if (isCoolingOverviewActive()) {
      const model = getCoolingOverviewModel();
      const startBlocked = Boolean(model.startBlock?.available && model.startBlock.blocked && !model.compressorRunning);
      const tone = model.waitingForRoomRequest
        ? "neutral"
        : !model.permitted || startBlocked
        ? "orange"
        : model.statusTitle === t("overview.coolingCalmTitle") || model.statusTitle === t("overview.coolingHoldingTitle")
          ? "green"
          : model.statusTitle === t("overview.coolingReadyTitle") || model.statusTitle === t("overview.coolingWaitingTitle")
            ? "neutral"
            : "sky";
      return {
        label: t("overview.primaryLabel"),
        value: model.statusTitle,
        tone,
      };
    }
    if (isSystemInStandby()) {
      return {
        label: t("overview.primaryLabel"),
        value: t("overview.statusStandby"),
        tone: "neutral",
      };
    }
    const model = isCurveMode() ? getCurveOverviewModel() : getPowerHouseOverviewModel();
    const title = model.statusTitle;
    const tone = title === t("overview.phBalancedTitle") || title === t("overview.curveNearTitle")
      ? "green"
      : title === t("overview.phBuildingTitle") || title === t("overview.curveOutdoorTitle")
        ? "neutral"
        : "orange";
    return {
      label: t("overview.primaryLabel"),
      value: title,
      tone,
      comparison: model.statusComparison,
      correction: model.statusCorrection,
    };
  }

  export function getOverviewSystemSignal() {
    if (!isEntityActive("openquattEnabled")) {
      return {
        label: t("overview.systemLabel"),
        value: t("overview.systemFrost"),
        tone: "neutral",
      };
    }
    if (isCoolingOverviewActive()) {
      if (!isEntityActive("coolingPermitted")) {
        return {
          label: t("overview.systemLabel"),
          value: getEntityStateText("coolingBlockReason", t("overview.coolingBlockedFallback")),
          tone: "orange",
        };
      }
      if (isEntityActive("silentActive")) {
        return {
          label: t("overview.systemLabel"),
          value: t("overview.systemSilent"),
          tone: "neutral",
        };
      }
      return {
        label: t("overview.systemLabel"),
        value: t("overview.systemNormal"),
        tone: "neutral",
      };
    }
    if (isEntityActive("silentActive")) {
      return {
        label: t("overview.systemLabel"),
        value: t("overview.systemSilent"),
        tone: "neutral",
      };
    }
    if (isEntityActive("stickyActive")) {
      return {
        label: t("overview.systemLabel"),
        value: t("overview.systemPump"),
        tone: "neutral",
      };
    }
    return {
      label: t("overview.systemLabel"),
      value: t("overview.systemNormal"),
      tone: "neutral",
    };
  }

  // The Chill line, once a Chill is enabled: which units heat or cool (or "off"), the room and
  // target of a single active unit, and whether the heat pumps run for the Chills alone or for
  // the house with a Chill along ("Chill warmtepomphulp").
  export function getOverviewChillRow() {
    if (!isChillConfigured()) return null;
    const panels = CHILL_SLOT_CONFIGS.filter((panel) => isEntityActive(panel.keys.enabled));
    if (!panels.length) return null;
    const active = panels.map((panel) => ({ panel, mode: getChillCommandMode(panel) })).filter((unit) => unit.mode);
    const value = active.length
      ? active.map(({ panel, mode }) => t(mode === "cooling" ? "overview.chillCooling" : "overview.chillHeating", { name: getChillUnitLabel(panel) })).join(", ")
      : t("overview.chillOff");
    const notes = [];
    if (active.length === 1) {
      const { panel } = active[0];
      const room = getChillTelemetry(panel).room;
      const target = parseLooseNumber(getEntityValue(panel.keys.setpoint));
      if (room !== null && Number.isFinite(target)) {
        notes.push(t("overview.chillRoomTarget", { room: formatNumericState(room, 1, "°C"), target: formatNumericState(target, 1, "°C") }));
      }
    }
    const help = getEntityStateText("chillHeatPumpHelp", "");
    if (help === CHILL_HELP_CHILL_ONLY) notes.push(t("overview.chillHelpOnly"));
    else if (help === CHILL_HELP_WITH_HOUSE && active.length) notes.push(t("overview.chillHelpWithHouse"));
    return { label: t("overview.cardChill"), value, notes };
  }

  export function getOverviewStatusModel(strategyLabel, controlModeLabel) {
    const primary = getOverviewPrimarySignal();
    const modeCode = /^CM\d+/i.exec(String(controlModeLabel || "").trim())?.[0].toUpperCase() || "";
    const auxiliaryOnly = isAuxiliaryOnlyMode(controlModeLabel);
    const modeKey = auxiliaryOnly ? "settingsInstallation.sourceChoiceAuxiliary" : OVERVIEW_MODE_LABEL_KEYS[modeCode];
    const enabled = isEntityActive("openquattEnabled");
    const title = enabled && modeKey ? t(modeKey) : primary.value;
    const detail = enabled && modeKey && primary.value !== title ? primary.value : "";
    return {
      title,
      detail,
      comparison: primary.comparison || "",
      correction: primary.correction || "",
      tone: (modeCode === "CM4" && !auxiliaryOnly) || modeCode === "CM98" ? "orange" : primary.tone,
      rows: [
        { label: t("overview.cardStrategy"), value: strategyLabel },
        { label: t("overview.cardControlMode"), value: modeCode || controlModeLabel },
        { label: t("overview.cardSystem"), value: getOverviewSystemSignal().value },
        getOverviewChillRow(),
      ].filter(Boolean),
    };
  }

  export function renderOverviewStatusPanel(strategyLabel, controlModeLabel) {
    const model = getOverviewStatusModel(strategyLabel, controlModeLabel);
    return `
      <section class="oq-overview-statuspanel" aria-label="${escapeHtml(t("overview.statusPanelLabel"))}" data-render-signature="${escapeHtml(getRenderSignature(model))}">
        ${renderOverviewSectionHead(t("overview.statusPanelLabel"))}
        ${renderOverviewCardHero(model.title, model.detail, model.tone, model.comparison, model.correction)}
        <div class="oq-overview-cardrows">
          ${model.rows.map((row) => `
            <div class="oq-overview-row">
              <span>${escapeHtml(row.label)}</span>
              <strong>${escapeHtml(row.value)}${(row.notes || []).map((note) => `<small class="oq-overview-row-note">${escapeHtml(note)}</small>`).join("")}</strong>
            </div>
          `).join("")}
        </div>
      </section>
    `;
  }

  export function formatEstimatedCurrent(watts) {
    return Number.isFinite(watts) && watts >= 0
      ? `(~${formatNumber(watts / 230, { minimumFractionDigits: 1, maximumFractionDigits: 1 })}A)`
      : "";
  }

  export function getOverviewTopCards() {
    const coolingActive = isCoolingOverviewActive();
    const estimatedCurrent = formatEstimatedCurrent(parseLooseNumber(getEntityValue("totalPower")));
    return [
      { key: "totalPower", label: t("overview.topPower"), tone: "blue", valueSuffix: estimatedCurrent },
      { key: coolingActive ? "totalCoolingPower" : "totalHeat", label: coolingActive ? t("overview.topCoolingPower") : t("overview.topHeatingPower"), tone: "orange" },
      coolingActive
        ? { key: "totalEer", label: t("overview.topCopEer"), tone: "green" }
        : { key: "totalCop", label: t("overview.topCop"), tone: "green", note: getTotalCopDefrostNote() },
      { key: "flowSelected", label: t("overview.topFlow"), tone: "sky" },
    ];
  }

  export function getOverviewControlCards() {
    const openquattEnabled = isEntityActive("openquattEnabled");
    const openquattResumeAt = getEntityValue("openquattResumeAt");
    const openquattResumeScheduled = hasOpenQuattResumeSchedule(openquattResumeAt);
    const openquattResumeLoading = (state.loadingEntities || state.entitySyncInFlight) && !hasEntity("openquattResumeAt");
    const manualCoolingEnabled = isEntityActive("manualCoolingEnable");
    const coolingEnabled = hasEntity("coolingEnableSelected") ? isEntityActive("coolingEnableSelected") : manualCoolingEnabled;
    const coolingEffectiveSource = formatOverviewPermissionSource(getEntityStateText(COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY, ""));
    const coolingConfiguredSourceRaw = String(getEntityValue(COOLING_SCHEDULE_SOURCE_KEY) || "").trim();
    const coolingConfiguredSource = formatOverviewPermissionSource(getEntityValue(COOLING_SCHEDULE_SOURCE_KEY));
    const silentModeOverride = String(getEntityValue("silentModeOverride") || "Schedule");
    const coolingBlocked = !isEntityActive("coolingPermitted");
    const coolingRequestActive = isEntityActive("coolingRequestActive");
    const coolingModeActive = isCoolingControlMode();
    const coolingBlockReasonRaw = getEntityStateText("coolingBlockReason", "");
    const coolingWaitingForRoomRequest = isCoolingWaitingForRoomRequest(coolingBlockReasonRaw, coolingRequestActive);

    let coolingStatus = t("overview.coolingOff");
    let coolingCopy = coolingConfiguredSourceRaw === "Disabled"
      ? t("overview.coolingOffNoPermission")
      : coolingConfiguredSource && coolingConfiguredSource !== t("overview.permNone")
      ? t("overview.coolingOffSource", { source: coolingConfiguredSource })
      : t("overview.coolingOffGeneric");
    const coolingIsReady = String(coolingBlockReasonRaw).trim().toLowerCase() === "ready" || String(coolingBlockReasonRaw).trim().toLowerCase() === "gereed" || String(coolingBlockReasonRaw).trim().toLowerCase() === "gereed om te koelen";
    // De enige plek met de startblokkade is het koelregelmodel hierboven; de
    // kaart liegt nooit over draaien (alleen "Actief" bij draaiende compressor).
    const coolingCompressorRunning = getCoolingCompressorRunning();
    if (coolingEnabled && coolingModeActive && coolingCompressorRunning) {
      coolingStatus = t("overview.coolingActive");
      coolingCopy = appendCoolingPermissionSource(t("overview.coolingActiveCopy"), coolingEffectiveSource);
    } else if (coolingEnabled && coolingModeActive) {
      coolingStatus = t("overview.coolingOn");
      coolingCopy = appendCoolingPermissionSource(t("overview.coolingStartingCopy"), coolingEffectiveSource);
    } else if (coolingEnabled && coolingWaitingForRoomRequest) {
      coolingStatus = t("overview.coolingOn");
      coolingCopy = appendCoolingPermissionSource(t("overview.coolingWaitingRoomCardCopy"), coolingEffectiveSource);
    } else if (coolingEnabled && coolingBlocked && !coolingIsReady) {
      coolingStatus = t("overview.coolingBlockedCard");
      coolingCopy = appendCoolingPermissionSource(formatCoolingBlockReason(coolingBlockReasonRaw || t("overview.coolingWaitingSafe")), coolingEffectiveSource);
    } else if (coolingEnabled && coolingBlocked && coolingIsReady) {
      coolingStatus = t("overview.coolingOn");
      coolingCopy = appendCoolingPermissionSource(t("overview.coolingReadyCardCopy"), coolingEffectiveSource);
    } else if (coolingEnabled && coolingRequestActive) {
      coolingStatus = t("overview.coolingStarting");
      coolingCopy = appendCoolingPermissionSource(t("overview.coolingStartingCopy"), coolingEffectiveSource);
    } else if (coolingEnabled) {
      coolingStatus = t("overview.coolingOn");
      coolingCopy = appendCoolingPermissionSource(t("overview.coolingWaitingCardCopy"), coolingEffectiveSource);
    }

    // The segmented control already shows the chosen mode; the state line says whether it applies now.
    let silentStatus = t("overview.silentStateOff");
    let silentTone = "neutral";
    if (silentModeOverride === "On") {
      silentStatus = t("overview.silentStateOn");
      silentTone = "orange";
    } else if (silentModeOverride === "Schedule") {
      const silentActive = isEntityActive("silentActive");
      silentStatus = t(silentActive ? "overview.silentStateScheduleActive" : "overview.silentStateScheduleIdle");
      silentTone = silentActive ? "violet" : "neutral";
    }

    return [
      { key: "openquattEnabled", label: t("overview.controlCardTitle"), status: openquattEnabled ? t("overview.controlActive") : t("overview.controlPaused"), copy: openquattEnabled ? t("overview.controlAutoCopy") : openquattResumeScheduled ? t("overview.controlPausedScheduledCopy") : t("overview.controlPausedCopy"), tone: openquattEnabled ? "green" : "orange", kind: "openquatt-control", meta: openquattEnabled ? [] : [openquattResumeLoading ? { label: t("overview.resumeLabel"), value: t("overview.resumeLoading"), tone: "neutral", loading: true } : { label: openquattResumeScheduled ? t("overview.resumeAuto") : t("overview.resumeLabel"), value: openquattResumeScheduled ? formatOpenQuattResumeDateTime(openquattResumeAt, true) : t("overview.resumeManual"), tone: openquattResumeScheduled ? "orange" : "neutral" }] },
      { key: "manualCoolingEnable", label: t("overview.coolingCardTitle"), status: coolingStatus, copy: coolingCopy, buttonLabel: manualCoolingEnabled ? t("overview.coolingManualOff") : t("overview.coolingManualOn"), nextState: manualCoolingEnabled ? "off" : "on", tone: !coolingEnabled ? "neutral" : (coolingStatus === t("overview.coolingBlockedCard") ? "orange" : (coolingModeActive ? "blue" : "sky")), settingsAction: hasEntity(COOLING_SCHEDULE_SOURCE_KEY) && COOLING_SCHEDULE_TIME_KEYS.every((key) => hasEntity(key)) ? "open-cooling-schedule-modal" : "", settingsLabel: t("system.coolingScheduleTitle") },
      { key: "silentModeOverride", label: t("overview.silentCardTitle"), status: silentStatus, tone: silentTone, kind: "select", selectedOption: silentModeOverride, settingsAction: "open-silent-settings-modal", settingsLabel: t("overview.silentSettingsTitle"), options: [{ value: "Off", label: t("overview.silentOff") }, { value: "On", label: t("overview.coolingOn") }, { value: "Schedule", label: t("overview.silentSchedule") }] },
    ].filter((card) => hasEntity(card.key));
  }

  export function renderOverviewControlMeta(meta = []) {
    return !meta.length ? "" : `
      <div class="oq-overview-controlpanel-meta">
        ${meta.map((item) => `
          <div class="oq-overview-controlpanel-meta-item oq-overview-controlpanel-meta-item--${escapeHtml(item.tone || "neutral")}${item.loading ? " oq-overview-controlpanel-meta-item--loading" : ""}">
            <span>${escapeHtml(item.label)}</span>
            <strong>${item.loading ? `
              <span class="oq-overview-controlpanel-loading">
                <span class="oq-overview-controlpanel-spinner" aria-hidden="true"></span>
                <span>${escapeHtml(item.value)}</span>
              </span>
            ` : escapeHtml(item.value)}</strong>
          </div>
        `).join("")}
      </div>
    `;
  }

  export function renderOverviewControlButton({ className, action, label, busy = false, loading = false, attrs = "" }) {
    return `
      <button
        class="${className}${busy ? " is-busy" : ""}"
        type="button"
        ${action ? `data-oq-action="${escapeHtml(action)}"` : ""}
        ${attrs}
        ${state.busyAction || loading ? "disabled" : ""}
      >${loading ? `
        <span class="oq-overview-controlpanel-loading">
          <span class="oq-overview-controlpanel-spinner" aria-hidden="true"></span>
          <span>${escapeHtml(label)}</span>
        </span>
      ` : escapeHtml(busy ? t("common.busy") : label)}</button>
    `;
  }

  function renderOverviewControlSettingsButton(card) {
    return !card.settingsAction ? "" : `<button class="oq-overview-controlpanel-icon" type="button" data-oq-action="${escapeHtml(card.settingsAction)}" aria-label="${escapeHtml(card.settingsLabel)}" title="${escapeHtml(card.settingsLabel)}">${renderOqIcon("settings")}</button>`;
  }

  export function renderOverviewControlActions(card) {
    if (card.kind === "openquatt-control") {
      const busy = state.busyAction === "openquatt-regulation";
      const resumeLoading = (state.loadingEntities || state.entitySyncInFlight) && !hasEntity("openquattResumeAt");
      return isEntityActive("openquattEnabled")
        ? `<div class="oq-overview-controlpanel-actions">${renderOverviewControlButton({ className: "oq-overview-controlpanel-toggle", action: "open-openquatt-pause-modal", label: t("overview.pauseControl"), busy })}</div>`
        : `
          <div class="oq-overview-controlpanel-actions oq-overview-controlpanel-actions--split">
            ${renderOverviewControlButton({ className: "oq-overview-controlpanel-toggle", action: "enable-openquatt-now", label: t("overview.enableNow"), busy })}
            ${resumeLoading
              ? renderOverviewControlButton({ className: "oq-overview-controlpanel-segment oq-overview-controlpanel-segment--loading", action: "", label: t("overview.resumeLoadingOptions"), loading: true })
              : renderOverviewControlButton({ className: "oq-overview-controlpanel-segment", action: "open-openquatt-pause-modal", label: hasOpenQuattResumeSchedule() ? t("overview.resumeChange") : t("overview.resumeSchedule") })
            }
          </div>
        `;
    }

    if (card.kind === "select") {
      const busy = state.busyAction === `save-${card.key}`;
      return `
        <div class="oq-overview-controlpanel-actions oq-overview-controlpanel-actions--split">
          <div class="oq-overview-controlpanel-segmented">
            ${card.options.map((option) => renderOverviewControlButton({
              className: `oq-overview-controlpanel-segment${card.selectedOption === option.value ? " is-selected" : ""}`,
              action: "select-overview-control-option",
              label: option.label,
              busy,
              attrs: `data-control-key="${escapeHtml(card.key)}" data-control-option="${escapeHtml(option.value)}"`,
            })).join("")}
          </div>
          ${renderOverviewControlSettingsButton(card)}
        </div>
      `;
    }

    return `
      <div class="oq-overview-controlpanel-actions${card.settingsAction ? " oq-overview-controlpanel-actions--split" : ""}">
        ${renderOverviewControlButton({
          className: "oq-overview-controlpanel-toggle",
          action: "toggle-overview-control",
          label: card.buttonLabel,
          busy: state.busyAction === `switch-${card.key}`,
          attrs: `data-control-key="${escapeHtml(card.key)}" data-control-state="${escapeHtml(card.nextState)}"`,
        })}
        ${renderOverviewControlSettingsButton(card)}
      </div>
    `;
  }

  export function renderOverviewControlPanels() {
    const cards = getOverviewControlCards();
    if (!cards.length) {
      return "";
    }

    return `
      <section class="oq-overview-controlpanel-stack" aria-label="${escapeHtml(t("overview.controlPanelLabel"))}">
        ${renderOverviewSectionHead(t("overview.controlPanelLabel"))}
        ${cards.map((card) => `
          <article class="oq-overview-controlpanel oq-overview-controlpanel--${escapeHtml(card.tone)}">
            <div class="oq-overview-controlpanel-head">
              <div class="oq-overview-controlpanel-name">
                <span>${escapeHtml(card.label)}</span>
                <strong class="oq-overview-controlpanel-state oq-overview-controlpanel-state--${escapeHtml(card.tone)}">${escapeHtml(card.status)}</strong>
              </div>
              ${renderOverviewControlActions(card)}
            </div>
            ${card.copy && card.tone !== "neutral" && card.tone !== "green" ? `<p>${escapeHtml(card.copy)}</p>` : ""}
            ${renderOverviewControlMeta(card.meta)}
          </article>
        `).join("")}
      </section>
    `;
  }

  export function renderOverviewSummaryShell(strategyLabel) {
    const controlModeLabel = getEntityStateText("controlModeLabel");
    const warmupProgress = getWarmupProgressText();
    return `
      <section class="oq-overview-summary-shell">
        <p class="oq-overview-warmup" data-oq-overview-warmup ${warmupProgress ? "" : "hidden"}>${escapeHtml(warmupProgress)}</p>
        <section class="oq-overview-kpis" aria-label="${escapeHtml(t("overview.summaryKpis"))}">
          <div class="oq-overview-top">
            ${renderOverviewStatCards(getOverviewTopCards())}
          </div>
        </section>
        <div class="oq-overview-summary-layout">
          ${renderOverviewStatusPanel(strategyLabel, controlModeLabel)}
          ${renderOverviewTempsPanel()}
          <aside class="oq-overview-summary-side" data-render-signature="${escapeHtml(getOverviewControlsRenderSignature())}">${renderOverviewControlPanels()}</aside>
        </div>
      </section>
    `;
  }

  export function getOverviewTempsModel() {
    const outsideTempKey = getOverviewOutsideTempKey();
    const returnTempKey = getOverviewReturnTempKey();
    if (isCoolingOverviewActive()) {
      return {
        title: t("overview.tempsCoolingTitle"),
        rows: [
          { label: t("overview.tempRoom"), key: "roomTemp" },
          { label: t("overview.tempRoomSetpoint"), key: "roomSetpoint" },
          { label: t("overview.tempSupply"), key: "supplyTemp" },
          { label: t("overview.tempCoolingTarget"), key: "coolingSupplyTarget" },
          { label: t("overview.tempSafeFloor"), key: "coolingMinimumSafeSupplyTemp" },
          { label: t("overview.tempDewPoint"), key: "coolingDewPointSelected" },
        ],
      };
    }
    return {
      title: t("overview.tempsTitle"),
      rows: [
        { label: t("overview.tempRoom"), key: "roomTemp" },
        { label: t("overview.tempRoomSetpoint"), key: "roomSetpoint" },
        { label: t("overview.tempSupply"), key: "supplyTemp" },
        ...(returnTempKey ? [{ label: t("overview.tempReturn"), key: returnTempKey }] : []),
        outsideTempKey
          ? { label: t("overview.tempOutside"), key: outsideTempKey }
          : { label: t("overview.tempOutside"), key: "", value: "—" },
      ],
    };
  }

  export function getOverviewTempsRenderSignature(model = getOverviewTempsModel()) {
    return getRenderSignature({
      ...model,
      values: model.rows.map((row) => row.value || getEntityStateText(row.key)),
    });
  }

  export function getOverviewRoomDetail(roomKey, setpointKey) {
    const setpoint = getOverviewReading(setpointKey);
    const delta = parseLooseNumber(getEntityValue(roomKey)) - parseLooseNumber(getEntityValue(setpointKey));
    const detail = t("overview.tempHeroDetail", { setpoint });
    if (!Number.isFinite(delta) || Math.abs(delta) < 0.05) {
      return detail;
    }
    const deltaText = formatNumericState(Math.abs(delta), 1, "°C");
    return `${detail} · ${t(delta < 0 ? "overview.tempHeroBelow" : "overview.tempHeroAbove", { value: deltaText })}`;
  }

  export function renderOverviewTempsPanel() {
    const model = getOverviewTempsModel();
    const [room, setpoint, ...rows] = model.rows;
    return renderOverviewShell({
      className: "oq-overview-temps",
      title: model.title,
      signature: getOverviewTempsRenderSignature(model),
      body: `
        ${renderOverviewCardHero(getOverviewReading(room.key), getOverviewRoomDetail(room.key, setpoint.key))}
        <div class="oq-overview-cardrows">
          ${rows.map((row) => renderTempRow(row.label, row.key, row.value || "")).join("")}
        </div>
      `,
    });
  }

  export const OVERVIEW_TREND_MAX_POINTS = 360;
  export const OVERVIEW_TREND_MIN_EFFICIENCY_INPUT_W = 100;

  export function getOverviewTrendWindowHours() {
    const normalized = normalizeTrendWindowHours(state.trendWindowHours || DEFAULT_TREND_WINDOW_HOURS);
    if (normalized !== state.trendWindowHours) {
      setTrendWindowHours(normalized);
    }
    return normalized;
  }

  export function getOverviewTrendWindowMs(windowHours = getOverviewTrendWindowHours()) {
    return Math.max(1, Number(windowHours) || 24) * 60 * 60 * 1000;
  }

  export function formatOverviewTrendWindowLabel(windowHours = getOverviewTrendWindowHours()) {
    const hours = Number(windowHours) || 24;
    if (hours >= 72 && hours % 24 === 0) {
      return t("overview.trendWindowDays", { days: formatNumber(hours / 24, { maximumFractionDigits: 0 }) });
    }
    return t("overview.trendWindowHours", { hours: formatNumber(hours, { maximumFractionDigits: 0 }) });
  }

  export function formatOverviewTrendWindowText(windowHours = getOverviewTrendWindowHours()) {
    const hours = Number(windowHours) || 24;
    if (hours >= 72 && hours % 24 === 0) {
      const days = hours / 24;
      return days === 1 ? t("overview.trendWindowDayOne", { days: formatNumber(days, { maximumFractionDigits: 0 }) }) : t("overview.trendWindowDayOther", { days: formatNumber(days, { maximumFractionDigits: 0 }) });
    }
    return t("overview.trendWindowHoursText", { hours: formatNumber(hours, { maximumFractionDigits: 0 }) });
  }

  export function formatOverviewTrendDateTimeLabel(timestamp) {
    if (!Number.isFinite(timestamp)) {
      return "—";
    }
    return formatDateTime(timestamp, {
      day: "numeric",
      month: "short",
      hour: "2-digit",
      minute: "2-digit",
    });
  }

  export function parseOverviewTrendRow(row) {
    const parts = String(row || "").trim().split("|");
    if (parts.length < 5) {
      return null;
    }

    const timestamp = Number(parts[0]);
    if (!Number.isFinite(timestamp)) {
      return null;
    }

    const parseValue = (value) => {
      const numeric = Number(value);
      return Number.isFinite(numeric) ? numeric : null;
    };

    return {
      t: timestamp,
      outside: parseValue(parts[1]),
      supply: parseValue(parts[2]),
      room: parts.length >= 8 ? parseValue(parts[3]) : null,
      roomSetpoint: parts.length >= 8 ? parseValue(parts[4]) : null,
      flow: parts.length >= 8 ? parseValue(parts[5]) : null,
      input: parts.length >= 8 ? parseValue(parts[6]) : parseValue(parts[3]),
      output: parts.length >= 8 ? parseValue(parts[7]) : parseValue(parts[4]),
      supplyTarget: parts.length >= 10 ? parseValue(parts[8]) : null,
      phouseRequest: parts.length >= 10 ? parseValue(parts[9]) : null,
    };
  }

  export function isDevPreviewEnvironment() {
    return Boolean(
      (__OQ_PREVIEW__ && typeof window !== "undefined" && window.__OQ_DEV_CONTROLS__)
      || (__OQ_PREVIEW__ && typeof window !== "undefined" && window.__OQ_DEV_META)
    );
  }

  export function getOverviewTrendDevMockSamples(windowHours = getOverviewTrendWindowHours()) {
    if (!__OQ_PREVIEW__ || typeof window === "undefined" || !window.__OQ_DEV_TREND_MOCKS__ || typeof window.__OQ_DEV_TREND_MOCKS__.buildTrendPreviewSamples !== "function") {
      return [];
    }
    return window.__OQ_DEV_TREND_MOCKS__.buildTrendPreviewSamples(windowHours);
  }

  export function getOverviewTrendSamples() {
    const windowMs = getOverviewTrendWindowMs();
    const raw = String(state.trendHistoryRaw || "").trim();
    if (!raw) {
      return isDevPreviewEnvironment() ? getOverviewTrendDevMockSamples() : [];
    }

    const rows = raw
      .split(/\r?\n/)
      .map(parseOverviewTrendRow)
      .filter(Boolean);

    const latestTimestamp = rows.length ? rows[rows.length - 1].t : Number.NaN;
    const endTime = Number.isFinite(state.trendHistoryNowMs)
      ? state.trendHistoryNowMs
      : (Number.isFinite(latestTimestamp) ? latestTimestamp : Number.NaN);

    if (!Number.isFinite(endTime)) {
      return rows.length ? rows.slice(-OVERVIEW_TREND_MAX_POINTS) : getOverviewTrendDevMockSamples();
    }

    const cutoff = Math.max(0, endTime - windowMs);
    const filtered = rows.filter((sample) => sample.t >= cutoff).slice(-OVERVIEW_TREND_MAX_POINTS);
    if (filtered.length) {
      return filtered;
    }
    return isDevPreviewEnvironment() ? getOverviewTrendDevMockSamples(windowHours) : [];
  }

  export function getOverviewTrendCardsModel() {
    const windowHours = getOverviewTrendWindowHours();
    const windowText = formatOverviewTrendWindowText(windowHours);
    const samples = getOverviewTrendSamples();
    const isMockData = isDevPreviewEnvironment() && samples.length === 0;
    const coolingActive = isCoolingOverviewActive();
    return [
      {
        id: "temperatures",
        title: t("overview.trendCardTemperatures"),
        copy: t("overview.trendCardTemperaturesCopy", { window: windowText }),
        tone: "orange",
        samples,
        mock: isMockData,
        windowHours,
        series: [
          { id: "outside", sampleKey: "outside", currentKey: "outsideTempSelected", label: t("overview.trendSeriesOutside"), tone: "orange", decimals: 1, unit: " °C" },
          { id: "supply", sampleKey: "supply", currentKey: "supplyTemp", label: t("overview.trendSeriesSupply"), tone: "blue", decimals: 1, unit: " °C" },
          { id: "supplyTarget", sampleKey: "supplyTarget", currentKey: "strategySupplyTarget", activeStrategyCode: 2, inactiveValue: t("overview.trendTargetNotApplicable"), fallbackToHistory: false, label: t("overview.trendSeriesSupplyTarget"), pillLabel: t("overview.trendPillTarget"), tone: "violet", decimals: 1, unit: " °C" },
        ],
      },
      {
        id: "power",
        title: t("overview.trendCardPower"),
        copy: t("overview.trendCardPowerCopy", { window: windowText }),
        tone: "green",
        samples,
        mock: isMockData,
        windowHours,
        series: [
          { id: "input", sampleKey: "input", currentKey: "totalPower", label: t("overview.topPower"), pillLabel: t("overview.trendPillElectric"), tone: "green", decimals: 0, unit: " W" },
          { id: "output", sampleKey: "output", currentKey: coolingActive ? "totalCoolingPower" : "totalHeat", label: coolingActive ? t("overview.topCoolingPower") : t("overview.topHeatingPower"), pillLabel: coolingActive ? t("overview.trendPillCooling") : t("overview.trendPillHeating"), tone: "sky", decimals: 0, unit: " W" },
          { id: "phouseRequest", sampleKey: "phouseRequest", currentKey: "phouseReq", requiredCurrentKey: "strategyRequestedPower", activeStrategyCode: 3, fallbackToHistory: false, label: t("overview.trendSeriesPhouseRequest"), pillLabel: t("overview.trendPillPhouseRequest"), tone: "violet", decimals: 0, unit: " W" },
        ],
      },
      {
        id: "rendement",
        title: t("overview.trendCardEfficiency"),
        copy: t("overview.trendCardEfficiencyCopy", { window: windowText }),
        tone: "slate",
        samples,
        mock: isMockData,
        windowHours,
        series: [
          {
            id: "cop",
            label: t("overview.topCop"),
            tone: "slate",
            decimals: 1,
            unit: "",
            currentKey: coolingActive ? "totalEer" : "totalCop",
            derive: (sample) => {
              const input = Number(sample?.input);
              const output = Number(sample?.output);
              if (!Number.isFinite(input) || !Number.isFinite(output) || input < OVERVIEW_TREND_MIN_EFFICIENCY_INPUT_W) {
                return Number.NaN;
              }
              return output / input;
            },
          },
        ],
      },
      {
        id: "comfort",
        title: t("overview.trendCardComfort"),
        copy: t("overview.trendCardComfortCopy", { window: windowText }),
        tone: "blue",
        samples,
        mock: isMockData,
        windowHours,
        series: [
          { id: "roomTemp", sampleKey: "room", currentKey: "roomTemp", label: t("overview.tempRoom"), pillLabel: t("overview.trendPillRoom"), tone: "blue", decimals: 1, unit: " °C" },
          { id: "roomSetpoint", sampleKey: "roomSetpoint", currentKey: "roomSetpoint", label: t("overview.tempRoomSetpoint"), pillLabel: t("overview.trendPillSetpoint"), tone: "orange", decimals: 1, unit: " °C" },
        ],
      },
      {
        id: "flow",
        title: t("overview.topFlow"),
        copy: t("overview.trendCardFlowCopy", { window: windowText }),
        tone: "sky",
        samples,
        mock: isMockData,
        windowHours,
        series: [
          { id: "flow", sampleKey: "flow", currentKey: "flowSelected", label: t("overview.topFlow"), tone: "sky", decimals: 0, unit: " L/h", axisMin: 0, axisTickStep: 250 },
        ],
      },
    ];
  }

  export function getOverviewTrendCardSignature(card) {
    const latest = card.samples[card.samples.length - 1] || null;
    return getRenderSignature({
      id: card.id,
      windowHours: card.windowHours,
      sampleCount: card.samples.length,
      firstTimestamp: card.samples[0]?.t || 0,
      lastTimestamp: latest?.t || 0,
      trendSignature: state.trendHistorySignature || "",
      latestValues: latest ? [
        latest.outside,
        latest.supply,
        latest.room,
        latest.roomSetpoint,
        latest.flow,
        latest.input,
        latest.output,
        latest.supplyTarget,
        latest.phouseRequest,
      ] : [],
      hiddenSeries: card.series.map((series) => Boolean(state.trendHiddenSeries[`${card.id}:${series.id}`])),
    });
  }

  export function getVisibleOverviewTrendSeries(card) {
    return card.series.filter((series) => !state.trendHiddenSeries[`${card.id}:${series.id}`]);
  }

  export function getOverviewTrendSeriesValue(series, sample) {
    if (!series || !sample) {
      return Number.NaN;
    }
    const raw = typeof series.derive === "function"
      ? series.derive(sample)
      : sample?.[series.sampleKey];
    if (raw == null || raw === "") {
      return Number.NaN;
    }
    const numeric = Number(raw);
    return Number.isFinite(numeric) ? numeric : Number.NaN;
  }

  export function getOverviewTrendRange(samples, series) {
    const values = [];
    samples.forEach((sample) => {
      series.forEach((item) => {
        const numeric = getOverviewTrendSeriesValue(item, sample);
        if (Number.isFinite(numeric)) {
          values.push(numeric);
        }
      });
    });

    if (!values.length) {
      return { min: 0, max: 1 };
    }

    return {
      min: Math.min(...values),
      max: Math.max(...values),
    };
  }

  export function getNiceTickStep(rawStep) {
    if (!Number.isFinite(rawStep) || rawStep <= 0) {
      return 1;
    }
    const exponent = Math.floor(Math.log10(rawStep));
    const fraction = rawStep / (10 ** exponent);
    let niceFraction;
    if (fraction <= 1) {
      niceFraction = 1;
    } else if (fraction <= 2) {
      niceFraction = 2;
    } else if (fraction <= 5) {
      niceFraction = 5;
    } else {
      niceFraction = 10;
    }
    return niceFraction * (10 ** exponent);
  }

  export function getOverviewTrendAxisTicks(range, series) {
    const rangeMin = Number.isFinite(range?.min) ? range.min : 0;
    const rangeMax = Number.isFinite(range?.max) ? range.max : 1;
    const rangeSpan = Math.max(rangeMax - rangeMin, 1);
    const explicitAxisMin = Array.isArray(series)
      ? series.map((item) => Number(item?.axisMin)).find((value) => Number.isFinite(value))
      : Number.NaN;
    const explicitAxisMax = Array.isArray(series)
      ? series.map((item) => Number(item?.axisMax)).find((value) => Number.isFinite(value))
      : Number.NaN;
    const explicitTickStep = Array.isArray(series)
      ? series.map((item) => Number(item?.axisTickStep)).find((value) => Number.isFinite(value) && value > 0)
      : Number.NaN;
    const tickStep = Math.max(1, Number.isFinite(explicitTickStep) ? explicitTickStep : getNiceTickStep(rangeSpan / 4));
    const ticks = [];

    if (Number.isFinite(explicitAxisMin) || Number.isFinite(explicitAxisMax)) {
      const axisMin = Number.isFinite(explicitAxisMin) ? explicitAxisMin : 0;
      const axisMax = Number.isFinite(explicitAxisMax) ? explicitAxisMax : Math.ceil(rangeMax / tickStep) * tickStep;
      const firstTick = Math.floor(axisMin / tickStep) * tickStep;
      const lastTick = Math.ceil(axisMax / tickStep) * tickStep;
      for (let value = firstTick; value <= lastTick + (tickStep * 0.5); value += tickStep) {
        ticks.push(value);
      }
    } else {
      const tickRatio = rangeSpan / tickStep;
      const tickCount = tickRatio <= 1.8 ? 3 : (tickRatio <= 4.25 ? 5 : 7);
      const halfCount = Math.floor(tickCount / 2);
      const midpoint = (rangeMin + rangeMax) / 2;
      const centerTick = Math.round(midpoint / tickStep) * tickStep;
      for (let index = -halfCount; index <= halfCount; index += 1) {
        ticks.push(centerTick + (index * tickStep));
      }
    }

    const axisMin = ticks[0];
    const axisMax = ticks[ticks.length - 1];
    return {
      ticks,
      axisMin,
      axisMax,
      axisDecimals: 0,
    };
  }

  export function getOverviewTrendChartModel(samples, series, options = {}) {
    const rawWindowHours = Number(options.windowHours);
    const windowHours = Number.isFinite(rawWindowHours) ? rawWindowHours : getOverviewTrendWindowHours();
    const windowMs = getOverviewTrendWindowMs(windowHours);
    const width = 640;
    const height = 220;
    const left = 46;
    const right = 18;
    const top = 18;
    const bottom = 34;
    const plotWidth = width - left - right;
    const plotHeight = height - top - bottom;
    const latest = samples[samples.length - 1];
    const mockData = Boolean(options.mockData);
    const endTime = mockData
      ? windowMs
      : (Number.isFinite(state.trendHistoryNowMs) ? state.trendHistoryNowMs : (latest ? latest.t : 0));
    const startTime = mockData ? 0 : (endTime - windowMs);
    const span = Math.max(endTime - startTime, 1);
    const uptimeMs = span;
    const rawRange = getOverviewTrendRange(samples, series);
    const paddedRange = rawRange.min === rawRange.max
      ? {
          min: rawRange.min - 1,
          max: rawRange.max + 1,
        }
      : {
          min: rawRange.min - Math.max((rawRange.max - rawRange.min) * 0.12, 1),
          max: rawRange.max + Math.max((rawRange.max - rawRange.min) * 0.12, 1),
        };
    const axisTicks = getOverviewTrendAxisTicks(rawRange, series);
    // The drawn range covers every tick, so each label sits at its real value instead of being clamped to an edge.
    const displayRange = {
      min: Math.min(paddedRange.min, axisTicks.axisMin),
      max: Math.max(paddedRange.max, axisTicks.axisMax),
    };

    const xOf = (timestamp) => left + (((timestamp - startTime) / span) * plotWidth);
    const yOf = (value) => {
      if (!Number.isFinite(value)) {
        return Number.NaN;
      }
      const ratio = (value - displayRange.min) / Math.max(displayRange.max - displayRange.min, 1);
      return top + ((1 - Math.min(1, Math.max(0, ratio))) * plotHeight);
    };

    const gridXs = [0, 0.5, 1].map((fraction) => left + (plotWidth * fraction));
    const gridYs = axisTicks.ticks.map((value) => yOf(value));
    const yAxisLabels = axisTicks.ticks.map((value, index) => {
      return {
        x: left - 10,
        y: gridYs[index],
        text: formatNumericState(value, axisTicks.axisDecimals),
      };
    });

    const points = samples.map((sample) => {
      const x = xOf(sample.t);
      const values = series.map((item) => {
        const numeric = getOverviewTrendSeriesValue(item, sample);
        if (!Number.isFinite(numeric)) {
          return null;
        }
        return {
          seriesId: item.id || item.sampleKey || item.label,
          tone: item.tone,
          label: item.label,
          decimals: item.decimals,
          unit: item.unit,
          value: numeric,
          x,
          y: yOf(numeric),
        };
      });
      return {
        sample,
        x,
        values,
      };
    });

    const tracks = series.flatMap((item) => {
      const segments = [];
      let current = [];
      samples.forEach((sample) => {
        const numeric = getOverviewTrendSeriesValue(item, sample);
        if (!Number.isFinite(numeric)) {
          if (current.length) {
            segments.push(current);
            current = [];
          }
          return;
        }

        current.push({
          x: xOf(sample.t),
          y: yOf(numeric),
        });
      });
      if (current.length) {
        segments.push(current);
      }

      return segments.map((segment) => {
        if (segment.length < 2) {
          return {
            tone: item.tone,
            points: segment,
            path: "",
          };
        }

        return {
          tone: item.tone,
          points: segment,
          path: segment.map((point, pointIndex) => `${pointIndex === 0 ? "M" : "L"} ${point.x.toFixed(1)} ${point.y.toFixed(1)}`).join(" "),
        };
      });
    });

    return {
      width,
      height,
      left,
      right,
      top,
      bottom,
      plotWidth,
      plotHeight,
      latest,
      uptimeMs,
      endTime,
      startTime,
      span,
      windowHours,
      range: rawRange,
      displayRange,
      gridXs,
      gridYs,
      yAxisLabels,
      points,
      tracks,
      series,
    };
  }

  export function getOverviewTrendRenderSignature() {
    return getRenderSignature({
      windowHours: getOverviewTrendWindowHours(),
      trendSignature: state.trendHistorySignature || "",
      trendNowMs: Number.isFinite(state.trendHistoryNowMs) ? state.trendHistoryNowMs : 0,
      coolingActive: isCoolingOverviewActive(),
      hiddenSeries: state.trendHiddenSeries,
    });
  }

  export function getOverviewTrendCardById(cardId) {
    return getOverviewTrendCardsModel().find((card) => card.id === cardId) || null;
  }

  export function getNearestOverviewTrendPointIndex(model, x) {
    if (!model || !Array.isArray(model.points) || model.points.length === 0) {
      return -1;
    }

    let nearestIndex = 0;
    let nearestDistance = Math.abs(model.points[0].x - x);
    model.points.forEach((point, index) => {
      const distance = Math.abs(point.x - x);
      if (distance < nearestDistance) {
        nearestIndex = index;
        nearestDistance = distance;
      }
    });
    return nearestIndex;
  }

  export function renderOverviewTrendLatestPill(series, sample) {
    const formattedValue = formatOverviewTrendSeriesCurrentValue(series, sample);
    const cardId = series.cardId || "";
    const hidden = Boolean(state.trendHiddenSeries[`${cardId}:${series.id}`]);
    return `
      <button class="oq-overview-trend-pill oq-overview-trend-pill--${escapeHtml(series.tone)}${hidden ? " is-hidden" : ""}" type="button" data-oq-action="toggle-trend-series" data-trend-card="${escapeHtml(cardId)}" data-trend-series="${escapeHtml(series.id)}" data-oq-trend-current="${escapeHtml(series.id)}" aria-label="${escapeHtml(`${series.label}: ${formattedValue}`)}" aria-pressed="${hidden ? "false" : "true"}">
        <span>${escapeHtml(series.pillLabel || series.label)}</span>
        <strong>${escapeHtml(formattedValue)}</strong>
      </button>
    `;
  }

  function getOverviewTrendEntityValue(key) {
    const raw = hasEntity(key) ? getEntityValue(key) : null;
    if (raw == null || raw === "") {
      return Number.NaN;
    }
    const numeric = Number(raw);
    return Number.isFinite(numeric) ? numeric : Number.NaN;
  }

  function formatOverviewTrendSeriesCurrentValue(series, sample) {
    const activeStrategy = getOverviewTrendEntityValue("strategyActiveCode");
    if (series.inactiveValue && Number.isFinite(activeStrategy) && activeStrategy !== series.activeStrategyCode) {
      return series.inactiveValue;
    }
    return formatNumericState(getOverviewTrendSeriesCurrentValue(series, sample), series.decimals, series.unit);
  }

  export function getOverviewTrendSeriesCurrentValue(series, fallbackSample) {
    if (series?.currentKey === "totalCop") {
      return getLiveHeatingCopValue("totalCop");
    }
    if (series?.activeStrategyCode && getOverviewTrendEntityValue("strategyActiveCode") !== series.activeStrategyCode) {
      return Number.NaN;
    }
    if (series?.requiredCurrentKey && !Number.isFinite(getOverviewTrendEntityValue(series.requiredCurrentKey))) {
      return Number.NaN;
    }
    if (series?.currentKey) {
      const current = getOverviewTrendEntityValue(series.currentKey);
      if (Number.isFinite(current)) {
        return current;
      }
    }
    if (series?.fallbackToHistory === false) {
      return Number.NaN;
    }
    return getOverviewTrendSeriesValue(series, fallbackSample);
  }

  export function patchOverviewTrendCurrentValues(root) {
    if (!root) {
      return;
    }
    getOverviewTrendCardsModel().forEach((card) => {
      const cardElement = root.querySelector(`[data-oq-trend-card="${card.id}"]`);
      const latest = card.samples[card.samples.length - 1] || null;
      if (!cardElement) {
        return;
      }
      card.series.forEach((series) => {
        const pill = cardElement.querySelector(`[data-oq-trend-current="${series.id}"]`);
        const valueElement = pill?.querySelector("strong");
        const nextValue = formatOverviewTrendSeriesCurrentValue(series, latest);
        if (valueElement && valueElement.textContent !== nextValue) {
          valueElement.textContent = nextValue;
        }
        if (pill) {
          const nextLabel = `${series.label}: ${nextValue}`;
          if (pill.getAttribute("aria-label") !== nextLabel) {
            pill.setAttribute("aria-label", nextLabel);
          }
        }
      });
    });
  }

  export function renderOverviewTrendChart(samples, series, mockData = false, windowHours = getOverviewTrendWindowHours()) {
    const model = getOverviewTrendChartModel(samples, series, { mockData, windowHours });
    const windowText = formatOverviewTrendWindowText(windowHours);
    const startLabel = formatOverviewTrendDateTimeLabel(model.startTime);
    const midpointLabel = formatOverviewTrendDateTimeLabel(model.startTime + (model.span / 2));
    const endLabel = formatOverviewTrendDateTimeLabel(model.endTime);
    const seriesPaths = model.tracks.flatMap((track) => {
      if (track.points.length < 2) {
        const point = track.points[0];
        if (!point) {
          return [];
        }
        return `
          <circle
            cx="${point.x.toFixed(1)}"
            cy="${point.y.toFixed(1)}"
            r="3.8"
            class="oq-overview-trend-dot oq-overview-trend-dot--${escapeHtml(track.tone)}"
          ></circle>
        `;
      }

      return `
        <path d="${track.path}" class="oq-overview-trend-line oq-overview-trend-line--${escapeHtml(track.tone)}"></path>
        <circle
          cx="${track.points[track.points.length - 1].x.toFixed(1)}"
          cy="${track.points[track.points.length - 1].y.toFixed(1)}"
          r="3.8"
          class="oq-overview-trend-dot oq-overview-trend-dot--${escapeHtml(track.tone)}"
        ></circle>
      `;
    }).join("");

    return `
      <svg class="oq-overview-trend-chart" viewBox="0 0 ${model.width} ${model.height}" role="img" aria-label="${escapeHtml(t("overview.trendChartLabel", { window: windowText }))}">
        <rect x="0" y="0" width="${model.width}" height="${model.height}" rx="20" class="oq-overview-trend-chart-bg"></rect>
        ${model.gridXs.map((x) => `<line x1="${x.toFixed(1)}" y1="${model.top}" x2="${x.toFixed(1)}" y2="${model.height - model.bottom}" class="oq-overview-trend-grid oq-overview-trend-grid--vertical"></line>`).join("")}
        ${model.gridYs.map((y) => `<line x1="${model.left}" y1="${y.toFixed(1)}" x2="${model.width - model.right}" y2="${y.toFixed(1)}" class="oq-overview-trend-grid oq-overview-trend-grid--horizontal"></line>`).join("")}
        ${seriesPaths}
        ${model.yAxisLabels.map((label) => `
          <text
            x="${label.x}"
            y="${label.y.toFixed(1)}"
            class="oq-overview-trend-axis-label oq-overview-trend-axis-label--y"
            text-anchor="end"
            dominant-baseline="middle"
          >${escapeHtml(label.text)}</text>
        `).join("")}
        <g class="oq-overview-trend-hover-layer" data-oq-trend-hover-layer hidden>
          <line x1="${model.left}" y1="${model.top}" x2="${model.left}" y2="${model.height - model.bottom}" class="oq-overview-trend-hover-line"></line>
          ${series.map((item) => `
            <circle
              r="4.5"
              class="oq-overview-trend-hover-dot oq-overview-trend-hover-dot--${escapeHtml(item.tone)}"
              data-oq-trend-hover-dot="${escapeHtml(item.id || item.sampleKey || item.label)}"
            ></circle>
          `).join("")}
        </g>
        <line x1="${model.left}" y1="${model.height - model.bottom}" x2="${model.width - model.right}" y2="${model.height - model.bottom}" class="oq-overview-trend-axis"></line>
        <text x="${model.left}" y="${model.height - 12}" class="oq-overview-trend-axis-label" text-anchor="start">${escapeHtml(startLabel)}</text>
        <text x="${model.left + (model.plotWidth / 2)}" y="${model.height - 12}" class="oq-overview-trend-axis-label" text-anchor="middle">${escapeHtml(midpointLabel)}</text>
        <text x="${model.width - model.right}" y="${model.height - 12}" class="oq-overview-trend-axis-label" text-anchor="end">${escapeHtml(endLabel)}</text>
      </svg>
    `;
  }

  export function renderOverviewTrendCard(card) {
    const latest = card.samples[card.samples.length - 1] || null;
    const visibleSeries = getVisibleOverviewTrendSeries(card);
    return `
      <article class="oq-overview-trendcard oq-overview-trendcard--${escapeHtml(card.tone)}" data-oq-trend-card="${escapeHtml(card.id)}" data-render-signature="${escapeHtml(getOverviewTrendCardSignature(card))}">
        <div class="oq-overview-trendcard-head">
          <div class="oq-overview-trendcard-copy">
            <h4>${escapeHtml(card.title)}</h4>
            <p>${escapeHtml(card.copy)}</p>
          </div>
          <div class="oq-overview-trendcard-meta">
            <div class="oq-overview-trendcard-latest">
              ${card.series.map((series) => renderOverviewTrendLatestPill({ ...series, cardId: card.id }, latest)).join("")}
            </div>
          </div>
        </div>
        ${renderOverviewTrendChart(card.samples, visibleSeries, card.mock, card.windowHours)}
        <div class="oq-overview-trend-hover" data-oq-trend-hover hidden>
          <div class="oq-overview-trend-hover-head">
            <span class="oq-overview-trend-hover-kicker">${escapeHtml(t("overview.hoverMeasurement"))}</span>
            <strong data-oq-trend-hover-time>—</strong>
            <span class="oq-overview-trend-hover-note" data-oq-trend-hover-note></span>
          </div>
          <div class="oq-overview-trend-hover-values" data-oq-trend-hover-values></div>
        </div>
      </article>
    `;
  }

  export function renderOverviewTrendsPanel() {
    const cards = getOverviewTrendCardsModel();
    return `
      <section class="oq-overview-trends" aria-label="${escapeHtml(t("navigation.diagnosis"))}" data-render-signature="${escapeHtml(getOverviewTrendRenderSignature())}">
        <div class="oq-overview-trends-grid">
          ${cards.map(renderOverviewTrendCard).join("")}
        </div>
      </section>
    `;
  }

  export function renderOverviewTrendsDisabledNotice() {
    return `
      <div class="oq-overview-trends-disabled">
        <p>${escapeHtml(t("overview.trendsDisabledTitle"))}</p>
        <strong>${escapeHtml(t("overview.trendsDisabledStrong"))}</strong>
        <span>${escapeHtml(t("overview.trendsDisabledCopy", { settings: t("navigation.settings"), system: t("settingsGroups.system") }))}</span>
        <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="select-view" data-view-id="settings">
          ${escapeHtml(t("overview.trendsToSettings"))}
        </button>
      </div>
    `;
  }

  export function renderTrendWindowSwitcher() {
    const windowHours = getOverviewTrendWindowHours();
    const flashHistoryEnabled = isTrendHistoryFlashEnabled();
    return `
      <div class="oq-overview-trends-windowbar oq-overview-controlpanel-segmented" role="group" aria-label="${escapeHtml(t("overview.trendWindowLabel"))}">
        ${TREND_WINDOW_HOURS_OPTIONS.map((hours) => `
          ${(() => {
            const requiresFlashHistory = hours > 168;
            const disabled = requiresFlashHistory && !flashHistoryEnabled;
            const requiredDays = hours / 24;
            const title = disabled ? t("overview.trendFlashRequired", { days: formatNumber(requiredDays, { maximumFractionDigits: 0 }) }) : "";
            return `
          <button
            class="oq-overview-controlpanel-segment${windowHours === hours ? " is-selected" : ""}${disabled ? " is-disabled" : ""}"
            type="button"
            data-oq-action="select-trend-window"
            data-trend-hours="${hours}"
            aria-pressed="${windowHours === hours ? "true" : "false"}"
            aria-disabled="${disabled ? "true" : "false"}"
            ${disabled ? "disabled" : ""}
            ${title ? `title="${escapeHtml(title)}"` : ""}
          >${escapeHtml(formatOverviewTrendWindowLabel(hours))}</button>
        `;
          })()}
        `).join("")}
      </div>
    `;
  }

  export function renderTrendsInfoToggle() {
    const infoId = "overview-trends-history";
    const open = state.settingsInfoOpen === infoId;
    const copy = t("overview.trendsInfoCopy");
    return `
      <div class="oq-settings-info oq-overview-trends-info${open ? " is-open" : ""}" data-oq-settings-info="${escapeHtml(infoId)}">
        <button
          class="oq-settings-info-button"
          type="button"
          data-oq-action="toggle-settings-info"
          data-info-id="${escapeHtml(infoId)}"
          aria-label="${escapeHtml(t("overview.trendsInfoLabel"))}"
          aria-expanded="${open ? "true" : "false"}"
        >i</button>
        <div class="oq-settings-info-popover" ${open ? "" : "hidden"}>
          <p>${escapeHtml(copy)}</p>
        </div>
      </div>
    `;
  }

  export function renderDiagnosisView() {
    const trendHistoryEnabled = isTrendHistoryEnabled();
    const trendSamples = getOverviewTrendSamples();
    const hasTrendSamples = trendSamples.length > 0;
    return `
      <section class="oq-helper-panel oq-helper-panel--flush">
        <div class="oq-overview-board oq-overview-board--${escapeHtml(state.overviewTheme)}">
          <div class="oq-overview-head oq-overview-trends-head">
            <div>
              <h2 class="oq-helper-section-title">${escapeHtml(t("overview.diagnosisTitle"))}</h2>
              <p class="oq-helper-section-copy">${escapeHtml(t("overview.diagnosisCopy"))}</p>
            </div>
            <div class="oq-overview-trends-meta">
              ${trendHistoryEnabled ? `
                <div class="oq-overview-trends-window">
                  <span>${escapeHtml(t("overview.trendsWindow"))}</span>
                  ${renderTrendsInfoToggle()}
                  ${renderTrendWindowSwitcher()}
                </div>
              ` : ""}
            </div>
          </div>
          ${trendHistoryEnabled && hasTrendSamples ? renderOverviewTrendsPanel() : renderOverviewTrendsDisabledNotice()}
        </div>
      </section>
    `;
  }

  export function patchDiagnosisDom() {
    if (!state.root || state.appView !== "diagnosis") {
      return false;
    }

    const board = state.root.querySelector(".oq-overview-board");
    if (!board) {
      return false;
    }

    const trends = board.querySelector(".oq-overview-trends");
    if (!trends) {
      return false;
    }

    replaceOuterHtmlIfSignatureChanged(
      trends,
      getOverviewTrendRenderSignature(),
      () => renderOverviewTrendsPanel(),
    );
    patchOverviewTrendCurrentValues(board);
    syncOverviewTrendInteractions(board);
    return true;
  }

  export function getOverviewTrendHoverNodes(card) {
    if (!card) {
      return null;
    }

    const cached = card.__oqTrendHoverNodes;
    if (cached && cached.chart && cached.hoverLayer && cached.hoverPanel) {
      return cached;
    }

    const hoverLayer = card.querySelector("[data-oq-trend-hover-layer]");
    const nodes = {
      chart: card.querySelector(".oq-overview-trend-chart"),
      hoverLayer,
      hoverPanel: card.querySelector("[data-oq-trend-hover]"),
      hoverTime: card.querySelector("[data-oq-trend-hover-time]"),
      hoverNote: card.querySelector("[data-oq-trend-hover-note]"),
      hoverValues: card.querySelector("[data-oq-trend-hover-values]"),
      hoverLine: hoverLayer ? hoverLayer.querySelector(".oq-overview-trend-hover-line") : null,
      hoverDots: {},
    };

    if (hoverLayer) {
      hoverLayer.querySelectorAll("[data-oq-trend-hover-dot]").forEach((dot) => {
        nodes.hoverDots[dot.getAttribute("data-oq-trend-hover-dot")] = dot;
      });
    }

    card.__oqTrendHoverNodes = nodes;
    return nodes;
  }

  export function updateOverviewTrendHoverCard(card, model, pointIndex, nodes = getOverviewTrendHoverNodes(card)) {
    if (!card || !model || !Array.isArray(model.points) || model.points.length === 0) {
      return;
    }

    const index = Math.max(0, Math.min(model.points.length - 1, pointIndex));
    const point = model.points[index];
    if (!point) {
      return;
    }

    if (!nodes || !nodes.chart || !nodes.hoverLayer || !nodes.hoverPanel || !nodes.hoverTime || !nodes.hoverNote || !nodes.hoverValues) {
      return;
    }

    const indexText = String(index);
    if (!nodes.hoverPanel.hidden && card.dataset.oqTrendHoverIndex === indexText) {
      return;
    }

    const timeLabel = formatOverviewTrendPointTime(point.sample.t, model.endTime);
    nodes.hoverPanel.hidden = false;
    nodes.hoverLayer.removeAttribute("hidden");
    nodes.hoverTime.textContent = timeLabel.value;
    nodes.hoverNote.textContent = timeLabel.note;

    if (nodes.hoverLine) {
      nodes.hoverLine.setAttribute("x1", point.x.toFixed(1));
      nodes.hoverLine.setAttribute("x2", point.x.toFixed(1));
    }

    const rows = [];
    model.series.forEach((series) => {
      const value = getOverviewTrendSeriesValue(series, point.sample);
      const seriesId = series.id || series.sampleKey || series.label;
      const dot = nodes.hoverDots[seriesId];
      if (!Number.isFinite(value)) {
        if (dot) {
          dot.setAttribute("display", "none");
        }
        return;
      }
      const trackValue = point.values.find((item) => item.seriesId === seriesId);
      if (dot && trackValue) {
        dot.removeAttribute("display");
        dot.setAttribute("cx", trackValue.x.toFixed(1));
        dot.setAttribute("cy", trackValue.y.toFixed(1));
      }
      rows.push(`
        <div class="oq-overview-trend-hover-row oq-overview-trend-hover-row--${escapeHtml(series.tone)}">
          <span>${escapeHtml(series.label)}</span>
          <strong>${escapeHtml(formatNumericState(value, series.decimals, series.unit))}</strong>
        </div>
      `);
    });

    nodes.hoverValues.innerHTML = rows.join("");
    card.dataset.oqTrendHoverIndex = indexText;
  }

  export function clearOverviewTrendHoverCard(card) {
    if (!card) {
      return;
    }
    const nodes = getOverviewTrendHoverNodes(card);
    if (nodes?.hoverPanel) {
      nodes.hoverPanel.hidden = true;
    }
    if (nodes?.hoverLayer) {
      nodes.hoverLayer.setAttribute("hidden", "");
    }
    delete card.dataset.oqTrendHoverIndex;
  }

  export function syncOverviewTrendInteractions(root = state.root) {
    if (!root) {
      return;
    }

    const cards = root.querySelectorAll("[data-oq-trend-card]");
    cards.forEach((card) => {
      const signature = card.dataset.renderSignature || "";
      if (card.__oqTrendBoundSignature === signature) {
        return;
      }
      if (typeof card.__oqTrendCleanup === "function") {
        card.__oqTrendCleanup();
      }
      card.__oqTrendHoverNodes = null;
      card.__oqTrendBoundSignature = signature;

      const chart = card.querySelector(".oq-overview-trend-chart");
      if (!chart) {
        return;
      }

      const cardModel = getOverviewTrendCardById(card.dataset.oqTrendCard);
      if (!cardModel) {
        return;
      }
      const model = getOverviewTrendChartModel(cardModel.samples, getVisibleOverviewTrendSeries(cardModel),
                                               { mockData: cardModel.mock, windowHours: cardModel.windowHours });

      card.__oqTrendModel = model;
      const nodes = getOverviewTrendHoverNodes(card);
      let hoverFrame = 0;
      let latestEvent = null;

      const applyMove = () => {
        const event = latestEvent;
        latestEvent = null;
        hoverFrame = 0;
        const rect = chart.getBoundingClientRect();
        if (!rect.width || !rect.height) {
          return;
        }
        const clientX = Number(event?.clientX);
        if (!Number.isFinite(clientX)) {
          updateOverviewTrendHoverCard(card, model, model.points.length - 1, nodes);
          return;
        }
        const localX = Math.min(rect.width, Math.max(0, clientX - rect.left));
        const svgX = (localX / rect.width) * model.width;
        const pointIndex = getNearestOverviewTrendPointIndex(model, svgX);
        updateOverviewTrendHoverCard(card, model, pointIndex, nodes);
      };

      const handleMove = (event) => {
        latestEvent = event;
        if (!hoverFrame) {
          hoverFrame = window.requestAnimationFrame(applyMove);
        }
      };

      const handleLeave = () => {
        if (hoverFrame) {
          window.cancelAnimationFrame(hoverFrame);
          hoverFrame = 0;
        }
        latestEvent = null;
        clearOverviewTrendHoverCard(card);
      };

      chart.addEventListener("pointermove", handleMove);
      chart.addEventListener("pointerenter", handleMove);
      chart.addEventListener("pointerleave", handleLeave);
      chart.addEventListener("focus", handleMove);
      chart.addEventListener("blur", handleLeave);
      chart.addEventListener("touchstart", handleMove, { passive: true });
      card.__oqTrendCleanup = () => {
        if (hoverFrame) {
          window.cancelAnimationFrame(hoverFrame);
          hoverFrame = 0;
        }
        latestEvent = null;
        chart.removeEventListener("pointermove", handleMove);
        chart.removeEventListener("pointerenter", handleMove);
        chart.removeEventListener("pointerleave", handleLeave);
        chart.removeEventListener("focus", handleMove);
        chart.removeEventListener("blur", handleLeave);
        chart.removeEventListener("touchstart", handleMove);
      };
    });
  }

  setViewPatchControls({ patchDiagnosisDom });
