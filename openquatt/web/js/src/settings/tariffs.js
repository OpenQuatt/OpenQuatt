import { getTariffHistoryHref, isTariffHistoryOpen } from "../core/navigation.js";
import { patchTariffHistory } from "../features/tariff-corrections.js";
import { renderTariffChartContainer, renderTariffPrices } from "./electricity-tariff-chart.js";
import { loadContractPlan, tariffWorkspace, updateTariffWorkspace } from "../core/tariff-contracts.js";
import { patchSettingsDom } from "../core/settings-render-controls.js";
import { renderTariffWorkspace } from "./tariff-contract-planner.js";
import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import { tariffSource } from "../core/tariff-source.js";
import { getIntlLocale, t } from "../i18n/index.js";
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

function renderTariffProduct(carrier, legend, label, fixedLabel, feeLabel, price, compact = false) {
  const electricity = carrier === "electricity";
  const source = tariffSource(carrier);
  const legacySwitch = electricity ? "fixedElectricityEnabled" : "fixedGasEnabled";
  const select = electricity ? "electricityTariffSource" : "gasTariffSource";
  const visible = mode => source === mode ? "" : " hidden";
  const livePrice = `<dl class="${compact ? "oq-live" : "oq-tariff-price"}" data-oq-tariff-price="${carrier}">${price}</dl>`;
  const fields = `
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
      ${compact ? "" : livePrice}
    </div>` : ""}`;
  if (!compact) return `<fieldset class="oq-tariff-product"><legend>${escapeHtml(legend)}</legend>${fields}</fieldset>`;
  const kind = (mode, label) => `<span class="oq-rate-kind" data-oq-tariff-carrier="${carrier}" data-oq-tariff-mode="${mode}"${visible(mode)}>${escapeHtml(label)}</span>`;
  return `<strong data-oq-tariff-carrier="${carrier}" data-oq-tariff-mode="Off"${visible("Off")}>${escapeHtml(t("common.off"))}</strong>
    ${kind("Fixed", electricity && usesDualRate() ? t("contractPlan.dual") : t("costs.sourceFixed"))}
    ${kind("Dynamic", t("costs.sourceDynamic"))}
    <div data-oq-tariff-carrier="${carrier}" data-oq-tariff-mode="Dynamic"${visible("Dynamic")}>
      ${livePrice}
    </div>
    <strong class="oq-rate-now" data-rate-source="${carrier}" data-oq-tariff-carrier="${carrier}" data-oq-tariff-mode="Fixed"${visible("Fixed")}>${escapeHtml(fixedSummary(carrier))}</strong>
    <details data-rate-panel="source-${carrier}"><summary>${escapeHtml(t("contractPlan.sourceSettings"))}</summary>
      <div class="oq-tariff-layout">${fields}</div>
    </details>`;
}

const rateNumber = value => new Intl.NumberFormat(getIntlLocale(), { minimumFractionDigits: 2, maximumFractionDigits: 6 }).format(value);
const rateUnit = carrier => carrier === "gas" ? " €/m³" : " €/kWh";

function fixedSummary(carrier) {
  const format = key => {
    const entity = state.entities[key];
    const value = entity?.value ?? entity?.state;
    return value == null || value === "" || !Number.isFinite(Number(value)) ? null :
      rateNumber(Number(value));
  };
  const main = format(carrier + "FixedTariff");
  const dual = carrier === "electricity" && usesDualRate();
  const off = dual && format("electricityOffPeakTariff");
  if (!main || (dual && (!off || tariffHoursMatch()))) return t("contractPlan.unknown");
  return main + (dual ? " / " + off : "") + rateUnit(carrier);
}

export function renderSettingsTariffsSection() {
  if (!hasEntity("electricityFixedTariff")) return "";
  if (state.appView === "settings" && state.settingsGroup === "tariffs")
    return isTariffHistoryOpen() ? `<section class="oq-tariff-history" data-oq-tariff-history></section>`
      : `<div data-oq-workspace>${escapeHtml(t("common.loading"))}</div>`;
  return regularTariffs();
}

function regularTariffs() {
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

function controllerTariffs(plan) {
  const history = `<a class="oq-tariff-history-link" href="${escapeHtml(getTariffHistoryHref(true))}"><span>
    <strong>${escapeHtml(t("tariffCorrection.historyTitle"))}</strong>
    <small>${escapeHtml(t("tariffCorrection.historyLinkCopy"))}</small>
    </span><span aria-hidden="true">›</span></a>`;
  const message = !plan?.available ? "contractPlan.storage_unavailable"
    : !plan.today ? "contractPlan.clock_unavailable" : "";
  if (!plan?.available)
    return `<p role="status">${escapeHtml(t(message))}</p>${plan?.resetCatalog
      ? `<button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="rebuild-tariff-catalog"${plan.today ? "" : " disabled"}>${escapeHtml(t("contractPlan.rebuild"))}</button>`
      : ""}${history}`;
  const prices = renderTariffPrices();
  const source = carrier => {
    const { managed, rate } = plan.live[carrier];
    const electricity = carrier === "electricity";
    if (!managed) return electricity
      ? renderTariffProduct(carrier, t("costs.electricityProduct"), t("costs.electricitySource"), t("costs.electricity"), t("costs.electricityFee"), prices.electricity, true)
      : renderTariffProduct(carrier, t("costs.gasProduct"), t("costs.gasSource"), t("costs.gas"), t("costs.gasFee"), prices.gas, true);
    if (tariffSource(carrier) === "Dynamic")
      return `<dl class="oq-live" data-oq-tariff-price="${carrier}">${prices[carrier]}</dl>`;
    const label = rate === null || !plan.using[carrier] ? t("contractPlan.unknown") :
      rateNumber(rate / 1e6) + rateUnit(carrier);
    return `<strong class="oq-rate-now">${escapeHtml(label)}</strong>`;
  };
  return `<section class="oq-settings-section">${message ? `<p role="status">${escapeHtml(t(message))}</p>` : ""}${renderTariffWorkspace(plan,
    { electricity: source("electricity"), gas: source("gas") },
    history + (plan.live.electricity.managed && tariffSource("electricity") !== "Dynamic" ? "" :
      `<div data-oq-tariff-carrier="electricity" data-oq-tariff-mode="Dynamic"${tariffSource("electricity") === "Dynamic" ? "" : " hidden"}>${renderTariffChartContainer()}</div>`))}</section>`;
}

const renderedPlans = new WeakMap();
function patchWorkspace(node) {
  const { plan, pending, stamp } = tariffWorkspace;
  if ((plan || stamp) && (!renderedPlans.has(node) || renderedPlans.get(node) !== plan)) {
    const open = new Set(Array.from(node.querySelectorAll("[data-rate-panel][open]"), item => item.dataset.ratePanel));
    node.innerHTML = controllerTariffs(plan);
    node.querySelectorAll("[data-rate-panel]").forEach(item => { item.open = open.has(item.dataset.ratePanel); });
    renderedPlans.set(node, plan);
  }
  if (state.systemModal || globalThis.document?.hidden || pending || Date.now() - stamp < (plan ? 30000 : 4000)) return;
  const request = loadContractPlan("electricity").catch(() => null);
  tariffWorkspace.pending = request;
  void request.then(next => {
    if (tariffWorkspace.pending !== request) return;
    if (JSON.stringify(next) === JSON.stringify(plan)) {
      tariffWorkspace.stamp = Date.now();
      tariffWorkspace.pending = null;
    } else updateTariffWorkspace(next);
    if (state.appView === "settings" && state.settingsGroup === "tariffs") patchSettingsDom();
  });
}

export function patchTariffSourceFields(root) {
  const history = root?.querySelector?.("[data-oq-tariff-history]");
  if (history) {
    patchTariffHistory(history);
    return;
  }
  const node = root?.querySelector?.("[data-oq-workspace]");
  if (node) {
    patchWorkspace(node);
    const fixed = node.querySelector('.oq-rate-kind[data-oq-tariff-carrier="electricity"][data-oq-tariff-mode="Fixed"]');
    if (fixed) {
      const label = t(usesDualRate() ? "contractPlan.dual" : "costs.sourceFixed");
      if (fixed.textContent !== label) fixed.textContent = label;
    }
    for (const field of node.querySelectorAll("[data-rate-source]")) {
      const label = fixedSummary(field.dataset.rateSource);
      if (field.textContent !== label) field.textContent = label;
    }
  }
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
