import { createCancellationController, fetchWithTimeout } from "../core/browser-utils.js";
import { getEntityValue, parseLooseNumber } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import { getBasePath } from "../core/url-path.js";
import { formatDateTime, formatNumber, getLocale, t } from "../i18n/index.js";

const QUARTER_SECONDS = 900;
const MAX_QUARTERS = 192;
const TIME_ZONE = "Europe/Amsterdam";
const PLOT = { left: 52, right: 465, top: 14, bottom: 132 };
const rendered = new WeakMap();
let requestState = null;

export function normalizeTariffForecast(data) {
  if (!data || !Array.isArray(data.prices) || data.prices.length > MAX_QUARTERS
    || !data.prices.every(value => value === null || Number.isFinite(value) && Math.abs(value) <= 3.5e38))
    throw new Error("tariff-forecast-format");
  if (data.prices.length === 0 && data.start_epoch === 0) return null;
  if (!Number.isInteger(data.start_epoch) || data.start_epoch <= 0 || data.start_epoch % QUARTER_SECONDS !== 0
    || data.start_epoch + data.prices.length * QUARTER_SECONDS > 0xffffffff
    || !Number.isFinite(data.extras_eur_kwh) || data.extras_eur_kwh <= 0
    || !data.prices.some(Number.isFinite)) throw new Error("tariff-forecast-format");
  return { start: data.start_epoch, extras: data.extras_eur_kwh, prices: data.prices };
}

export function tariffStepPath(prices, x, y) {
  return prices.map((price, index) => {
    if (!Number.isFinite(price)) return "";
    const height = y(price);
    const start = Number.isFinite(prices[index - 1]) ? `V${height}` : `M${x(index)} ${height}`;
    return `${start}H${x(index + 1)}`;
  }).join("");
}

function chartModel(prices) {
  const known = prices.filter(Number.isFinite);
  const minimum = Math.min(...known), maximum = Math.max(...known);
  const target = Math.max(0.01, (maximum - minimum) / 3, Math.max(Math.abs(minimum), Math.abs(maximum)) / 1e6);
  const magnitude = 10 ** Math.floor(Math.log10(target));
  const step = magnitude * [1, 2, 5, 10].find(factor => factor * magnitude >= target);
  const low = Math.floor(minimum / step), high = Math.max(low + 1, Math.ceil(maximum / step));
  return {
    x: index => (PLOT.left + index / prices.length * (PLOT.right - PLOT.left)).toFixed(2),
    y: value => (PLOT.top + (high - value / step) / (high - low) * (PLOT.bottom - PLOT.top)).toFixed(2),
    ticks: Array.from({ length: high - low + 1 }, (_, index) => (high - index) * step),
  };
}

const time = (epoch, detailed = false) => formatDateTime(epoch * 1000, {
  timeZone: TIME_ZONE, weekday: "short", hour: "2-digit", minute: "2-digit", hourCycle: "h23",
  ...(detailed ? { month: "short", day: "numeric", timeZoneName: "short" } : {}),
});

function priceText(data, index) {
  const when = time(data.start + index * QUARTER_SECONDS, true);
  const price = data.prices[index];
  const amount = Number.isFinite(price) ? `${formatNumber(price, { maximumFractionDigits: 3 })} €/kWh`
    : t("heatSourceAdvice.chartGap");
  return `${when} · ${amount}`;
}

function renderChart(data, model) {
  const intervals = data.prices.length;
  const columns = Math.min(intervals, 4);
  const ticks = Array.from({ length: columns + 1 }, (_, i) => Math.round(i * intervals / columns));
  return `<figure class="oq-tariff-figure">
    <svg viewBox="0 0 480 156" aria-hidden="true">
      ${model.ticks.map(value => `<line x1="${PLOT.left}" x2="${PLOT.right}" y1="${model.y(value)}" y2="${model.y(value)}"/>
        <text x="45" y="${model.y(value)}" dominant-baseline="middle" text-anchor="end">${escapeHtml(formatNumber(value, { maximumFractionDigits: 2 }))}</text>`).join("")}
      ${ticks.map((index, i) => `<text x="${model.x(index)}" y="151" text-anchor="${i === 0 ? "start" : i === columns ? "end" : "middle"}">${escapeHtml(time(data.start + index * QUARTER_SECONDS))}</text>`).join("")}
      <path d="${tariffStepPath(data.prices, model.x, model.y)}"/>
      <line class="oq-tariff-cursor" data-oq-tariff-cursor x1="${model.x(0.5)}" x2="${model.x(0.5)}" y1="${PLOT.top}" y2="${PLOT.bottom}"/>
    </svg>
    <figcaption data-oq-tariff-readout aria-live="polite">${escapeHtml(priceText(data, 0))}</figcaption>
    ${intervals > 1 ? `<input type="range" min="0" max="${intervals - 1}" value="0" step="1" data-oq-tariff-range aria-label="${escapeHtml(t("heatSourceAdvice.chartInspect"))}" aria-valuetext="${escapeHtml(priceText(data, 0))}">` : ""}
  </figure>`;
}

