import { getTariffChartState, QUARTER_SECONDS } from "../core/electricity-tariff-forecast.js";
import { tariffSource } from "../core/tariff-source.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import { formatDateTime, formatNumber, getLocale, t } from "../i18n/index.js";

const TIME_ZONE = "Europe/Amsterdam";
const RATE_UNIT = "€/kWh";
const localDay = new Intl.DateTimeFormat("en", { timeZone: TIME_ZONE, year: "numeric", month: "numeric", day: "numeric" });
const localHour = new Intl.DateTimeFormat("en", { timeZone: TIME_ZONE, hour: "numeric", hourCycle: "h23" });
const WIDTH = 480;
const HEIGHT = 160;
const PALETTE = ["#10b981", "#eab308", "#f97316", "#ef4444"];
const rendered = new WeakMap();
let selectedDay;

export function tariffDays(data, now = Date.now() / 1000) {
  const { year, month, day } = Object.fromEntries(localDay.formatToParts(now * 1000).map(({ type, value }) => [type, Number(value)]));
  const starts = [0, 1, 2].map(offset => {
    const utc = Date.UTC(year, month - 1, day + offset);
    // UTC 23:00 is either local midnight or 01:00, before the Dutch DST switch.
    const hour = Number(localHour.format(utc - 3600000));
    return utc / 1000 - (hour + 1) * 3600;
  });
  return starts.slice(0, 2).map((start, index) => {
    const length = (starts[index + 1] - start) / QUARTER_SECONDS;
    const first = (start - data.start) / QUARTER_SECONDS;
    const prices = Array.from({ length }, (_, slot) => data.prices[first + slot] ?? null);
    return { start, prices, fee: data.fee, published: prices.some(Number.isFinite) };
  });
}

function tariffColor(price, min, max) {
  if (min === max) return "var(--oq-tariff-neutral)";
  const position = 3 * (price - min) / (max - min);
  const band = Math.min(2, Math.floor(position));
  return `color-mix(in srgb,${PALETTE[band]} ${Math.round((band + 1 - position) * 100)}%,${PALETTE[band + 1]})`;
}

export function tariffBars(prices, { x, y }, min, max) {
  const zero = Number(y(0));
  return prices.map((price, index) => {
    if (!Number.isFinite(price)) return "";
    const left = Number(x(index));
    const width = Number(x(index + 1)) - left;
    const height = price === 0 ? 2 : Math.max(0.75, Math.abs(Number(y(price)) - zero));
    const top = price < 0 ? zero : zero - (price === 0 ? height / 2 : height);
    return `<rect data-oq-quarter="${index}" fill="${tariffColor(price, min, max)}" rx="1.5" x="${(left + width * .12).toFixed(2)}" y="${top.toFixed(2)}" width="${(width * .76).toFixed(2)}" height="${height.toFixed(2)}"/>`;
  }).join("");
}

export function chartModel(length, min, max) {
  const minimum = Math.min(0, min), maximum = Math.max(0, max);
  const target = Math.max(0.01, (maximum - minimum) / 4, Math.max(Math.abs(minimum), Math.abs(maximum)) / 1e6);
  const magnitude = 10 ** Math.floor(Math.log10(target));
  const step = magnitude * [1, 2, 5, 10].find(factor => factor * magnitude >= target);
  const low = Math.floor(minimum / step), high = Math.max(low + 1, Math.ceil(maximum / step));
  return {
    x: index => (index / length * WIDTH).toFixed(2),
    // Amsterdam's clock change occurs before the first interior tick at 03:00.
    hour: hour => (hour === 0 ? 0 : length - (24 - hour) * 4) / length * 100,
    y: value => ((high - value / step) / (high - low) * HEIGHT).toFixed(2),
    ticks: Array.from({ length: high - low + 1 }, (_, index) => (high - index) * step),
  };
}

export function tariffCurrentSlot(data, now = Date.now() / 1000) {
  if (!data) return -1;
  const index = Math.floor((now - data.start) / QUARTER_SECONDS);
  return index >= 0 && index < data.prices.length ? index : -1;
}

const time = (epoch, zone = true) => formatDateTime(epoch * 1000, {
  timeZone: TIME_ZONE, hour: "2-digit", minute: "2-digit", hourCycle: "h23", timeZoneName: zone ? "short" : undefined,
});
const amount = (price, unit, maximumFractionDigits = 3) => `${formatNumber(price, { maximumFractionDigits })} ${unit}`;

