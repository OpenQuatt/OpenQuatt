import { CHILL_SHARING_KEYS, CHILL_SLOT_CONFIGS, CHILL_STRUCTURE_KEYS, COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY, COOLING_SCHEDULE_SOURCE_KEY, SETTINGS_KEYS } from "./config.js";
import { chillTelemetryTakesStartupSound } from "./chill-features.js";
import { getApiSecurityStatusSignature } from "../features/security-actions.js";
import { state } from "./state.js";
import { LEARNING_STORAGE_KEYS } from "./storage-history-keys.js";

export function getEntitySignatureFragment(key) {
  const entity = state.entities[key];
  if (!entity) {
    if (state.optionalMissingEntities?.[key]) {
      return `${key}:__optional_missing__`;
    }
    return `${key}:__missing__`;
  }

  const value = entity.state ?? entity.value ?? "";
  const options = Array.isArray(entity.option)
    ? entity.option.join(",")
    : Array.isArray(entity.options)
      ? entity.options.join(",")
      : "";
  const meta = [
    entity.min_value ?? "",
    entity.max_value ?? "",
    entity.step ?? "",
    entity.uom ?? "",
  ].join(",");
  return `${key}:${value}::${options}::${meta}`;
}

export function getRenderSignature(value) {
  try {
    return JSON.stringify(value);
  } catch (error) {
    return String(value ?? "");
  }
}

export function getSettingsRenderSignature() {
  return [
    state.appView,
    state.settingsGroup,
    state.busyAction,
    state.loadingEntities ? "loading" : "ready",
    state.incidentMonitoringSignature,
    state.incidentMonitoringError,
    getRenderSignature(state.incidentAction),
    getApiSecurityStatusSignature(),
    getEntitySignatureFragment("setupComplete"),
    ...SETTINGS_KEYS.map((key) => getEntitySignatureFragment(key)),
    state.settingsGroup === "integrations" ? getEntitySignatureFragment("pt1000IgnoreFaults") : "",
    state.settingsGroup === "installation" ? getEntitySignatureFragment("heatingSourceChoice") : "",
    ...(state.settingsGroup === "system" ? LEARNING_STORAGE_KEYS.map(getEntitySignatureFragment) : []),
    // Chill structure keys drive the slot reveal and the add affordance.
    ...CHILL_STRUCTURE_KEYS.map((key) => getEntitySignatureFragment(key)),
    ...(state.settingsGroup === "sharing" ? CHILL_SHARING_KEYS.map(getEntitySignatureFragment) : []),
    // Only whether a controller takes a startup sound (it shows that field), not the live telemetry.
    ...CHILL_SLOT_CONFIGS.map((panel) => {
      const entity = state.entities[panel.keys.telemetry];
      return chillTelemetryTakesStartupSound(entity?.state ?? entity?.value) ? "sound:1" : "sound:0";
    }),
  ].join("|");
}

export function getOverviewControlsRenderSignature() {
  return [
    state.appView,
    state.busyAction,
    getEntitySignatureFragment("openquattEnabled"),
    getEntitySignatureFragment("openquattResumeAt"),
    getEntitySignatureFragment("manualCoolingEnable"),
    getEntitySignatureFragment(COOLING_SCHEDULE_SOURCE_KEY),
    getEntitySignatureFragment("coolingEnableSelected"),
    getEntitySignatureFragment(COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY),
    getEntitySignatureFragment("silentModeOverride"),
    getEntitySignatureFragment("controlModeLabel"),
    getEntitySignatureFragment("coolingPermitted"),
    getEntitySignatureFragment("coolingRequestActive"),
    getEntitySignatureFragment("coolingBlockReason"),
    getEntitySignatureFragment("coolingStartBlockReason"),
    getEntitySignatureFragment("coolingStartBlockRemaining"),
    getEntitySignatureFragment("hp1Compressor"),
    getEntitySignatureFragment("hp2Compressor"),
    getEntitySignatureFragment("flowMode"),
    getEntitySignatureFragment("silentActive"),
  ].join("|");
}
