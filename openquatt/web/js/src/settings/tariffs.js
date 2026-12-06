import { renderTariffChartContainer, renderTariffPrices } from "./electricity-tariff-chart.js";
import { hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { tariffSource } from "../core/tariff-source.js";
import { t } from "../i18n/index.js";
import { renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField, renderSettingsSwitchField } from "./controls.js";

function renderTariffProduct(carrier, legend, label, fixedLabel, feeLabel, price) {
  const electricity = carrier === "electricity";
  const source = tariffSource(carrier);
  const legacySwitch = electricity ? "fixedElectricityEnabled" : "fixedGasEnabled";
  const select = electricity ? "electricityTariffSource" : "gasTariffSource";
  const visible = mode => source === mode ? "" : " hidden";
  return `<fieldset class="oq-tariff-product"><legend>${escapeHtml(legend)}</legend>
    ${hasEntity(select) ? renderSettingsSelectField(select, label, "")
      : renderSettingsSwitchField(legacySwitch, electricity ? t("costs.enableElectricity") : t("costs.enableGas"), "")}
    <div data-oq-tariff-carrier="${carrier}" data-oq-tariff-mode="Fixed"${visible("Fixed")}>
      ${renderSettingsNumberField(`${carrier}FixedTariff`, fixedLabel, "")}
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
}
