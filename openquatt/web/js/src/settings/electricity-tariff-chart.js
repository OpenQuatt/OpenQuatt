import { getTariffChartState, QUARTER_SECONDS, retryMarketPreview } from "../core/electricity-tariff-forecast.js";
import { getEntityValue, hasEntity, parseLooseNumber } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import { formatDateTime, formatNumber, getLocale, t } from "../i18n/index.js";

const TIME_ZONE = "Europe/Amsterdam";
const localDay = new Intl.DateTimeFormat("en", { timeZone: TIME_ZONE, year: "numeric", month: "numeric", day: "numeric" });
const localHour = new Intl.DateTimeFormat("en", { timeZone: TIME_ZONE, hour: "numeric", hourCycle: "h23" });
const WIDTH = 480;
const PLOT = { left: 52, right: 465, top: 38, bottom: 156 };
const PALETTE = ["#10b981", "#eab308", "#f97316", "#ef4444"];
const rendered = new WeakMap();
let selectedDay;
// Leave one minute of room for browser clock skew without trusting far-future status.
const MAX_LIVE_PRICE_WINDOW_MS = 16 * 60 * 1000;
const EXTERNAL_SOURCES = { "Home Assistant": "HA", "API input": "API" };
let expiryTimer;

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
    return { start, prices, published: prices.some(Number.isFinite) };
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

function chartModel(length, min, max) {
  const minimum = Math.min(0, min), maximum = Math.max(0, max);
  const target = Math.max(0.01, (maximum - minimum) / 4, Math.max(Math.abs(minimum), Math.abs(maximum)) / 1e6);
  const magnitude = 10 ** Math.floor(Math.log10(target));
  const step = magnitude * [1, 2, 5, 10].find(factor => factor * magnitude >= target);
  const low = Math.floor(minimum / step), high = Math.max(low + 1, Math.ceil(maximum / step));
  return {
    x: index => (PLOT.left + index / length * (PLOT.right - PLOT.left)).toFixed(2),
    y: value => (PLOT.top + (high - value / step) / (high - low) * (PLOT.bottom - PLOT.top)).toFixed(2),
    ticks: Array.from({ length: high - low + 1 }, (_, index) => (high - index) * step),
  };
}

export function tariffCurrentSlot(data, now = Date.now() / 1000) {
  if (!data) return -1;
  const index = Math.floor((now - data.start) / QUARTER_SECONDS);
  return index >= 0 && index < data.prices.length ? index : -1;
}

const time = epoch => formatDateTime(epoch * 1000, {
  timeZone: TIME_ZONE, hour: "2-digit", minute: "2-digit", hourCycle: "h23", timeZoneName: "short",
});
const amount = (price, unit, maximumFractionDigits = 3) => `${formatNumber(price, { maximumFractionDigits })} ${unit}`;

function priceText(day, index) {
  const price = day.prices[index];
  return Number.isFinite(price) ? `${formatNumber(price, { maximumSignificantDigits: 7 })} €/kWh` : t("electricityTariffs.chartGap");
}

function rateCard(label, value, unit, source, empty, precision) {
  const known = Number.isFinite(value);
  return `<dt>${escapeHtml(label)}</dt><dd>${known
    ? `<strong>${escapeHtml(amount(value, unit, precision))}</strong><small>${escapeHtml(source)}</small>`
    : escapeHtml(empty)}</dd>`;
}

export function getExternalTariffQuote(raw, source, now) {
  const [sender, amount, expiry, extra] = String(raw ?? "").split(",");
  const price = Number(amount), until = Number(expiry) * 1000;
  if (extra !== undefined || !Object.hasOwn(EXTERNAL_SOURCES, source) || sender !== EXTERNAL_SOURCES[source]
    || !amount?.trim() || !Number.isFinite(price) || !Number.isSafeInteger(until) || until <= now || until - now > MAX_LIVE_PRICE_WINDOW_MS) return null;
  return { price, until };
}

function externalQuotes(now) {
  return {
    electricity: getEntityValue("electricityTariffsEnabled") === true
      ? getExternalTariffQuote(getEntityValue("externalElectricityTariff"), getEntityValue("electricityTariffSource"), now)
      : null,
    gas: getExternalTariffQuote(getEntityValue("externalGasTariff"), getEntityValue("gasTariffSource"), now),
  };
}

function externalRateCard(label, option, quote, unit, disabled = false) {
  const name = option === "API input" ? t("electricityTariffs.localApiOption") : option;
  const until = quote && formatDateTime(quote.until, {
    timeZone: TIME_ZONE, hour: "2-digit", minute: "2-digit", second: "2-digit", hourCycle: "h23",
  });
  const source = until ? `${name} · ${t("electricityTariffs.externalUntil", { time: until })}` : name;
  const empty = disabled ? t("electricityTariffs.externalDisabled") : t("electricityTariffs.externalMissing");
  return rateCard(label, quote?.price, unit, source, empty, 6);
}

