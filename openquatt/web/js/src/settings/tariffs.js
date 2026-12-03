import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { renderTariffBackfill } from "../features/energy-history-backfill.js";
import { state } from "../core/state.js";
import { t } from "../i18n/index.js";
import { renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField, renderSettingsSwitchField } from "./controls.js";
import { renderTariffChartContainer } from "./electricity-tariff-chart.js";

function tariffSettingsSignature() {
  if (!hasEntity("electricityTariffsEnabled")) return "unsupported";
  return getEntityValue("electricityTariffSource") === "Dynamic NL" ? "dynamic" : "fixed";
}

export function tariffSettingsMatch(root) {
  return root.querySelector("[data-oq-tariffs]")?.dataset.oqTariffs === tariffSettingsSignature();
}

export function renderSettingsTariffSection() {
  const mode = tariffSettingsSignature();
  const contractOpen = state.root?.querySelector("[data-oq-contract-details]")?.open;
  return renderSettingsSection("", t("settingsGroups.tariffs"), mode === "unsupported" ? t("electricityTariffs.chartUnsupported") : "", `
    <div data-oq-tariffs="${mode}">${mode === "unsupported" ? "" : `
      <div class="oq-settings-grid">
        ${renderSettingsSwitchField("electricityTariffsEnabled", t("electricityTariffs.enable"), t("electricityTariffs.enableCopy"))}
        ${renderSettingsSelectField("electricityTariffSource", t("electricityTariffs.source"))}
        ${mode === "fixed" ? renderSettingsNumberField("electricityFixedTariff", t("electricityTariffs.fixed"), t("electricityTariffs.fixedCopy")) : ""}
      </div>
      ${mode === "dynamic" ? `
        ${renderTariffChartContainer()}
        <details class="oq-settings-advanced" data-oq-contract-details${contractOpen ? " open" : ""}>
          <summary>${escapeHtml(t("electricityTariffs.advanced"))}</summary>
          <div class="oq-settings-advanced-body">${renderSettingsNumberField("electricityContractExtras", t("electricityTariffs.extras"), t("electricityTariffs.extrasCopy"))}</div>
        </details>` : ""}
      ${renderTariffBackfill()}
    `}</div>`);
}
