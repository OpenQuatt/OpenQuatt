import { isEntityActive } from "../core/app-shared.js";
import { STRATEGY_OPTION_POWER_HOUSE } from "../core/config.js";
import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { t } from "../i18n/index.js";
import { renderSettingsNumberField, renderSettingsSwitchField } from "./controls.js";

const adviceLabels = {
  disabled: "heatSourceAdvice.states.disabled",
  no_boiler: "heatSourceAdvice.states.no_boiler",
  gas_boiler_required: "heatSourceAdvice.states.gas_boiler_required",
  power_house_required: "heatSourceAdvice.states.power_house_required",
  waiting_prediction: "heatSourceAdvice.states.waiting_prediction",
  idle: "heatSourceAdvice.states.idle",
  configure_gas: "heatSourceAdvice.states.configure_gas",
  waiting_gas_tariff: "heatSourceAdvice.states.waiting_gas_tariff",
  invalid_gas_tariff: "heatSourceAdvice.states.invalid_gas_tariff",
  waiting_tariff: "heatSourceAdvice.states.waiting_tariff",
  heat_pump: "heatSourceAdvice.states.heat_pump",
  boiler: "heatSourceAdvice.states.boiler",
  equal: "heatSourceAdvice.states.equal",
  estimated_heat_pump: "heatSourceAdvice.states.estimated_heat_pump",
  estimated_boiler: "heatSourceAdvice.states.estimated_boiler",
  estimated_equal: "heatSourceAdvice.states.estimated_equal",
  advice_heat_pump: "heatSourceAdvice.states.advice_heat_pump",
  advice_boiler: "heatSourceAdvice.states.advice_boiler",
  advice_equal: "heatSourceAdvice.states.advice_equal",
};

export function heatSourceCostSettingsMode() {
  if (getEntityValue("strategy") !== STRATEGY_OPTION_POWER_HOUSE
    || !isEntityActive("auxHeatSourcePresent") || getEntityValue("boilerHistoryFuel") !== "Gas"
    || !hasEntity("heatSourceOptimizationEnabled")) return "hidden";
  return getEntityValue("boilerConnection") === "OpenTherm" ? "automatic" : "advice";
}

function adviceLabel() {
  if (!isEntityActive("electricityTariffsEnabled")) return t("heatSourceAdvice.states.disabled");
  const advice = getEntityValue("heatSourceAdvice");
  return t(Object.hasOwn(adviceLabels, advice) ? adviceLabels[advice] : "common.unknown");
}

export function patchHeatSourceCostAdvice(root) {
  const status = root.querySelector("[data-oq-power-house-tariff-status]");
  if (!status) return;
  const label = adviceLabel();
  if (status.textContent !== label) status.textContent = label;
}

export function renderHeatSourceCostAdvice() {
  if (!hasEntity("heatSourceAdvice")) return "";
  const note = heatSourceCostSettingsMode() === "advice" ? `<p>${escapeHtml(t("heatSourceAdvice.openThermOnly"))}</p>` : "";
  return `<p data-oq-power-house-tariff-status role="status">${escapeHtml(adviceLabel())}</p>${note}`;
}

export function renderHeatSourceCostSettings() {
  if (heatSourceCostSettingsMode() !== "automatic") return "";
  return `<div class="oq-settings-grid">
    ${renderSettingsSwitchField("heatSourceOptimizationEnabled", t("heatSourceAdvice.optimize"), t("heatSourceAdvice.optimizeCopy"))}
    ${renderSettingsNumberField("heatSourceConfirmationTime", t("heatSourceAdvice.confirmationTime"), t("heatSourceAdvice.confirmationTimeCopy"))}
    ${renderSettingsNumberField("heatSourceMinimumTime", t("heatSourceAdvice.minimumTime"), t("heatSourceAdvice.minimumTimeCopy"))}
  </div>`;
}
