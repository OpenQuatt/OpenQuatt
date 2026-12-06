import { renderTariffChartContainer, renderTariffPrices } from "./electricity-tariff-chart.js";
import { hasEntity } from "../core/app-shared.js";
import { escapeHtml } from "../core/html.js";
import { t } from "../i18n/index.js";
import { renderSettingsNumberField, renderSettingsSection, renderSettingsSwitchField } from "./controls.js";

export function renderSettingsTariffsSection() {
  if (!hasEntity("electricityFixedTariff")) return "";
  const form = [
    renderSettingsSwitchField("fixedElectricityEnabled", t("costs.enableElectricity"), ""),
    renderSettingsNumberField("electricityFixedTariff", t("costs.electricity"), ""),
    renderSettingsSwitchField("fixedGasEnabled", t("costs.enableGas"), ""),
    renderSettingsNumberField("gasFixedTariff", t("costs.gas"), ""),
  ].join("");
  const dynamic = hasEntity("dynamicElectricityEnabled") ? [
    renderSettingsSwitchField("dynamicElectricityEnabled", t("costs.enableDynamicElectricity"), ""),
    renderSettingsNumberField("electricityPurchaseFee", t("costs.electricityFee"), ""),
    renderSettingsSwitchField("dynamicGasEnabled", t("costs.enableDynamicGas"), ""),
    renderSettingsNumberField("gasPurchaseFee", t("costs.gasFee"), ""),
  ].join("") : "";
  const prices = dynamic ? renderTariffPrices() : null;
  const results = `<button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="select-view" data-view-id="results">${escapeHtml(t("costs.results"))}</button>`;
  const fixedSection = renderSettingsSection(t("costs.title"), t("costs.fixed"), t("costs.intro"),
    `<div class="oq-settings-grid">${form}</div>${dynamic ? "" : results}`);
  return fixedSection + (dynamic ? renderSettingsSection(t("costs.title"), t("costs.dynamic"), t("costs.dynamicIntro"),
    `<div class="oq-settings-grid">${dynamic}</div>
      <div class="oq-tariff-products">
        <dl class="oq-tariff-price" data-oq-tariff-price="electricity">${prices.electricity}</dl>
        <dl class="oq-tariff-price" data-oq-tariff-price="gas">${prices.gas}</dl>
      </div>
      ${renderTariffChartContainer()}${results}`) : "");
}
