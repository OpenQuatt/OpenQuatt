import { renderTariffChartContainer, renderTariffPrices } from "./electricity-tariff-chart.js";
import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import { tariffSource } from "../core/tariff-source.js";
import { t } from "../i18n/index.js";
import { renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField, renderSettingsSwitchField } from "./controls.js";

function usesDualRate() {
  const plan = getEntityValue("electricityFixedPlan");
  return plan === "Dual rate daily" || plan === "Dual rate NL";
}

function tariffHoursMatch() {
  const start = String(getEntityValue("electricityOffPeakStart"));
  return start !== "" && start === String(getEntityValue("electricityOffPeakEnd"));
}

function renderTariffHour(key, label) {
  const value = String(getEntityValue(key));
  const options = Array.from({ length: 24 }, (_, hour) =>
    `<option value="${hour}"${String(hour) === value ? " selected" : ""}>${String(hour).padStart(2, "0")}:00</option>`).join("");
  return `<label class="oq-settings-control oq-settings-control--select">
    <select class="oq-helper-select" data-oq-field="${key}" data-oq-tariff-hour aria-label="${escapeHtml(label)}"${state.loadingEntities || state.busyAction ? " disabled" : ""}>${options}</select>
    <span class="oq-settings-select-caret" aria-hidden="true"></span>
  </label>`;
}

function renderFixedElectricity() {
  const dual = usesDualRate();
  const visibility = dual ? "" : " hidden";
  return `<div class="oq-tariff-rate-row">
    ${renderSettingsNumberField("electricityFixedTariff", t(dual ? "costs.normalTariff" : "costs.electricity"), "")}
    ${hasEntity("electricityFixedPlan") ? `<div data-oq-dual-tariff${visibility}>
      ${renderSettingsNumberField("electricityOffPeakTariff", t("costs.offPeakTariff"), "")}
    </div>` : ""}
  </div>
  ${hasEntity("electricityOffPeakStart") && hasEntity("electricityOffPeakEnd") ? `<div data-oq-dual-tariff${visibility}>
    <div class="oq-tariff-hours" role="group" aria-label="${escapeHtml(t("costs.offPeakHours"))}">
      <strong>${escapeHtml(t("costs.offPeakHours"))}</strong>
      ${renderTariffHour("electricityOffPeakStart", t("costs.offPeakStart"))}
      <span aria-hidden="true">–</span>
      ${renderTariffHour("electricityOffPeakEnd", t("costs.offPeakEnd"))}
    </div>
    <small class="oq-tariff-chart-note" data-oq-tariff-equal-hours${tariffHoursMatch() ? "" : " hidden"}>${escapeHtml(t("costs.offPeakEqualHours"))}</small>
  </div>` : ""}`;
}

function renderTariffProduct(carrier, legend, label, fixedLabel, feeLabel, price) {
  const electricity = carrier === "electricity";
  const source = tariffSource(carrier);
  const legacySwitch = electricity ? "fixedElectricityEnabled" : "fixedGasEnabled";
  const select = electricity ? "electricityTariffSource" : "gasTariffSource";
  const visible = mode => source === mode ? "" : " hidden";
  return `<fieldset class="oq-tariff-product"><legend>${escapeHtml(legend)}</legend>
    <div class="oq-tariff-source-row">
      ${hasEntity(select) ? renderSettingsSelectField(select, label, "")
        : renderSettingsSwitchField(legacySwitch, electricity ? t("costs.enableElectricity") : t("costs.enableGas"), "")}
      ${electricity && hasEntity("electricityFixedPlan") ? `<div data-oq-tariff-carrier="electricity" data-oq-tariff-mode="Fixed"${visible("Fixed")}>
        ${renderSettingsSelectField("electricityFixedPlan", t("costs.fixedPlan"), t("costs.fixedPlanHelp"))}
      </div>` : ""}
    </div>
    <div data-oq-tariff-carrier="${carrier}" data-oq-tariff-mode="Fixed"${visible("Fixed")}>
      ${electricity ? renderFixedElectricity() : renderSettingsNumberField("gasFixedTariff", fixedLabel, "")}
    </div>
    ${hasEntity(`${carrier}PurchaseFee`) ? `<div data-oq-tariff-carrier="${carrier}" data-oq-tariff-mode="Dynamic"${visible("Dynamic")}>
      ${renderSettingsNumberField(`${carrier}PurchaseFee`, feeLabel, "")}
      <dl class="oq-tariff-price" data-oq-tariff-price="${carrier}">${price}</dl>
    </div>` : ""}
  </fieldset>`;
}

export function renderSettingsTariffsSection() {
  if (!hasEntity("electricityFixedTariff")) return "";
  const prices = renderTariffPrices();
  const chart = hasEntity("electricityPurchaseFee") ? `<div data-oq-tariff-carrier="electricity" data-oq-tariff-mode="Dynamic"${tariffSource("electricity") === "Dynamic" ? "" : " hidden"}>
    ${renderTariffChartContainer()}
  </div>` : "";
  const results = `<button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="select-view" data-view-id="results">${escapeHtml(t("costs.results"))}</button>`;
  return renderSettingsSection("", t("costs.title"), t("costs.intro"), `<div class="oq-tariff-layout">
    <div class="oq-tariff-products">
      ${renderTariffProduct("electricity", t("costs.electricityProduct"), t("costs.electricitySource"), t("costs.electricity"), t("costs.electricityFee"), prices.electricity)}
      ${renderTariffProduct("gas", t("costs.gasProduct"), t("costs.gasSource"), t("costs.gas"), t("costs.gasFee"), prices.gas)}
    </div>
    ${chart}${results}
  </div>`);
}

export function patchTariffSourceFields(root) {
  for (const field of root?.querySelectorAll("[data-oq-tariff-mode]") || []) {
    const hidden = tariffSource(field.dataset.oqTariffCarrier) !== field.dataset.oqTariffMode;
    if (field.hidden !== hidden) field.hidden = hidden;
  }
  const dual = usesDualRate();
  const dualFields = root?.querySelectorAll("[data-oq-dual-tariff]");
  if (dualFields?.length) {
    for (const field of dualFields) field.hidden = !dual;
    const title = root.querySelector('[data-oq-settings-field="electricityFixedTariff"] h3');
    const label = t(dual ? "costs.normalTariff" : "costs.electricity");
    if (title && title.textContent !== label) title.textContent = label;
    const warning = root.querySelector("[data-oq-tariff-equal-hours]");
    if (warning) warning.hidden = !tariffHoursMatch();
    for (const select of root.querySelectorAll("[data-oq-tariff-hour]")) {
      const value = String(getEntityValue(select.dataset.oqField));
      if (select.value !== value) select.value = value;
      select.disabled = state.loadingEntities || Boolean(state.busyAction);
    }
  }
}
