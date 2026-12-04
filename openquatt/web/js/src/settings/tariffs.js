import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { renderTariffBackfill } from "../features/energy-history-backfill.js";
import { renderHistoricalBoilerCosts } from "../features/historical-boiler-costs.js";
import { t } from "../i18n/index.js";
import { renderSettingsAdvancedDisclosure, renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField, renderSettingsStaticField, renderSettingsSwitchField } from "./controls.js";
import { renderTariffChartContainer, renderTariffPrices } from "./electricity-tariff-chart.js";

function tariffSettingsSignature() {
  if (!hasEntity("electricityTariffsEnabled")) return "unsupported";
  return getEntityValue("electricityTariffSource") === "Dynamic NL" ? "dynamic" : "fixed";
}

function tariffFieldsSignature(mode) {
  const electricity = mode === "dynamic" ? "electricityContractExtras" : "electricityFixedTariff";
  return `${mode}|${hasEntity("electricityTariffSource")}|${hasEntity(electricity)}|${hasEntity("gasFixedTariff")}|${getEntityValue("boilerHistoryFuel")}`;
}

export function tariffSettingsMatch(root) {
  return root.querySelector("[data-oq-tariffs]")?.dataset.oqTariffs === tariffFieldsSignature(tariffSettingsSignature());
}

export function renderSettingsTariffSection() {
  const mode = tariffSettingsSignature();
  const copy = t(mode === "unsupported" ? "electricityTariffs.chartUnsupported" : "electricityTariffs.heatCostComparison");
  const prices = renderTariffPrices();
  const gas = hasEntity("gasFixedTariff");
  const extras = mode === "dynamic"
    ? renderSettingsNumberField("electricityContractExtras", t("electricityTariffs.extras"), t("electricityTariffs.extrasCopy"))
    : "";
  return renderSettingsSection("", t("settingsGroups.tariffs"), copy, `
    <div data-oq-tariffs="${tariffFieldsSignature(mode)}">${mode === "unsupported" ? "" : `
      <div class="oq-tariff-products">
        <fieldset class="oq-tariff-product">
          <legend>${escapeHtml(t("electricityTariffs.electricity"))}</legend>
          ${renderSettingsSelectField("electricityTariffSource", t("electricityTariffs.source"))}
          ${mode === "fixed" ? renderSettingsNumberField("electricityFixedTariff", t("electricityTariffs.fixed"), t("electricityTariffs.fixedCopy")) : ""}
          <dl class="oq-tariff-price" data-oq-tariff-price="electricity">${prices.electricity}</dl>
          ${renderSettingsSwitchField("electricityTariffsEnabled", t("electricityTariffs.enable"), t("electricityTariffs.enableCopy"))}
          ${renderSettingsAdvancedDisclosure("electricity-contract", t("electricityTariffs.advanced"), "", extras)}
        </fieldset>
        <fieldset class="oq-tariff-product">
          <legend>${escapeHtml(t("electricityTariffs.gas"))}</legend>
          ${gas ? renderSettingsStaticField("gasFixedTariffType", t("electricityTariffs.gasSource"), "", t("electricityTariffs.fixedOption")) : ""}
          ${renderSettingsNumberField("gasFixedTariff", t("electricityTariffs.gasFixed"), t("electricityTariffs.gasCopy"))}
          <dl class="oq-tariff-price" data-oq-tariff-price="gas">${prices.gas}</dl>
        </fieldset>
      </div>
      ${mode === "dynamic" ? renderTariffChartContainer() : ""}
      ${renderHistoricalBoilerCosts()}
      ${renderTariffBackfill()}
    `}</div>`);
}
