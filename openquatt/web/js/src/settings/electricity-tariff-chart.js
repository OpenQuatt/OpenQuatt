import { getTariffChartState, QUARTER_SECONDS } from "../core/electricity-tariff-forecast.js";
import { getEntityValue, parseLooseNumber } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import { formatDateTime, formatNumber, getLocale, t } from "../i18n/index.js";

const TIME_ZONE = "Europe/Amsterdam";
const localDay = new Intl.DateTimeFormat("en", { timeZone: TIME_ZONE, year: "numeric", month: "numeric", day: "numeric" });
const PLOT = { left: 52, right: 465, top: 26, bottom: 144 };
const rendered = new WeakMap();
const BAND_CLASSES = ["oq-tariff-band-0", "oq-tariff-band-1", "oq-tariff-band-2"];

export function tariffPriceBands({ start, prices }) {
  const ranges = new Map();
  const days = prices.map((price, index) => {
    if (!Number.isFinite(price)) return null;
    const day = localDay.format((start + index * QUARTER_SECONDS) * 1000);
    const range = ranges.get(day) || [price, price];
    range[0] = Math.min(range[0], price);
    range[1] = Math.max(range[1], price);
    ranges.set(day, range);
    return day;
  });
  return days.map((day, index) => {
    if (day === null) return null;
    const [min, max] = ranges.get(day);
    if (Math.round(min * 1000) === Math.round(max * 1000)) return 1;
    return Math.min(2, Math.floor(3 * (prices[index] - min) / (max - min)));
  });
}

export function tariffBars(prices, bands, x, y) {
  const zero = Number(y(0));
  return prices.map((price, index) => {
    if (!Number.isFinite(price)) return "";
    const left = Number(x(index));
    const width = Number(x(index + 1)) - left;
    const height = price === 0 ? 2 : Math.max(0.75, Math.abs(Number(y(price)) - zero));
    const top = price < 0 ? zero : zero - (price === 0 ? height / 2 : height);
    return `<rect class="oq-tariff-bar ${BAND_CLASSES[bands[index]]}" x="${(left + width * .1).toFixed(2)}" y="${top.toFixed(2)}" width="${(width * .8).toFixed(2)}" height="${height.toFixed(2)}"/>`;
  }).join("");
}

function chartModel(prices) {
  const known = prices.filter(Number.isFinite);
  const minimum = Math.min(0, ...known), maximum = Math.max(0, ...known);
  const target = Math.max(0.01, (maximum - minimum) / 4, Math.max(Math.abs(minimum), Math.abs(maximum)) / 1e6);
  const magnitude = 10 ** Math.floor(Math.log10(target));
  const step = magnitude * [1, 2, 5, 10].find(factor => factor * magnitude >= target);
  const low = Math.floor(minimum / step), high = Math.max(low + 1, Math.ceil(maximum / step));
  return {
    x: index => (PLOT.left + index / prices.length * (PLOT.right - PLOT.left)).toFixed(2),
    y: value => (PLOT.top + (high - value / step) / (high - low) * (PLOT.bottom - PLOT.top)).toFixed(2),
    ticks: Array.from({ length: high - low + 1 }, (_, index) => (high - index) * step),
  };
}

export function tariffCurrentSlot(data, now = Date.now() / 1000) {
  if (!data) return -1;
  const index = Math.floor((now - data.start) / QUARTER_SECONDS);
  return index >= 0 && index < data.prices.length ? index : -1;
}

const time = (epoch, detailed = false) => formatDateTime(epoch * 1000, {
  timeZone: TIME_ZONE, weekday: "short", hour: "2-digit", minute: "2-digit", hourCycle: "h23",
  ...(detailed ? { month: "short", day: "numeric", timeZoneName: "short" } : {}),
});
const amount = (price, unit) => `${formatNumber(price, { maximumFractionDigits: 3 })} ${unit}`;
const bandLabels = () => [t("electricityTariffs.bandLow"), t("electricityTariffs.bandMid"), t("electricityTariffs.bandHigh")];