function requestContext() {
  const extras = parseLooseNumber(getEntityValue("heatSourceElectricityExtras"));
  if (state.appView !== "settings" || state.settingsGroup !== "heating" || state.nativeOpen
    || globalThis.document?.hidden || getEntityValue("heatSourceElectricitySource") !== "Dynamic NL"
    || getEntityValue("heatSourceAdviceEnabled") !== true || state.drafts.heatSourceAdviceEnabled === false
    || ["save-heatSourceElectricityExtras", "save-heatSourceElectricitySource", "switch-heatSourceAdviceEnabled"].includes(state.busyAction)
    || !(extras > 0)) return null;
  const url = `${getBasePath()}/openquatt/electricity/forecast`;
  return { url, extras, key: `${url}|${extras}` };
}

export function renderTariffChartContainer() {
  return `<section class="oq-tariff-chart" aria-label="${escapeHtml(t("heatSourceAdvice.chartTitle"))}">
    <h5>${escapeHtml(t("heatSourceAdvice.chartTitle"))} <small>€/kWh</small></h5>
    <div data-oq-tariff-chart>${emptyChart("chartWaiting")}</div>
  </section>`;
}

const emptyChart = key => `<p class="oq-tariff-chart-note">${escapeHtml(t(`heatSourceAdvice.${key}`))}</p>`;

export function invalidateTariffChart() {
  requestState?.controller?.abort();
  requestState = null;
}

export function patchTariffChart() {
  const target = state.root?.querySelector("[data-oq-tariff-chart]");
  if (!target) return;
  const context = requestContext();
  const current = context && requestState?.key === context.key ? requestState : null;
  const data = current?.forecast;
  let note = current?.error || "chartWaiting";
  if (getEntityValue("heatSourceAdviceEnabled") === false) note = "chartDisabled";
  else if (!(parseLooseNumber(getEntityValue("heatSourceElectricityExtras")) > 0)) note = "chartExtras";
  const content = data || note, locale = getLocale();
  const previous = rendered.get(target);
  if (previous?.content === content && previous.locale === locale) return;
  rendered.set(target, { content, locale });
  const model = data ? chartModel(data.prices) : null;
  target.innerHTML = data ? renderChart(data, model) : emptyChart(note);
  const slider = target.querySelector("[data-oq-tariff-range]");
  if (slider) {
    const readout = target.querySelector("[data-oq-tariff-readout]");
    const cursor = target.querySelector("[data-oq-tariff-cursor]");
    slider.addEventListener("input", () => {
      const index = Number(slider.value);
      const label = priceText(data, index);
      slider.setAttribute("aria-valuetext", label);
      readout.textContent = label;
      const x = model.x(index + 0.5);
      cursor.setAttribute("x1", x);
      cursor.setAttribute("x2", x);
    });
  }
}

export async function refreshTariffChart() {
  const context = requestContext();
  if (!context || requestState?.key !== context.key) {
    invalidateTariffChart();
    requestState = context && { key: context.key, lastFetch: -Infinity };
  }
  patchTariffChart();
  const current = requestState;
  if (!current || current.controller || performance.now() - current.lastFetch < 30_000) return;
  const controller = createCancellationController();
  current.controller = controller;
  const stillCurrent = () => current === requestState && requestContext()?.key === current.key;
  try {
    const forecast = await fetchWithTimeout(context.url, { cache: "no-store", signal: controller.signal }, 6000,
      "tariff-forecast-timeout", async response => {
        if (response.status === 404) return undefined;
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        return normalizeTariffForecast(await response.json());
      });
    if (!stillCurrent()) return;
    const updated = forecast && Math.abs(forecast.extras - context.extras) < 0.00001 ? forecast : null;
    if (!updated || current.forecast?.start !== updated.start || current.forecast.prices.length !== updated.prices.length
      || updated.prices.some((value, i) => value !== current.forecast.prices[i])) current.forecast = updated;
    current.error = forecast === undefined ? "chartUnsupported" : "";
  } catch (_error) {
    if (!stillCurrent()) return;
    current.forecast = null;
    current.error = "chartFailed";
  } finally {
    current.controller = null;
    current.lastFetch = performance.now();
    if (stillCurrent()) patchTariffChart();
  }
}

globalThis.document?.addEventListener?.("visibilitychange", () => { if (document.hidden) invalidateTariffChart(); });