export function renderTariffPrices(data = getTariffChartState()?.forecast, quotes = externalQuotes(Date.now())) {
  const electricityLabel = t("electricityTariffs.current"), gasLabel = t("electricityTariffs.gas");
  const enabled = getEntityValue("electricityTariffsEnabled");
  const inactive = enabled === true ? "" : t(enabled === false ? "electricityTariffs.inactive" : "electricityTariffs.unavailable");
  const option = getEntityValue("electricityTariffSource"), gasOption = getEntityValue("gasTariffSource");
  const dynamic = option === "Dynamic NL";
  const fixed = parseLooseNumber(getEntityValue("electricityFixedTariff"));
  const gas = parseLooseNumber(getEntityValue("gasFixedTariff"));
  const fixedSource = t("electricityTariffs.sourceFixed");
  const notSet = t("electricityTariffs.notSet");
  const forecast = data?.source === "market_preview" ? null : data;
  const price = dynamic ? forecast?.prices[tariffCurrentSlot(forecast)] : option === "Manual" && fixed > 0 ? fixed : null;
  const source = dynamic ? t(forecast?.source === "dynamic_contract" ? "electricityTariffs.sourceContract"
    : "electricityTariffs.sourceEstimate") : fixedSource;
  const gasFixed = gasOption === "Manual" || !hasEntity("gasTariffSource");
  return {
    electricity: Object.hasOwn(EXTERNAL_SOURCES, option)
      ? externalRateCard(electricityLabel, option, quotes.electricity, "€/kWh", enabled !== true)
      : rateCard(electricityLabel, inactive ? null : price, "€/kWh", source,
        inactive || (dynamic ? t("electricityTariffs.unavailable") : notSet)),
    gas: Object.hasOwn(EXTERNAL_SOURCES, gasOption)
      ? externalRateCard(gasLabel, gasOption, quotes.gas, "€/m³")
      : rateCard(gasLabel, !inactive && gasFixed && gas > 0 ? gas : null, "€/m³", fixedSource, inactive || notSet),
  };
}

