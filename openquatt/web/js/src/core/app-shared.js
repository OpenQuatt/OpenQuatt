import { APP_NAV_ITEMS, APP_VIEWS, CHILL_MASTER_KEY, CHILL_SLOT_CONFIGS, HP_PANEL_CONFIGS, renderOqIcon } from "./config.js";
import { isCurveMode } from "./domain-helpers.js";
import { getInstallationTopology } from "../features/device-context.js";
import { formatValue, getEntityValue, hasEntity } from "./entity-store.js";
import { formatNumericState } from "./formatting.js";
import { escapeHtml } from "./html.js";
import { t } from "../i18n/index.js";
import { state } from "./state.js";

export { hasEntity } from "./entity-store.js";

  export function renderAppSummary() {
    const parts = [];
    parts.push(isCurveMode() ? t("overview.strategyCurve") : "Power House");
    const profile = String(getEntityValue(isCurveMode() ? "curveControlProfile" : "phResponseProfile") || "").trim();
    if (profile) {
      parts.push(t("summary.profile", { profile }));
    }
    const flowMode = String(getEntityValue("flowControlMode") || "").trim();
    if (flowMode && flowMode !== "Delta T") {
      parts.push(flowMode === "Manual PWM" ? t("summary.flowManual", { manual: t("summary.manualPwm") }) : t("summary.flowSetpoint", { value: "setpoint" }));
    }
    if (flowMode === "Manual PWM" && hasEntity("manualIpwm")) {
      parts.push(`iPWM ${formatValue("manualIpwm")}`);
    } else if (flowMode === "Delta T" && hasEntity("flowDeltaTTarget")) {
      parts.push(t("summary.flowDeltaT", { value: formatValue("flowDeltaTTarget") }));
    } else if (hasEntity("flowSetpoint")) {
      parts.push(t("summary.flowSetpoint", { value: formatValue("flowSetpoint") }));
    }

    if (hasEntity("dayMaxHz")) {
      parts.push(t("summary.day", { value: formatValue("dayMaxHz") }));
    }
    if (hasEntity("silentMaxHz")) {
      parts.push(t("summary.silent", { value: formatValue("silentMaxHz") }));
    }
    if (hasEntity("maxWater")) {
      parts.push(t("summary.maxWater", { value: formatValue("maxWater") }));
    }

    return parts.filter(Boolean).join(", ") || t("summary.settingsAvailable");
  }

  export function getEntityStateText(key, fallback = "—") {
    const entity = state.entities[key];
    if (!entity) {
      return fallback;
    }
    if (typeof entity.state === "string" && entity.state.trim() !== "") {
      return entity.state;
    }
    const value = entity.value ?? entity.state;
    if (value === undefined || value === null || value === "") {
      return fallback;
    }
    if (typeof value === "boolean") {
      return value ? t("common.on") : t("common.off");
    }
    if (typeof value === "number" && !Number.isNaN(value)) {
      return entity.uom ? `${value} ${entity.uom}` : String(value);
    }
    return String(value);
  }

  export function getEntityNumericValue(key) {
    const value = Number(getEntityValue(key));
    return Number.isNaN(value) ? NaN : value;
  }

  export function isEfficiencyKey(key) {
    const normalized = String(key || "").toLowerCase();
    return normalized.includes("cop") || normalized.includes("eer");
  }

  function getInstalledHeatPumpPanels(topology) {
    return HP_PANEL_CONFIGS.slice(0, topology === "duo" ? 2 : 1);
  }

  export function isHeatPumpDefrosting(keys) {
    if (getBinaryEntityState(keys.fourWay) !== true) return false;
    const mode = getEntityValue(keys.mode);
    return mode === "Heating" || mode === "Defrost" || (mode !== "Cooling" && getBinaryEntityState(keys.defrost) === true);
  }

  export function getTotalCopDefrostNote() {
    const defrosting = getInstalledHeatPumpPanels(getInstallationTopology())
      .filter(({ keys }) => isHeatPumpDefrosting(keys));
    if (defrosting.length === 2) return t("overview.topCopDefrostBoth");
    if (defrosting.length === 1) return t("overview.topCopDefrost", { pump: defrosting[0].title });
    return "";
  }

  export function getLiveHeatingCopValue(key) {
    if (/^CM1(?:\s|$)/.test(String(getEntityValue("controlModeLabel") || "").trim())) return Number.NaN;
    const total = key === "totalCop";
    const topology = total ? getInstallationTopology() : "";
    const panels = total
      ? getInstalledHeatPumpPanels(topology)
      : HP_PANEL_CONFIGS.filter((panel) => panel.keys.cop === key);
    if (!panels.length || (total && !topology)) return Number.NaN;
    let heating = false;
    let defrostReported = false;
    for (const { keys } of panels) {
      const mode = String(getEntityValue(keys.mode) || "");
      const rawFrequency = getEntityValue(keys.freq);
      const frequency = rawFrequency !== "" && rawFrequency != null ? getEntityNumericValue(keys.freq) : Number.NaN;
      const defrost = getBinaryEntityState(keys.defrost);
      if (!["Standby", "Cooling", "Heating", "Defrost"].includes(mode) || !Number.isFinite(frequency) || frequency < 0 || frequency > 120 || defrost === null) return Number.NaN;
      const transition = mode === "Defrost" || defrost;
      const valveReversed = getBinaryEntityState(keys.fourWay);
      if (valveReversed === true || (transition && valveReversed !== false)) return Number.NaN;
      defrostReported ||= transition;
      if (mode === "Heating" || mode === "Defrost") {
        heating ||= frequency > 0;
      }
    }
    if (!heating) return Number.NaN;
    if (hasEntity(key)) {
      // Firmware unavailability is authoritative; never reconstruct a COP that
      // its start/defrost/telemetry gates deliberately suppressed.
      const value = getEntityNumericValue(key);
      return Number.isFinite(value) && value > 0 ? value : Number.NaN;
    }
    if (!total || defrostReported) return Number.NaN;
    const output = getEntityNumericValue("totalHeat");
    const inputKey = hasEntity("heatingPowerInput") ? "heatingPowerInput" : "totalPower";
    const input = hasEntity(inputKey) ? getEntityNumericValue(inputKey) : Number.NaN;
    return Number.isFinite(output) && output > 0 && Number.isFinite(input) && input >= 10.0
      ? output / input
      : Number.NaN;
  }

  export function getDerivedEfficiencyValue(key) {
    const normalized = String(key || "");
    if (normalized === "totalEer") {
      const output = getEntityNumericValue("totalCoolingPower");
      const input = getEntityNumericValue("coolingPowerInput");
      const fallbackInput = Number.isNaN(input) ? getEntityNumericValue("totalPower") : input;
      return (!Number.isNaN(output) && !Number.isNaN(fallbackInput) && fallbackInput >= 5.0)
        ? output / fallbackInput
        : NaN;
    }
    if (normalized === "totalCop") {
      return getLiveHeatingCopValue(normalized);
    }
    return NaN;
  }

  export function getEntityDisplayUnit(key, fallbackUnit = "") {
    const entityUnit = String(state.entities[key]?.uom || "").trim();
    if (entityUnit) {
      return entityUnit;
    }

    const fallbackUnits = {
      totalPower: "W",
      heatingPowerInput: "W",
      coolingPowerInput: "W",
      totalHeat: "W",
      totalCoolingPower: "W",
      boilerHeatPower: "W",
      systemHeatPower: "W",
      hpCapacity: "W",
      hpDeficit: "W",
      flowSelected: "L/h",
      hp1Flow: "L/h",
      hp2Flow: "L/h",
      supplyTemp: "°C",
      curveSupplyTarget: "°C",
      coolingSupplyTarget: "°C",
      coolingEffectiveMinSupplyTemp: "°C",
      coolingDemandRaw: "W",
      hp1EvaporatorCoilTemp: "°C",
      hp1InnerCoilTemp: "°C",
      hp1OutsideTemp: "°C",
      hp1CondenserPressure: "bar",
      hp1DischargeTemp: "°C",
      hp1EvaporatorPressure: "bar",
      hp1ReturnTemp: "°C",
      hp1WaterIn: "°C",
      hp1WaterOut: "°C",
      hp2EvaporatorCoilTemp: "°C",
      hp2InnerCoilTemp: "°C",
      hp2OutsideTemp: "°C",
      hp2CondenserPressure: "bar",
      hp2DischargeTemp: "°C",
      hp2EvaporatorPressure: "bar",
      hp2ReturnTemp: "°C",
      hp2WaterIn: "°C",
      hp2WaterOut: "°C",
    };

    return fallbackUnits[key] || fallbackUnit;
  }

  export function formatOverviewStatValue(key) {
    if (key === "totalCop") {
      return formatNumericState(getLiveHeatingCopValue(key), 1);
    }
    const entity = state.entities[key];
    const derived = getDerivedEfficiencyValue(key);
    if (!entity) {
      return Number.isNaN(derived) ? "—" : formatNumericState(derived, 1, getEntityDisplayUnit(key));
    }
    const numeric = getEntityNumericValue(key);
    if (Number.isNaN(numeric)) {
      if (!Number.isNaN(derived)) {
        return formatNumericState(derived, 1, getEntityDisplayUnit(key));
      }
      return getEntityStateText(key);
    }
    const value = numeric > 0 || Number.isNaN(derived) ? numeric : derived;
    const decimals = isEfficiencyKey(key) ? 1 : 0;
    return formatNumericState(value, decimals, getEntityDisplayUnit(key));
  }

  // Strict binary state for controls that must distinguish unknown from inactive.
  export function getBinaryEntityState(key) {
    const entity = state.entities[key];
    if (!entity) {
      return null;
    }
    if (typeof entity.value === "boolean") {
      return entity.value;
    }
    const raw = String(entity.state ?? entity.value ?? "").trim().toLowerCase();
    if (raw === "on" || raw === "true" || raw === "1") {
      return true;
    }
    if (raw === "off" || raw === "false" || raw === "0") {
      return false;
    }
    return null;
  }

  export function isEntityActive(key) {
    const entity = state.entities[key];
    if (!entity) {
      return false;
    }
    if (typeof entity.value === "boolean") {
      return entity.value;
    }
    const raw = String(entity.state ?? entity.value ?? "").toLowerCase();
    return raw === "on" || raw === "true" || raw === "1";
  }

  export function isAuxHeatSourcePresent() {
    return hasEntity("auxHeatSourcePresent")
      ? isEntityActive("auxHeatSourcePresent")
      : isEntityActive("boilerCvAssistEnabled");
  }

  export function isTrendHistoryEnabled() {
    return !hasEntity("trendHistoryEnabled") || isEntityActive("trendHistoryEnabled");
  }

  // The Chill package is present once its master switch exists; the monitoring tab
  // only appears once at least one Chill is configured (fleet count >= 1).
  export function isChillSupported() {
    return hasEntity(CHILL_MASTER_KEY);
  }

  export function isChillConfigured() {
    if (!isChillSupported()) return false;
    if (getEntityNumericValue("chillFleetConfigured") >= 1) return true;
    // Right after pairing the firmware's count lags a moment; a paired, enabled slot counts too.
    return CHILL_SLOT_CONFIGS.some((panel) => isEntityActive(panel.keys.enabled) && String(getEntityValue(panel.keys.peerId) ?? "").trim() !== "");
  }

  // A Chill deep link stays valid until the first sync can tell; applyDerivedState
  // leaves the view once the data shows no configured Chill.
  export function isChillViewAllowed() {
    return isChillConfigured() || (state.loadingEntities && !isChillSupported());
  }

  export function getSetupCompleteState() {
    const entity = state.entities.setupComplete;
    if (!entity) {
      return null;
    }

    const raw = String(entity.state ?? entity.value ?? "").trim().toLowerCase();
    if (!raw || raw === "unknown" || raw === "unavailable") {
      return null;
    }
    if (raw === "on" || raw === "true" || raw === "1") {
      return true;
    }
    if (raw === "off" || raw === "false" || raw === "0") {
      return false;
    }
    return null;
  }

  // Diagnose only exists while trend history is on and Chill only once a unit is
  // configured; the open view always stays reachable.
  export function getNavItemViews(item) {
    return item.views.filter((id) => {
      if (id === "diagnosis" && !isTrendHistoryEnabled() && id !== state.appView) return false;
      if (id === "chill" && !isChillConfigured() && id !== state.appView) return false;
      return true;
    });
  }

  export function getAppNavItem(view = state.appView) {
    return APP_NAV_ITEMS.find((item) => item.views.includes(view)) || null;
  }

  export function renderAppNav() {
    return `
      <div class="oq-helper-app-nav">
        ${APP_NAV_ITEMS.map((item) => {
          const views = getNavItemViews(item);
          if (!views.length) return "";
          const active = item.views.includes(state.appView);
          // A group tab reopens the view used last within it.
          const remembered = state.appViewGroupLast?.[item.id];
          const target = active ? state.appView : views.includes(remembered) ? remembered : views[0];
          return `
          <button
            class="oq-helper-app-tab ${active ? "is-active" : ""}"
            type="button"
            data-oq-action="select-view"
            data-view-id="${escapeHtml(target)}"
          >
            ${renderOqIcon(item.icon, "oq-helper-app-tab-icon")}
            <span>${escapeHtml(t(item.labelKey))}</span>
            ${item.badge ? `<span class="oq-helper-app-tab-badge">${escapeHtml(item.badge)}</span>` : ""}
          </button>
        `;
        }).join("")}
      </div>
    `;
  }

  export function getAppViewLabel(view = state.appView) {
    const found = APP_VIEWS.find((item) => item.id === view);
    return found ? t(found.labelKey) : t("navigation.appName");
  }

  export function syncDocumentTitle() {
    if (typeof document === "undefined") {
      return;
    }
    if (state.nativeOpen) {
      document.title = "ESPHome fallback • OpenQuatt";
      return;
    }
    const viewLabel = getAppViewLabel();
    document.title = `${viewLabel} • OpenQuatt`;
  }

  export function syncDocumentTheme() {
    if (typeof document === "undefined") {
      return;
    }
    if (state.nativeOpen) {
      document.documentElement.classList.add("oq-surface-native");
      if (document.body) {
        document.body.classList.add("oq-surface-native");
      }
      document.documentElement.classList.remove("oq-page-dark", "oq-page-light");
      if (document.body) {
        document.body.classList.remove("oq-page-dark", "oq-page-light");
      }
      return;
    }

    document.documentElement.classList.remove("oq-surface-native");
    if (document.body) {
      document.body.classList.remove("oq-surface-native");
    }

    const isDark = state.overviewTheme === "dark";
    // Preserve active controls, native pickers and scroll during automatic theme changes.
    for (const shell of state.root?.querySelectorAll(".oq-helper-shell") || []) {
      shell.classList.toggle("oq-helper-shell--dark", isDark);
    }
    for (const board of state.root?.querySelectorAll(".oq-overview-board") || []) {
      board.classList.toggle("oq-overview-board--dark", isDark);
      board.classList.toggle("oq-overview-board--light", !isDark);
    }
    for (const backdrop of state.root?.querySelectorAll(".oq-helper-modal-backdrop") || []) {
      backdrop.classList.toggle("oq-helper-modal-backdrop--dark", isDark);
    }
    document.documentElement.classList.toggle("oq-page-dark", isDark);
    document.documentElement.classList.toggle("oq-page-light", !isDark);
    if (document.body) {
      document.body.classList.toggle("oq-page-dark", isDark);
      document.body.classList.toggle("oq-page-light", !isDark);
    }
  }
