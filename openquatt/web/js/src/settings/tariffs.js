import { hasEntity, isEntityActive } from "../core/app-shared.js";
import { STRATEGY_OPTION_POWER_HOUSE } from "../core/config.js";
import { getEntityValue, parseLooseNumber } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { renderTariffBackfill } from "../features/energy-history-backfill.js";
import { formatNumber, t } from "../i18n/index.js";
import { renderSettingsFieldCard, renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField, renderSettingsSwitchField } from "./controls.js";
import { renderTariffChartContainer } from "./electricity-tariff-chart.js";

const heatSourceAdviceLabels = {
  disabled: "heatSourceAdvice.states.disabled",
  no_boiler: "heatSourceAdvice.states.no_boiler",
  power_house_required: "heatSourceAdvice.states.power_house_required",
  waiting_prediction: "heatSourceAdvice.states.waiting_prediction",
  waiting_tariff: "heatSourceAdvice.states.waiting_tariff",
  idle: "heatSourceAdvice.states.idle",
  configure_tariffs: "heatSourceAdvice.states.configure_tariffs",
  checking: "heatSourceAdvice.states.checking",
  heat_pump: "heatSourceAdvice.states.heat_pump",
  boiler: "heatSourceAdvice.states.boiler",
};

function heatSourceAdviceLabel() {
  const advice = getEntityValue("heatSourceAdvice");
  return t(Object.hasOwn(heatSourceAdviceLabels, advice)
    ? heatSourceAdviceLabels[advice] : "common.unknown");
}

function dynamicElectricityPrice() {
  const price = parseLooseNumber(getEntityValue("heatSourceDynamicElectricity"));
  return Number.isFinite(price) ? `${formatNumber(price, { maximumFractionDigits: 3 })} €/kWh` : "—";
}

export function patchHeatSourceAdvice(root) {
  const status = root.querySelector("[data-oq-heat-source-advice]");
  const label = heatSourceAdviceLabel();
  if (status && status.textContent !== label) status.textContent = label;
  const price = root.querySelector("[data-oq-dynamic-electricity-price]");
  if (price) {
    const current = dynamicElectricityPrice();
    if (price.textContent !== current) price.textContent = current;
  }
}

function getTariffSettingsModel() {
  const available = hasEntity("heatSourceAdviceEnabled");
  const dynamic = getEntityValue("heatSourceElectricitySource") === "Dynamic NL";
  const powerHouse = getEntityValue("strategy") === STRATEGY_OPTION_POWER_HOUSE;
  const automatic = powerHouse && hasEntity("heatSourceOptimizationEnabled") && isEntityActive("auxHeatSourcePresent");
  return { available, dynamic, powerHouse, automatic };
}

function tariffSettingsSignature(model) {
  return Object.values(model).map(Number).join("");
}

export function tariffSettingsMatch(root) {
  return root.querySelector("[data-oq-tariffs]")?.dataset.oqTariffs === tariffSettingsSignature(getTariffSettingsModel());
}

export function renderSettingsTariffSection() {
  const model = getTariffSettingsModel();
  const { available, dynamic, powerHouse, automatic } = model;
  return renderSettingsSection("", t("settingsGroups.tariffs"),
    available ? t("heatSourceAdvice.states.power_house_required") : t("heatSourceAdvice.chartUnsupported"), `
      <div class="oq-settings-grid" data-oq-tariffs="${tariffSettingsSignature(model)}">${available ? `
        ${renderSettingsSwitchField("heatSourceAdviceEnabled", t("heatSourceAdvice.enable"), t("heatSourceAdvice.enableCopy"))}
        ${renderSettingsSelectField("heatSourceElectricitySource", t("heatSourceAdvice.electricitySource"), t("heatSourceAdvice.electricitySourceCopy"))}
        ${dynamic
          ? renderSettingsNumberField("heatSourceElectricityExtras", t("heatSourceAdvice.electricityExtras"), t("heatSourceAdvice.electricityExtrasCopy"))
          : renderSettingsNumberField("heatSourceElectricityTariff", t("heatSourceAdvice.electricity"), t("heatSourceAdvice.tariffCopy"))}
        ${renderSettingsNumberField("heatSourceGasTariff", t("heatSourceAdvice.gas"), t("heatSourceAdvice.tariffCopy"))}
        ${dynamic ? renderSettingsFieldCard("heatSourceDynamicElectricity", t("heatSourceAdvice.currentElectricity"), t("heatSourceAdvice.marketSource"),
          `<div class="oq-settings-static-value" data-oq-dynamic-electricity-price>${escapeHtml(dynamicElectricityPrice())}</div>`) : ""}
        ${powerHouse ? `
          ${renderSettingsFieldCard("heatSourceAdvice", t("heatSourceAdvice.title"), "",
            `<div class="oq-settings-static-value" data-oq-heat-source-advice>${escapeHtml(heatSourceAdviceLabel())}</div>`)}
          ${automatic ? renderSettingsSwitchField("heatSourceOptimizationEnabled", t("heatSourceAdvice.optimize"), t("heatSourceAdvice.optimizeCopy")) : ""}
          ${renderSettingsNumberField("heatSourceConfirmationTime", t("heatSourceAdvice.confirmationTime"), t("heatSourceAdvice.confirmationTimeCopy"))}
          ${renderSettingsNumberField("heatSourceMinimumTime", t("heatSourceAdvice.minimumTime"), t("heatSourceAdvice.minimumTimeCopy"))}
        ` : ""}
      ` : ""}</div>
      ${available && dynamic ? renderTariffChartContainer() : ""}
      ${available ? renderTariffBackfill() : ""}
    `);
}