function renderChart(forecast, days, dayIndex, model, min, max, index) {
  const day = days[dayIndex], count = day.prices.length;
  const title = t(dayIndex ? "electricityTariffs.tomorrow" : "electricityTariffs.today");
  const description = t(forecast.source === "market_preview" ? "electricityTariffs.marketPreviewCopy"
    : forecast.source === "dynamic_contract" ? "electricityTariffs.contract" : "electricityTariffs.estimate");
  const when = time(day.start + index * QUARTER_SECONDS), price = priceText(day, index);
  return `<p class="oq-tariff-chart-note">${escapeHtml(description)}</p>
  <div class="oq-tariff-day-nav">
    <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-tariff-day="0" aria-label="${escapeHtml(t("electricityTariffs.today"))}" ${dayIndex ? "" : "disabled"}>‹</button>
    <h6>${escapeHtml(title)}</h6>
    <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-tariff-day="1" aria-label="${escapeHtml(t("electricityTariffs.tomorrow"))}" ${dayIndex || !days[1].published ? "disabled" : ""}>›</button>
  </div>
  <figure class="oq-tariff-figure">
    <div class="oq-tariff-plot" data-oq-tariff-plot role="slider" tabindex="0" aria-label="${escapeHtml(`${title} · ${t("electricityTariffs.chartInspect")}`)}"
        aria-valuemin="0" aria-valuemax="${count - 1}" aria-valuenow="${index}" aria-valuetext="${escapeHtml(`${when} · ${price}`)}">
      <svg viewBox="0 0 ${WIDTH} 183" aria-hidden="true">
        ${model.ticks.map(value => `<line${value === 0 ? ' class="oq-tariff-zero"' : ""} x1="${PLOT.left}" x2="${PLOT.right}" y1="${model.y(value)}" y2="${model.y(value)}"/>
          <text x="45" y="${model.y(value)}" dominant-baseline="middle" text-anchor="end">${escapeHtml(formatNumber(value, { maximumFractionDigits: 2 }))}</text>`).join("")}
        ${[0, 6, 12, 18, 24].map(hour => {
          // The Amsterdam DST change is before all the interior labels.
          const tick = hour === 0 ? 0 : hour * 4 + count - 96;
          return `<text x="${model.x(tick)}" y="175" text-anchor="${hour === 0 ? "start" : hour === 24 ? "end" : "middle"}">${String(hour).padStart(2, "0")}:00</text>`;
        }).join("")}
        ${tariffBars(day.prices, model, min, max)}
        <g class="oq-tariff-now" data-oq-tariff-now visibility="hidden">
          <line x1="0" x2="0" y1="${PLOT.top}" y2="${PLOT.bottom}"/>
          <text x="0" y="27" text-anchor="middle">${escapeHtml(t("electricityTariffs.now"))}</text>
        </g>
        <line class="oq-tariff-cursor" data-oq-tariff-cursor x1="${model.x(index + .5)}" x2="${model.x(index + .5)}" y1="${PLOT.top}" y2="${PLOT.bottom}"/>
      </svg>
      <div class="oq-tariff-tooltip" aria-hidden="true" data-oq-tariff-tip>
        <span data-oq-tariff-time>${escapeHtml(when)}</span>
        <strong data-oq-tariff-value>${escapeHtml(price)}</strong>
      </div>
    </div>
    <div class="oq-tariff-scale"><span>${escapeHtml(t("electricityTariffs.lowest"))}</span><i aria-hidden="true"></i><span>${escapeHtml(t("electricityTariffs.highest"))}</span></div>
    ${days[1].published ? "" : `<small>${escapeHtml(t("electricityTariffs.tomorrowPending"))}</small>`}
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
  return error || (getEntityValue("electricityTariffsEnabled") === false
    ? "electricityTariffs.marketPreviewWaiting" : "electricityTariffs.chartWaiting");
}

const emptyChart = key => `<p class="oq-tariff-chart-note">${escapeHtml(t(key))}</p>${key === "electricityTariffs.marketPreviewUnavailable"
  ? `<button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-retry-market-preview>${escapeHtml(t("electricityTariffs.marketPreviewRetry"))}</button>`
  : ""}`;

export function patchTariffChart() {
  clearTimeout(expiryTimer);
  const root = state.root;
  const current = getTariffChartState();
  const data = current?.forecast;
  const priceNodes = root?.querySelectorAll("[data-oq-tariff-price]");
  if (priceNodes?.length) {
    const now = Date.now();
    const quotes = externalQuotes(now);
    const prices = renderTariffPrices(data, quotes);
    const expiry = Math.min(quotes.electricity?.until ?? Infinity, quotes.gas?.until ?? Infinity);
    if (Number.isFinite(expiry)) expiryTimer = setTimeout(patchTariffChart, expiry - now);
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
      target.querySelector("[data-oq-retry-market-preview]")?.addEventListener("click", retryMarketPreview);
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
  const days = tariffDays(data);
  dayIndex = dayIndex === 1 && days[1].published ? 1 : 0;
  const day = days[dayIndex];
  const known = days.flatMap(entry => entry.prices.filter(Number.isFinite));
  const min = known.length ? Math.min(...known) : 0, max = known.length ? Math.max(...known) : 0;
  const model = chartModel(day.prices.length, min, max);
  const selectedEpoch = previous?.day ? previous.day.start + previous.index * QUARTER_SECONDS : NaN;
  const remembered = tariffCurrentSlot(day, selectedEpoch);
  const current = tariffCurrentSlot(day);
  const index = remembered >= 0 ? remembered : current >= 0 ? current : Math.max(0, day.prices.findIndex(Number.isFinite));
  target.innerHTML = renderChart(data, days, dayIndex, model, min, max, index);
  const view = { content: data, locale, date, day, model, index,
    surface: target.querySelector("[data-oq-tariff-plot]"),
    marker: target.querySelector("[data-oq-tariff-now]"),
    time: target.querySelector("[data-oq-tariff-time]"),
    value: target.querySelector("[data-oq-tariff-value]"),
    cursor: target.querySelector("[data-oq-tariff-cursor]") };
  rendered.set(target, view);
  for (const button of target.querySelectorAll("[data-oq-tariff-day]")) {
    button.addEventListener("click", () => {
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
  const slot = tariffCurrentSlot(view.day);
  if (slot === view.slot) return;
  view.slot = slot;
  view.marker?.setAttribute("visibility", slot < 0 ? "hidden" : "visible");
  if (slot >= 0) view.marker?.setAttribute("transform", `translate(${view.model.x(slot + .5)})`);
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
    const x = (event.clientX - rect.left) * WIDTH / rect.width;
    if (x >= PLOT.left && x <= PLOT.right) {
      const last = view.day.prices.length - 1;
      const index = Math.min(last, Math.floor((x - PLOT.left) / (PLOT.right - PLOT.left) * (last + 1)));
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
  const when = time(view.day.start + index * QUARTER_SECONDS);
  const price = priceText(view.day, index);
  const prefix = index === view.slot ? `${t("electricityTariffs.now")} · ` : "";
  view.time.textContent = prefix + when;
  view.value.textContent = price;
  view.surface.setAttribute("aria-valuenow", index);
  view.surface.setAttribute("aria-valuetext", `${prefix}${when} · ${price}`);
  const x = Number(view.model.x(index + .5));
  view.surface.style.setProperty("--oq-tooltip-x", `${x / WIDTH * 100}%`);
  view.surface.toggleAttribute("data-oq-tooltip-left", x > WIDTH / 2);
  view.cursor.setAttribute("x1", x);
  view.cursor.setAttribute("x2", x);
}