function priceText(data, bands, index) {
  const when = time(data.start + index * QUARTER_SECONDS, true);
  const price = data.prices[index];
  const detail = Number.isFinite(price)
    ? `${formatNumber(price, { maximumSignificantDigits: 7 })} €/kWh · ${bandLabels()[bands[index]]}`
    : t("electricityTariffs.chartGap");
  return `${index === tariffCurrentSlot(data) ? `${t("electricityTariffs.now")} · ` : ""}${when} · ${detail}`;
}

function rateCard(label, value, unit, source, empty) {
  const known = Number.isFinite(value);
  return `<dt>${escapeHtml(label)}</dt><dd>${known
    ? `<strong>${escapeHtml(amount(value, unit))}</strong><small>${escapeHtml(source)}</small>`
    : escapeHtml(empty)}</dd>`;
}

export function renderTariffPrices(data = getTariffChartState()?.forecast) {
  const dynamic = getEntityValue("electricityTariffSource") === "Dynamic NL";
  const fixed = parseLooseNumber(getEntityValue("electricityFixedTariff"));
  const gas = parseLooseNumber(getEntityValue("gasFixedTariff"));
  const fixedSource = t("electricityTariffs.sourceFixed");
  const notSet = t("electricityTariffs.notSet");
  const price = dynamic ? data?.prices[tariffCurrentSlot(data)] : fixed > 0 ? fixed : null;
  const source = dynamic ? data?.source === "dynamic_contract" ? t("electricityTariffs.sourceContract")
    : t("electricityTariffs.sourceEstimate") : fixedSource;
  return {
    electricity: rateCard(t("electricityTariffs.current"), price, "€/kWh", source, dynamic ? t("electricityTariffs.unavailable") : notSet),
    gas: rateCard(t("electricityTariffs.gas"), gas > 0 ? gas : null, "€/m³", fixedSource, notSet),
  };
}

function renderChart(data, model, bands, index) {
  const intervals = data.prices.length;
  const columns = Math.min(intervals, 4);
  const ticks = Array.from({ length: columns + 1 }, (_, i) => Math.round(i * intervals / columns));
  const description = data.source === "dynamic_contract" ? t("electricityTariffs.contract") : t("electricityTariffs.estimate");
  const label = escapeHtml(priceText(data, bands, index));
  return `<p class="oq-tariff-chart-note">${escapeHtml(description)}</p>
  <figure class="oq-tariff-figure">
    <svg viewBox="0 0 480 168" aria-hidden="true">
      ${model.ticks.map(value => `<line${value === 0 ? ' class="oq-tariff-zero"' : ""} x1="${PLOT.left}" x2="${PLOT.right}" y1="${model.y(value)}" y2="${model.y(value)}"/>
        <text x="45" y="${model.y(value)}" dominant-baseline="middle" text-anchor="end">${escapeHtml(formatNumber(value, { maximumFractionDigits: 2 }))}</text>`).join("")}
      ${ticks.map((tick, i) => `<text class="${i % 2 && i !== columns ? "oq-tariff-tick-optional" : ""}" x="${model.x(tick)}" y="163" text-anchor="${i === 0 ? "start" : i === columns ? "end" : "middle"}">${escapeHtml(time(data.start + tick * QUARTER_SECONDS))}</text>`).join("")}
      ${tariffBars(data.prices, bands, model.x, model.y)}
      <g class="oq-tariff-now" data-oq-tariff-now visibility="hidden">
        <line x1="0" x2="0" y1="${PLOT.top}" y2="${PLOT.bottom}"/>
        <text x="0" y="16" text-anchor="middle">${escapeHtml(t("electricityTariffs.now"))}</text>
      </g>
      <line class="oq-tariff-cursor" data-oq-tariff-cursor x1="${model.x(index + 0.5)}" x2="${model.x(index + 0.5)}" y1="${PLOT.top}" y2="${PLOT.bottom}"/>
    </svg>
    <ul class="oq-tariff-bands" aria-label="${escapeHtml(t("electricityTariffs.bands"))}">
      ${bandLabels().map((name, band) => `<li><i class="${BAND_CLASSES[band]}" aria-hidden="true"></i>${escapeHtml(name)}</li>`).join("")}
    </ul>
    <figcaption data-oq-tariff-readout aria-live="polite">${label}</figcaption>
    ${intervals > 1 ? `<input type="range" min="0" max="${intervals - 1}" value="${index}" step="1" data-oq-tariff-range aria-label="${escapeHtml(t("electricityTariffs.chartInspect"))}" aria-valuetext="${label}">` : ""}
  </figure>`;
}

