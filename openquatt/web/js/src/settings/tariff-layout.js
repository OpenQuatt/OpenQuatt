import { escapeHtml } from "../core/html.js";
import { getBasePath } from "../core/url-path.js";
import { t } from "../i18n/index.js";
import { renderSettingsAdvancedDisclosure, renderSettingsCompactSwitchControl, renderSettingsFieldCard } from "./controls.js";
import { getSettingsSwitchModel } from "./field-models.js";
import { renderHistoricalPrices } from "../features/energy-history-backfill.js";

export function renderFixedGasTariffType() {
  const label = escapeHtml(t("electricityTariffs.fixedOption"));
  return renderSettingsFieldCard("gasFixedTariffType", t("electricityTariffs.gasSource"), "", `<strong>${label}</strong>`);
}

export function renderTariffLayout({ electricity, gas, chart, advice, powerHouse = "" }) {
  const title = t("electricityTariffs.enable");
  const { enabled, busy } = getSettingsSwitchModel("electricityTariffsEnabled");
  return `<div class="oq-tariff-layout">
    <div class="oq-tariff-master">
      <div>
        <h4 id="oq-tariff-enable">${escapeHtml(title)}</h4>
        <p id="oq-tariff-enable-copy">${escapeHtml(t("electricityTariffs.enableCopy"))}</p>
      </div>
      ${renderSettingsCompactSwitchControl("electricityTariffsEnabled", title, enabled, busy,
        null, null, true, "oq-tariff-enable", { describedBy: "oq-tariff-enable-copy" })}
    </div>
    <div class="oq-tariff-products">
      <fieldset class="oq-tariff-product"><legend>${escapeHtml(t("electricityTariffs.electricity"))}</legend>${electricity}</fieldset>
      <fieldset class="oq-tariff-product"><legend>${escapeHtml(t("electricityTariffs.gas"))}</legend>${gas}</fieldset>
    </div>
    ${chart}
    <section class="oq-tariff-section" aria-labelledby="oq-tariff-advice-title">
      <h4 id="oq-tariff-advice-title">${escapeHtml(t("electricityTariffs.advice"))}</h4>
      ${advice || `<p>${escapeHtml(t("electricityTariffs.adviceUnavailable"))}</p>`}
      ${renderSettingsAdvancedDisclosure("tariff-cop", t("electricityTariffs.copTitle"), "",
        `<p class="oq-settings-advanced-copy">${escapeHtml(t("electricityTariffs.heatCostComparison"))}</p>`)}
    </section>
    ${powerHouse}
    <section class="oq-tariff-section" aria-labelledby="oq-tariff-history-title">
      <h4 id="oq-tariff-history-title">${escapeHtml(t("electricityTariffs.history"))}</h4>
      <div data-oq-history-prices-mount>${renderHistoricalPrices()}</div>
      <a class="oq-helper-button oq-helper-button--ghost" href="${escapeHtml(getBasePath())}/?view=results">${escapeHtml(t("tariffBackfill.viewResults"))}</a>
    </section>
  </div>`;
}