export function tariffTooltip(day, index) {
  const start = day.start + index * QUARTER_SECONDS;
  const end = start + QUARTER_SECONDS;
  const zone = day.prices.length !== 96;
  const when = `${time(start, zone)}–${time(end, zone)}`;
  const price = day.prices[index];
  const known = Number.isFinite(price), split = known && Number.isFinite(day.fee);
  const euros = value => formatNumber(value, { minimumFractionDigits: 2, maximumFractionDigits: 2 });
  return { when, known, split, total: known ? euros(price) : t("electricityTariffs.chartGap"),
    base: split ? euros(price - day.fee) : "", fee: split ? euros(day.fee) : "" };
}

function readoutMarkup(tip, prefix = "") {
  const item = (label, value) => `<div><dt>${escapeHtml(t(label))}</dt><dd>€ ${escapeHtml(value)}</dd></div>`;
  return `<strong>${escapeHtml(prefix + tip.when)}</strong>
    ${tip.split ? `<dl>${item("electricityTariffs.basePrice", tip.base)}${item("electricityTariffs.fee", tip.fee)}</dl>` : ""}
    <strong>${tip.known ? `<span>${escapeHtml(t("electricityTariffs.total"))}</span> € ${escapeHtml(tip.total)} / kWh` : escapeHtml(tip.total)}</strong>`;
}

function rateCard(label, value, unit, source, empty, precision) {
  const known = Number.isFinite(value);
  return `<dt>${escapeHtml(label)}</dt><dd>${known
    ? `<strong>${escapeHtml(amount(value, unit, precision))}</strong><small>${escapeHtml(source)}</small>`
    : escapeHtml(empty)}</dd>`;
}

export function renderTariffPrices(data = getTariffChartState(), now = Date.now() / 1000) {
  const electricityLabel = t("electricityTariffs.current"), gasLabel = t("electricityTariffs.gas");
  const electricity = data?.forecast?.prices[tariffCurrentSlot(data?.forecast, now)];
  const gas = data?.gas?.find(([start, end]) => start <= now && now < end)?.[2];
  const source = t("electricityTariffs.sourceEstimate");
  const unavailable = t("electricityTariffs.unavailable");
  const gasPeriod = data?.gas?.find(([start, end]) => start <= now && now < end);
  return {
    electricity: rateCard(electricityLabel, electricity, "€/kWh", source, unavailable, 6),
    gas: rateCard(gasLabel, gas, "€/m³", gasPeriod ? `${source} · ${time(gasPeriod[1])}` : source, unavailable, 6),
  };
}

