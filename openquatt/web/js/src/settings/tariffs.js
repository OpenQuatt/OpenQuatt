import { TARIFF_SETTING_KEYS } from "../core/config.js";
import { hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { t } from "../i18n/index.js";
import { renderSettingsAdvancedDisclosure, renderSettingsNumberField, renderSettingsSection } from "./controls.js";
import { renderTariffChartContainer } from "./electricity-tariff-chart.js";

const signature = () => TARIFF_SETTING_KEYS.map(key => hasEntity(key)).join("|");

export function tariffSettingsMatch(root) {
  return root.querySelector("[data-oq-tariffs]")?.dataset.oqTariffs === signature();
}

export function renderSettingsTariffSection() {
  const supported = TARIFF_SETTING_KEYS.some(key => hasEntity(key));
  const fields = supported ? `<div class="oq-settings-grid">
    ${renderSettingsNumberField("electricityFixedTariff", t("electricityTariffs.fixed"), "")}
    ${renderSettingsNumberField("gasFixedTariff", t("electricityTariffs.gasFixed"), "")}
  </div>
  ${renderSettingsAdvancedDisclosure("market-preview", t("electricityTariffs.chartTitle"),
    t("electricityTariffs.marketPreviewCopy"), renderTariffChartContainer())}` : "";
  return renderSettingsSection("", t("settingsGroups.tariffs"),
    supported ? t("electricityTariffs.fixedCopy") : t("electricityTariffs.chartUnsupported"),
    `<div data-oq-tariffs="${escapeHtml(signature())}">${fields}</div>`, "", "oq-tariff-settings");
}
