import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { renderTariffBackfill } from "../features/energy-history-backfill.js";
import { state } from "../core/state.js";
import { t } from "../i18n/index.js";
import { renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField, renderSettingsSwitchField } from "./controls.js";
import { renderTariffChartContainer, renderTariffPrices } from "./electricity-tariff-chart.js";

function tariffSettingsSignature() {
  if (!hasEntity("electricityTariffsEnabled")) return "unsupported";
  return getEntityValue("electricityTariffSource") === "Dynamic NL" ? "dynamic" : "fixed";
}

function tariffFieldsSignature(mode) {
  const electricity = mode === "dynamic" ? "electricityContractExtras" : "electricityFixedTariff";
  return `${mode}|${hasEntity(electricity)}|${hasEntity("gasFixedTariff")}`;
}

export function tariffSettingsMatch(root) {
  return root.querySelector("[data-oq-tariffs]")?.dataset.oqTariffs === tariffFieldsSignature(tariffSettingsSignature());
}

export function renderSettingsTariffSection() {
  const mode = tariffSettingsSignature();
  const contractOpen = state.root?.querySelector("[data-oq-contract-details]")?.open;
  const copy = t(mode === "unsupported" ? "electricityTariffs.chartUnsupported" : "electricityTariffs.heatCostComparison");
  return renderSettingsSection("", t("settingsGroups.tariffs"), copy, `
    <div data-oq-tariffs="${tariffFieldsSignature(mode)}">${mode === "unsupported" ? "" : `
      <div class="oq-settings-grid">
        ${renderSettingsSwitchField("electricityTariffsEnabled", t("electricityTariffs.enable"), t("electricityTariffs.enableCopy"))}
        ${renderSettingsSelectField("electricityTariffSource", t("electricityTariffs.source"))}
        ${mode === "fixed" ? renderSettingsNumberField("electricityFixedTariff", t("electricityTariffs.fixed"), t("electricityTariffs.fixedCopy")) : ""}
      </div>
      <div data-oq-tariff-prices>${renderTariffPrices()}</div>
      ${mode === "dynamic" ? renderTariffChartContainer() : ""}
      ${(mode === "dynamic" && hasEntity("electricityContractExtras")) || hasEntity("gasFixedTariff") ? `
        <details class="oq-settings-advanced" data-oq-contract-details${contractOpen ? " open" : ""}>
          <summary>${escapeHtml(t("electricityTariffs.advanced"))}</summary>
          <div class="oq-settings-advanced-body oq-settings-grid">
            ${mode === "dynamic" ? renderSettingsNumberField("electricityContractExtras", t("electricityTariffs.extras"), t("electricityTariffs.extrasCopy")) : ""}
            ${renderSettingsNumberField("gasFixedTariff", t("electricityTariffs.gasFixed"), t("electricityTariffs.gasCopy"))}
          </div>
        </details>` : ""}
      ${renderTariffBackfill()}
    `}</div>`);
}