export function renderTariffChartContainer() {
  return `<section class="oq-tariff-chart" aria-label="${escapeHtml(t("electricityTariffs.chartTitle"))}">
    <h5>${escapeHtml(t("electricityTariffs.chartTitle"))} <small>€/kWh</small></h5>
    <div data-oq-tariff-chart>${emptyChart(chartNotice())}</div>
    <small>${escapeHtml(t("electricityTariffs.marketSource"))}</small>
  </section>`;
}

function chartNotice(error) {
  if (getEntityValue("electricityTariffsEnabled") === false) return "electricityTariffs.chartDisabled";
  return error || "electricityTariffs.chartWaiting";
}

const emptyChart = key => `<p class="oq-tariff-chart-note">${escapeHtml(t(key))}</p>`;

export function patchTariffChart() {
  const root = state.root;
  const current = getTariffChartState();
  const data = current?.forecast;
  const priceNodes = root?.querySelectorAll("[data-oq-tariff-price]");
  if (priceNodes?.length) {
    const prices = renderTariffPrices(data);
    for (const node of priceNodes) {
      const markup = prices[node.dataset.oqTariffPrice];
      if (rendered.get(node) !== markup) {
        node.innerHTML = markup;
        rendered.set(node, markup);
      }
    }
  }

  const target = root?.querySelector("[data-oq-tariff-chart]");
  if (!target) return;
  const slot = tariffCurrentSlot(data);
  const content = data || chartNotice(current?.error), locale = getLocale();
  let view = rendered.get(target);
  if (view?.content !== content || view.locale !== locale) {
    const model = data ? chartModel(data.prices) : null;
    const bands = data ? tariffPriceBands(data) : null;
    const selectedEpoch = view?.data && view.slider ? view.data.start + Number(view.slider.value) * QUARTER_SECONDS : NaN;
    const previousSlot = tariffCurrentSlot(data, selectedEpoch);
    const index = previousSlot >= 0 ? previousSlot : Math.max(0, slot);
    const focused = view?.slider && target.getRootNode()?.activeElement === view.slider;
    target.innerHTML = data ? renderChart(data, model, bands, index) : emptyChart(content);
    view = { data, content, locale, model, bands, slot: -1,
      marker: target.querySelector("[data-oq-tariff-now]"),
      slider: target.querySelector("[data-oq-tariff-range]"),
      readout: target.querySelector("[data-oq-tariff-readout]"),
      cursor: target.querySelector("[data-oq-tariff-cursor]") };
    rendered.set(target, view);
    view.slider?.addEventListener("input", () => updateReadout(view));
    if (focused) view.slider?.focus({ preventScroll: true });
  }
  if (view.slot !== slot) {
    view.slot = slot;
    view.marker?.setAttribute("visibility", slot < 0 ? "hidden" : "visible");
    if (slot >= 0) view.marker?.setAttribute("transform", `translate(${view.model.x(slot)})`);
    updateReadout(view);
  }
}

function updateReadout(view) {
  if (!view.readout) return;
  const index = Number(view.slider?.value ?? 0);
  const label = priceText(view.data, view.bands, index);
  view.slider?.setAttribute("aria-valuetext", label);
  if (view.readout.textContent !== label) view.readout.textContent = label;
  const x = view.model.x(index + 0.5);
  view.cursor.setAttribute("x1", x);
  view.cursor.setAttribute("x2", x);
}
