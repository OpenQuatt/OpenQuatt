import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { getBinaryEntityState } from "../core/app-shared.js";
import { state } from "../core/state.js";
import { isTariffSelectionField } from "../core/tariff-source.js";
import { t } from "../i18n/index.js";

function getFieldBusy(key, action = "save") {
  return state.loadingEntities
    || (key === "pt1000IgnoreFaults" && Boolean(state.busyAction))
    || state.busyAction === `${action}-${key}`
    || (action === "save" && key === "strategy" && state.busyAction === "save-heatingEnableSource");
}

export function getSelectEntityOptions(entity = {}) {
  if (Array.isArray(entity.option)) return entity.option;
  if (Array.isArray(entity.options)) return entity.options;
  return [];
}

export function getSettingsSelectModel(key) {
  const value = String(getEntityValue(key) || "");
  const options = getSelectEntityOptions(state.entities[key] || {});
  const unknownOperation = key === "hpOperationMode" && !options.includes(value);
  return {
    available: hasEntity(key),
    value: unknownOperation ? "" : value,
    options: unknownOperation ? ["", ...options] : options,
    busy: getFieldBusy(key) || ((isTariffSelectionField(key) || key === "heatingSourceChoice") && Boolean(state.busyAction)) || (Boolean(state.savingFrequencyRange) && /^hp[12]ExcludeScope$/.test(key)),
  };
}

export function getSettingsChoiceModel(key, option, { model = getSettingsSelectModel(key), currentValue = model.value, busy = model.busy } = {}) {
  return {
    active: option === currentValue,
    busy,
  };
}

export function getSettingsSwitchModel(key, { enabled = key === "pt1000IgnoreFaults" ? getBinaryEntityState(key) === true : Boolean(getEntityValue(key)), busy = getFieldBusy(key, "switch"), title = key, onLabel = t("common.on"), offLabel = t("common.off") } = {}) {
  const label = enabled ? onLabel : offLabel;
  return {
    enabled,
    busy,
    label,
    nextState: enabled ? "off" : "on",
    ariaLabel: `${title}: ${label}`,
  };
}
