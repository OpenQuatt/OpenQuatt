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
  return renderSettingsSection(t("costs.title"), t("costs.fixed"), t("costs.intro"),
    `<div class="oq-settings-grid">${form}</div><a href="/?view=results">${escapeHtml(t("costs.results"))}</a>`);
}
