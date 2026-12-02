import { t } from "../i18n/index.js";

export const CONTROL_MODE_OVERRIDE_MODES = ["Force CM0", "Force CM1", "Force CM98"];

const durationOptions = [
  [" (10 min)", "settingsService.overrideDuration10"],
  ["", "settingsService.overrideDuration30"],
  [" (2 h)", "settingsService.overrideDuration120"],
  [" (until Auto)", "settingsService.overrideDurationManual"],
];

export function getControlModeOverrideMode(value) {
  const mode = String(value || "").split(" (", 1)[0];
  return CONTROL_MODE_OVERRIDE_MODES.includes(mode) ? mode : "";
}

export function getControlModeOverrideChoices(mode, entity) {
  if (!CONTROL_MODE_OVERRIDE_MODES.includes(mode)) return [];
  const options = entity?.option ?? entity?.options;
  if (!Array.isArray(options)) return [];
  return durationOptions
    .map(([suffix, label]) => ({ value: mode + suffix, label: t(label) }))
    .filter(({ value }) => options.includes(value));
}

export function getControlModeOverrideLabel(value) {
  switch (getControlModeOverrideMode(value)) {
    case "Force CM0": return t("settingsService.overrideCm0");
    case "Force CM1": return t("settingsService.overrideCm1");
    case "Force CM98": return t("settingsService.overrideCm98");
    default: return value || t("common.unknown");
  }
}

export function getControlModeOverrideSummary(value) {
  const mode = getControlModeOverrideMode(value);
  const duration = mode && durationOptions.find(([suffix]) => value === mode + suffix);
  return duration
    ? t("settingsService.overrideSummary", { mode: getControlModeOverrideLabel(mode), duration: t(duration[1]) })
    : value;
}