function renderChart(days, dayIndex, model, min, max, index) {
  const day = days[dayIndex], count = day.prices.length;
  const title = t(dayIndex ? "electricityTariffs.tomorrow" : "electricityTariffs.today");
  const dayButton = (i, label) => `<button type="button" data-oq-tariff-day="${i}" aria-pressed="${dayIndex === i}" ${days[i].published || !i ? "" : "disabled"}>${escapeHtml(t(label))}</button>`;
  const tip = tariffTooltip(day, index);
  const price = tip.known ? `${tip.total} ${RATE_UNIT}` : tip.total;
  return `<div class="oq-tariff-head">
    <div><h5>${escapeHtml(t("electricityTariffs.chartTitle"))}</h5>
      <p class="oq-tariff-chart-note">${escapeHtml(t("electricityTariffs.estimate"))}</p></div>
    <div class="oq-tariff-day-nav">${dayButton(0, "electricityTariffs.today")}${dayButton(1, "electricityTariffs.tomorrow")}</div>
  </div>
  <figure class="oq-tariff-figure">
    <div class="oq-tariff-readout" data-oq-tariff-tip>${readoutMarkup(tip)}</div>
    <div class="oq-tariff-plot" data-oq-tariff-plot role="slider" tabindex="0" aria-label="${escapeHtml(`${title} · ${t("electricityTariffs.chartInspect")}`)}"
        aria-valuemin="0" aria-valuemax="${count - 1}" aria-valuenow="${index}" aria-valuetext="${escapeHtml(`${tip.when} · ${price}`)}">
      <svg viewBox="0 0 ${WIDTH} ${HEIGHT}" preserveAspectRatio="none" aria-hidden="true">
        ${model.ticks.map(value => `<line${value === 0 ? ' class="oq-tariff-zero"' : ""} x1="0" x2="${WIDTH}" y1="${model.y(value)}" y2="${model.y(value)}"/>`).join("")}
        ${tariffBars(day.prices, model, min, max)}
      </svg>
      <div class="oq-tariff-prices" aria-hidden="true"><b>${RATE_UNIT}</b>
        ${model.ticks.map(value => `<span style="top:${model.y(value) / HEIGHT * 100}%">${escapeHtml(formatNumber(value, { minimumFractionDigits: 2, maximumFractionDigits: 2 }))}</span>`).join("")}
      </div>
      <div class="oq-tariff-time-axis" aria-hidden="true">
        ${[0, 3, 6, 9, 12, 15, 18, 21, 24].map(hour => `<span style="left:${model.hour(hour)}%">${String(hour).padStart(2, "0")}:00</span>`).join("")}
      </div>
      <span class="oq-tariff-now" data-oq-tariff-now hidden><b>${escapeHtml(t("electricityTariffs.now"))}</b></span>
      <span class="oq-tariff-cursor" data-oq-tariff-cursor hidden></span>
    </div>
    <figcaption class="oq-tariff-scale">
      ${min === max ? "" : `<span>${escapeHtml(t("electricityTariffs.lowest"))}</span><i aria-hidden="true"></i><span>${escapeHtml(t("electricityTariffs.highest"))}</span>`}
      <span>${escapeHtml(t("electricityTariffs.marketSource"))}</span>
    </figcaption>
    ${days[1].published ? "" : `<small>${escapeHtml(t("electricityTariffs.tomorrowPending"))}</small>`}
  </figure>`;
}

export function renderTariffChartContainer() {
  return `<section class="oq-tariff-chart" aria-label="${escapeHtml(t("electricityTariffs.chartTitle"))}">
    <div data-oq-tariff-chart>${emptyChart(chartNotice())}</div>
  </section>`;
}

function chartNotice(error) {
  return tariffSource("electricity") === "Dynamic"
    ? error || "electricityTariffs.chartWaiting" : "electricityTariffs.inactive";
}

const emptyChart = key => `<h5>${escapeHtml(t("electricityTariffs.chartTitle"))}</h5><p class="oq-tariff-chart-note">${escapeHtml(t(key))}</p>`;

// De lokale tarievendemo gebruikt dezelfde grafiek, navigatie en prijsopbouw.
if (typeof __OQ_PREVIEW__ !== "undefined" && __OQ_PREVIEW__ && globalThis.__OQ_TARIFF_DEMO__) {
  customElements.define("oq-quarter-chart", class extends HTMLElement {
    set forecast(value) {
      this.innerHTML = renderTariffChartContainer();
      const target = this.querySelector("[data-oq-tariff-chart]");
      const date = localDay.format(value.now * 1000);
      const index = selectedDay?.date === date ? selectedDay.index : 0;
      patchTariffTime(drawTariffDay(target, value, getLocale(), date, index));
    }
  });
}

