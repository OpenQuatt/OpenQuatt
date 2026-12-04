import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { renderTariffBackfill } from "../features/energy-history-backfill.js";
import { renderHistoricalBoilerCosts } from "../features/historical-boiler-costs.js";
import { t } from "../i18n/index.js";
import { renderSettingsAdvancedDisclosure, renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField } from "./controls.js";
import { renderTariffChartContainer, renderTariffPrices } from "./electricity-tariff-chart.js";
import { renderFixedGasTariffType, renderTariffLayout } from "./tariff-layout.js";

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
  const copy = mode === "unsupported" ? t("electricityTariffs.chartUnsupported") : "";
  const prices = renderTariffPrices();
  const gas = hasEntity("gasFixedTariff");
  const extras = mode === "dynamic"
    ? renderSettingsNumberField("electricityContractExtras", t("electricityTariffs.extras"), t("electricityTariffs.extrasCopy"))
    : "";
  const layout = mode === "unsupported" ? "" : renderTariffLayout({
    electricity: `
      ${renderSettingsSelectField("electricityTariffSource", t("electricityTariffs.source"))}
      ${mode === "fixed" ? renderSettingsNumberField("electricityFixedTariff", t("electricityTariffs.fixed"), t("electricityTariffs.fixedCopy")) : ""}
      <dl class="oq-tariff-price" data-oq-tariff-price="electricity">${prices.electricity}</dl>
      ${renderSettingsAdvancedDisclosure("electricity-contract", t("electricityTariffs.advanced"), "", extras)}`,
    gas: `
      ${gas ? renderFixedGasTariffType() : ""}
      ${renderSettingsNumberField("gasFixedTariff", t("electricityTariffs.gasFixed"), t("electricityTariffs.gasCopy"))}
      <dl class="oq-tariff-price" data-oq-tariff-price="gas">${prices.gas}</dl>`,
    chart: mode === "dynamic" ? renderTariffChartContainer() : "",
    history: renderHistoricalBoilerCosts() + renderTariffBackfill(),
  });
  return renderSettingsSection("", t("settingsGroups.tariffs"), copy,
    `<div data-oq-tariffs="${escapeHtml(tariffFieldsSignature(mode))}">${layout}</div>`, "", "oq-tariff-settings");
}
