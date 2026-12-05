import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { t } from "../i18n/index.js";
import { renderSettingsAdvancedDisclosure, renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField } from "./controls.js";
import { renderTariffChartContainer, renderTariffPrices } from "./electricity-tariff-chart.js";
import { renderFixedGasTariffType, renderTariffLayout } from "./tariff-layout.js";
import { heatSourceCostSettingsMode, renderHeatSourceCostAdvice, renderHeatSourceCostSettings } from "./heat-source-cost.js";
import { renderStooklijnCostAdvice, showStooklijnCostAdvice } from "./stooklijn-cost.js";

function tariffSettingsSignature() {
  if (!hasEntity("electricityTariffsEnabled")) return "unsupported";
  const source = getEntityValue("electricityTariffSource");
  if (source === "Dynamic NL") return "dynamic";
  return source === "Home Assistant" || source === "API input" ? "external" : "fixed";
}

function tariffFieldsSignature(mode) {
  const electricity = mode === "dynamic" ? "electricityContractExtras" : "electricityFixedTariff";
  const gas = hasEntity("gasTariffSource") ? getEntityValue("gasTariffSource") : "legacy";
  return `${mode}|${hasEntity("electricityTariffSource")}|${hasEntity(electricity)}|${gas}|${hasEntity("gasFixedTariff")}|${showStooklijnCostAdvice()}`;
}

export function tariffSettingsMatch(root) {
  const section = root.querySelector("[data-oq-tariffs]");
  const mode = tariffSettingsSignature();
  return section?.dataset.oqTariffs === tariffFieldsSignature(mode)
    && section.dataset.oqHeatSourceCost === (mode === "unsupported" ? "hidden" : heatSourceCostSettingsMode());
}

export function renderSettingsTariffSection() {
  const mode = tariffSettingsSignature();
  const copy = mode === "unsupported" ? t("electricityTariffs.chartUnsupported") : "";
  const prices = renderTariffPrices();
  const gasSourceAvailable = hasEntity("gasTariffSource");
  const showGasFixed = !gasSourceAvailable || getEntityValue("gasTariffSource") === "Manual";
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
      ${gasSourceAvailable ? renderSettingsSelectField("gasTariffSource", t("electricityTariffs.gasSource"))
        : hasEntity("gasFixedTariff") ? renderFixedGasTariffType() : ""}
      ${showGasFixed ? renderSettingsNumberField("gasFixedTariff", t("electricityTariffs.gasFixed"), t("electricityTariffs.gasCopy")) : ""}
      <dl class="oq-tariff-price" data-oq-tariff-price="gas">${prices.gas}</dl>`,
    chart: mode === "dynamic" ? renderTariffChartContainer() : "",
    advice: renderStooklijnCostAdvice() || renderHeatSourceCostAdvice(),
    powerHouse: renderHeatSourceCostSettings(),
  });
  const heatSourceMode = mode === "unsupported" ? "hidden" : heatSourceCostSettingsMode();
  return renderSettingsSection("", t("settingsGroups.tariffs"), copy,
    `<div data-oq-tariffs="${escapeHtml(tariffFieldsSignature(mode))}" data-oq-heat-source-cost="${heatSourceMode}">${layout}</div>`,
    "", "oq-tariff-settings");
}
