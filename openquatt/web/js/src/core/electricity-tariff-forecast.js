import { createCancellationController, fetchWithTimeout } from "./browser-utils.js";
import { getEntityValue, parseLooseNumber } from "./entity-store.js";
import { patchSettingsDom } from "./settings-render-controls.js";
import { state } from "./state.js";
import { getBasePath } from "./url-path.js";

export const QUARTER_SECONDS = 900;
const MAX_QUARTERS = 196;
const REFRESH_MS = 30_000;
let requestState = null;

function readTariffWindow(data) {
  if (!data || !Array.isArray(data.prices) || data.prices.length > MAX_QUARTERS
    || !data.prices.every(value => value === null || Number.isFinite(value) && Math.abs(value) <= 3.5e38))
    throw new Error("tariff-forecast-format");
  if (data.prices.length === 0 && data.start_epoch === 0) return null;
  if (!Number.isInteger(data.start_epoch) || data.start_epoch <= 0 || data.start_epoch % QUARTER_SECONDS !== 0
    || data.start_epoch + data.prices.length * QUARTER_SECONDS > 0xffffffff
    || !data.prices.some(Number.isFinite)) throw new Error("tariff-forecast-format");
  return { start: data.start_epoch, prices: data.prices };
}

export function normalizeTariffForecast(data) {
  const window = readTariffWindow(data);
  if (!window) return null;
  const extras = data.contract_extras_eur_kwh;
  const source = data.source;
  if (!Number.isFinite(extras) || extras < 0 || extras > 3
    || source !== (extras > 0 ? "dynamic_contract" : "dynamic_estimate")) throw new Error("tariff-forecast-format");
  return { ...window, extras, source };
}

export function normalizeMarketPreview(data) {
  const window = readTariffWindow(data);
  const validity = data.valid_seconds;
  if (data.source !== "market_preview" || !Number.isInteger(validity) || validity < 1 || validity > 3600)
    throw new Error("market-preview-format");
  return window && { ...window, source: data.source, validity };
}

function requestContext() {
  const enabled = getEntityValue("electricityTariffsEnabled");
  if (getEntityValue("electricityTariffSource") !== "Dynamic NL" || typeof enabled !== "boolean"
    || ["save-electricityContractExtras", "save-electricityTariffSource", "switch-electricityTariffsEnabled"].includes(state.busyAction))
    return null;
  const base = `${getBasePath()}/openquatt/electricity`;
  if (!enabled) return { url: `${base}/market-preview`, key: `${base}/market-preview`, preview: true };
  const extras = parseLooseNumber(getEntityValue("electricityContractExtras"));
  if (state.drafts.electricityTariffsEnabled === false || !Number.isFinite(extras) || extras < 0 || extras > 3) return null;
  const url = `${base}/forecast`;
  return { url, extras, key: `${url}|${extras}` };
}

function chartVisible() {
  return state.appView === "settings" && state.settingsGroup === "tariffs"
    && !state.nativeOpen && !globalThis.document?.hidden;
}

export function getTariffChartState() {
  const context = requestContext();
  if (!context || requestState?.key !== context.key) return null;
  const { forecast, lastGood, error } = requestState;
  const now = Date.now() / 1000;
  const validity = context.preview ? forecast?.validity * 1000 : 3 * REFRESH_MS;
  if (forecast && performance.now() - lastGood < validity && forecast.prices.some((price, index) =>
    Number.isFinite(price) && forecast.start + (index + 1) * QUARTER_SECONDS > now)) return requestState;
  return { error: error || (context.preview && forecast ? "electricityTariffs.marketPreviewUnavailable" : "") };
}

export function invalidateTariffChart() {
  requestState?.controller?.abort();
  requestState = null;
}

export function retryMarketPreview() {
  if (!requestContext()?.preview || !chartVisible() || requestState?.controller) return;
  invalidateTariffChart();
  patchSettingsDom();
  void refreshTariffChart();
}

async function loadMarketPreview(url, signal, stillCurrent) {
  const accepted = await fetchWithTimeout(url, { method: "POST", cache: "no-store", signal,
    headers: { "X-OpenQuatt-Market-Preview": "1" } }, 4000, "market-preview-timeout");
  if (accepted.status === 404) return undefined;
  if (accepted.status !== 202) throw new Error(`HTTP ${accepted.status}`);
  const deadline = performance.now() + 24000;
  for (let attempt = 0; attempt < 24 && stillCurrent(); attempt++) {
    const remaining = deadline - performance.now();
    if (remaining <= 0) break;
    const result = await fetchWithTimeout(url, { cache: "no-store", signal }, Math.min(remaining, 4000),
      "market-preview-timeout", async response => {
        if (response.status === 202) return false;
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        return normalizeMarketPreview(await response.json());
      });
    if (result !== false) return result;
    await new Promise(resolve => window.setTimeout(resolve, Math.min(1000, Math.max(0, deadline - performance.now()))));
  }
  return null;
}

export async function refreshTariffChart() {
  const context = requestContext();
  const visible = chartVisible();
  if (!context || requestState?.key !== context.key || (context.preview && !visible)) {
    invalidateTariffChart();
    requestState = context && (!context.preview || visible)
      ? { key: context.key, preview: context.preview, lastFetch: -Infinity } : null;
  }
  const current = requestState;
  if (!current || !visible || current.controller || (context.preview ? current.started : performance.now() - current.lastFetch < REFRESH_MS)) return;
  current.started = true;
  const controller = createCancellationController();
  current.controller = controller;
  const stillCurrent = () => !controller.signal.aborted && current === requestState
    && requestContext()?.key === current.key && (!context.preview || chartVisible());
  try {
    const forecast = context.preview ? await loadMarketPreview(context.url, controller.signal, stillCurrent)
      : await fetchWithTimeout(context.url, { cache: "no-store", signal: controller.signal }, 10_000,
      "tariff-forecast-timeout", async response => {
        if (response.status === 404) return undefined;
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        return normalizeTariffForecast(await response.json());
      });
    if (!stillCurrent()) return;
    const updated = forecast && (context.preview || Math.abs(forecast.extras - context.extras) < 0.00001) ? forecast : null;
    if (!updated || current.forecast?.start !== updated.start || current.forecast.prices.length !== updated.prices.length
      || updated.prices.some((value, i) => value !== current.forecast.prices[i])) current.forecast = updated;
    current.lastGood = performance.now();
    current.error = forecast === undefined ? "electricityTariffs.chartUnsupported"
      : context.preview && !updated ? "electricityTariffs.marketPreviewUnavailable" : "";
  } catch (_error) {
    if (stillCurrent()) current.error = context.preview ? "electricityTariffs.marketPreviewUnavailable" : "electricityTariffs.chartFailed";
  } finally {
    current.controller = null;
    if (!controller.signal.aborted) current.lastFetch = performance.now();
    if (stillCurrent() && chartVisible()) patchSettingsDom();
  }
}

globalThis.document?.addEventListener?.("visibilitychange", () => {
  if (document.hidden) {
    if (requestState?.preview) invalidateTariffChart();
    else requestState?.controller?.abort();
  } else void refreshTariffChart();
});