export function patchTariffChart() {
  if (typeof __OQ_PREVIEW__ !== "undefined" && __OQ_PREVIEW__ && globalThis.__OQ_TARIFF_DEMO__) return;
  const root = state.root;
  const current = getTariffChartState();
  const data = tariffSource("electricity") === "Dynamic" ? current?.forecast : null;
  const priceNodes = root?.querySelectorAll("[data-oq-tariff-price]");
  if (priceNodes?.length) {
    const prices = renderTariffPrices(current);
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
  const content = data || chartNotice(current?.error), locale = getLocale();
  const date = data ? localDay.format(Date.now()) : "";
  let view = rendered.get(target);
  if (view?.content !== content || view.locale !== locale || view.date !== date) {
    if (!data) {
      target.innerHTML = emptyChart(content);
      rendered.set(target, { content, locale, date });
      return;
    }
    const focus = view?.surface && target.getRootNode()?.activeElement === view.surface;
    view = drawTariffDay(target, data, locale, date, selectedDay?.date === date ? selectedDay.index : 0, view);
    if (focus) view.surface?.focus({ preventScroll: true });
  }
  if (data) patchTariffTime(view);
}

function drawTariffDay(target, data, locale, date, dayIndex, previous) {
  const days = __OQ_PREVIEW__ ? tariffDays(data, data.now) : tariffDays(data);
  dayIndex = dayIndex === 1 && days[1].published ? 1 : 0;
  const day = days[dayIndex];
  const known = days.flatMap(entry => entry.prices.filter(Number.isFinite));
  const min = known.length ? Math.min(...known) : 0, max = known.length ? Math.max(...known) : 0;
  const model = chartModel(day.prices.length, min, max);
  const selectedEpoch = previous?.day ? previous.day.start + previous.index * QUARTER_SECONDS : NaN;
  const remembered = tariffCurrentSlot(day, selectedEpoch);
  const current = __OQ_PREVIEW__ ? tariffCurrentSlot(day, data.now) : tariffCurrentSlot(day);
  const index = remembered >= 0 ? remembered : current >= 0 ? current : Math.max(0, day.prices.findIndex(Number.isFinite));
  target.innerHTML = renderChart(days, dayIndex, model, min, max, index);
  const view = { content: data, locale, date, day, index,
    surface: target.querySelector("[data-oq-tariff-plot]"),
    marker: target.querySelector("[data-oq-tariff-now]"),
    tip: target.querySelector("[data-oq-tariff-tip]"),
    cursor: target.querySelector("[data-oq-tariff-cursor]") };
  rendered.set(target, view);
  for (const button of target.querySelectorAll("[data-oq-tariff-day]")) {
    button.addEventListener("click", () => {
      if (button.getAttribute("aria-pressed") === "true") return;
      selectedDay = { date, index: Number(button.dataset.oqTariffDay) };
      const shown = drawTariffDay(target, data, locale, date, selectedDay.index, view);
      patchTariffTime(shown);
      shown.surface?.focus({ preventScroll: true });
    });
  }
  bindTariffPlot(view);
  return view;
}

function patchTariffTime(view) {
  const slot = __OQ_PREVIEW__ ? tariffCurrentSlot(view.day, view.content.now) : tariffCurrentSlot(view.day);
  if (slot === view.slot) return;
  view.slot = slot;
  if (view.marker) {
    view.marker.hidden = slot < 0;
    if (slot >= 0) view.marker.style.left = `${(slot + .5) / view.day.prices.length * 100}%`;
  }
  for (const bar of view.surface?.querySelectorAll("[data-oq-quarter]") ?? []) {
    bar.toggleAttribute("data-oq-quarter-past", Number(bar.dataset.oqQuarter) < slot);
  }
  updateReadout(view, view.index);
}

function bindTariffPlot(view) {
  const surface = view.surface;
  if (!surface) return;
  const svg = surface.querySelector("svg");
  const point = event => {
    const rect = svg.getBoundingClientRect();
    const fraction = (event.clientX - rect.left) / rect.width;
    if (fraction >= 0 && fraction <= 1) {
      const index = Math.min(view.day.prices.length - 1, Math.floor(fraction * view.day.prices.length));
      if (index !== view.index) updateReadout(view, index);
    }
  };
  surface.addEventListener("pointermove", event => { if (event.pointerType !== "touch") point(event); });
  surface.addEventListener("click", point);
  surface.addEventListener("keydown", event => {
    const last = view.day.prices.length - 1;
    const positions = { ArrowLeft: view.index - 1, ArrowDown: view.index - 1,
      ArrowRight: view.index + 1, ArrowUp: view.index + 1, Home: 0, End: last };
    if (!Object.hasOwn(positions, event.key)) return;
    event.preventDefault();
    updateReadout(view, Math.min(last, Math.max(0, positions[event.key])));
  });
}

function updateReadout(view, index) {
  view.index = index;
  if (!view.surface) return;
  const tip = tariffTooltip(view.day, index);
  const price = tip.known ? `${tip.total} ${RATE_UNIT}` : tip.total;
  const prefix = index === view.slot ? `${t("electricityTariffs.now")} · ` : "";
  view.tip.innerHTML = readoutMarkup(tip, prefix);
  view.surface.setAttribute("aria-valuenow", index);
  view.surface.setAttribute("aria-valuetext", `${prefix}${tip.when} · ${price}`);
  view.cursor.hidden = index === view.slot;
  view.cursor.style.left = `${(index + .5) / view.day.prices.length * 100}%`;
}
