import { isEntityActive } from "../core/app-shared.js";
import { STRATEGY_OPTION_CURVE } from "../core/config.js";
import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { formatNumber, t } from "../i18n/index.js";
import { renderSettingsFieldCard } from "./controls.js";

const KEY = "stooklijnCostAdvice";
const labels = {
  disabled: "stooklijnCost.disabled",
  no_boiler: "stooklijnCost.no_boiler",
  idle: "stooklijnCost.idle",
  unsupported_tariff: "stooklijnCost.unsupported_tariff",
  missing_gas: "stooklijnCost.missing_gas",
  missing_price: "stooklijnCost.missing_price",
  stale_price: "stooklijnCost.stale_price",
  unbounded_price: "stooklijnCost.unbounded_price",
  missing_cop: "stooklijnCost.missing_cop",
  stale_cop: "stooklijnCost.stale_cop",
  stale_advice: "stooklijnCost.stale_advice",
  waiting_stable: "stooklijnCost.waiting_stable",
  equal: "stooklijnCost.equal",
  heat_pump: "stooklijnCost.heat_pump",
  boiler: "stooklijnCost.boiler",
};
const comparisons = new Set(["equal", "heat_pump", "boiler"]);
let expiryTimer;

export function showStooklijnCostAdvice() {
  const status = getEntityValue(KEY);
  return getEntityValue("strategy") === STRATEGY_OPTION_CURVE && hasEntity(KEY)
    && Boolean(status) && status !== "unsupported";
}

export function readStooklijnCostAdvice(value, now = Date.now()) {
  const [status, ...fields] = String(value || "").split(",");
  if (!Object.hasOwn(labels, status)) return { status: "missing_cop" };
  if (!comparisons.has(status)) return { status };
  if (fields.length !== 4 || fields.some(field => !field.trim())) return { status: "missing_cop" };
  const [epoch, hp, boiler, cop] = fields.map(Number);
  const expires = epoch * 1000;
  if (!Number.isInteger(epoch) || expires <= now || expires - now > 20000) return { status: "stale_advice" };
  if (!Number.isFinite(hp) || !Number.isFinite(boiler) || boiler <= 0 || !Number.isFinite(cop) || cop <= 0) {
    return { status: "missing_cop" };
  }
  return { status, expires, hp, boiler, cop };
}

const rate = value => formatNumber(value, {
  style: "currency", currency: "EUR", minimumFractionDigits: 3, maximumFractionDigits: 3,
});

function adviceContent(advice) {
  const label = t(labels[advice.status]);
  const detail = advice.expires ? t("stooklijnCost.costs", {
    heatPump: rate(advice.hp), boiler: rate(advice.boiler), cop: formatNumber(advice.cop, { maximumFractionDigits: 2 }),
  }) : "";
  return { label, detail };
}

function currentAdvice() {
  if (!isEntityActive("electricityTariffsEnabled")) return { status: "disabled" };
  const electricity = getEntityValue("electricityTariffSource");
  const gas = getEntityValue("gasTariffSource");
  if ((electricity && electricity !== "Manual" && electricity !== "Dynamic NL") || (gas && gas !== "Manual")) {
    return { status: "unsupported_tariff" };
  }
  return readStooklijnCostAdvice(getEntityValue(KEY));
}

export function renderStooklijnCostAdvice() {
  if (!showStooklijnCostAdvice()) return "";
  const { label, detail } = adviceContent(currentAdvice());
  const field = renderSettingsFieldCard(KEY, t("stooklijnCost.title"), t("stooklijnCost.copy"), `
    <div class="oq-settings-static-value" data-oq-curve-cost-label>${escapeHtml(label)}</div>
    <small data-oq-curve-cost-detail${detail ? "" : " hidden"}>${escapeHtml(detail)}</small>`,
  "oq-settings-field--full");
  return `<div class="oq-settings-grid">${field}</div>`;
}

export function patchStooklijnCostAdvice(root) {
  clearTimeout(expiryTimer);
  const card = root?.querySelector('[data-oq-settings-field="stooklijnCostAdvice"]');
  if (!card) return;
  card.hidden = !showStooklijnCostAdvice();
  if (card.hidden) return;
  const advice = currentAdvice();
  const { label, detail } = adviceContent(advice);
  const labelNode = card.querySelector("[data-oq-curve-cost-label]");
  const detailNode = card.querySelector("[data-oq-curve-cost-detail]");
  if (labelNode.textContent !== label) labelNode.textContent = label;
  if (detailNode.textContent !== detail) detailNode.textContent = detail;
  detailNode.hidden = !detail;
  if (advice.expires) expiryTimer = setTimeout(() => patchStooklijnCostAdvice(root), Math.max(1, advice.expires - Date.now()));
}
