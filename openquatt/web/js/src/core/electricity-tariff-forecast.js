import { createCancellationController, fetchWithTimeout } from "./browser-utils.js";
import { patchSettingsDom } from "./settings-render-controls.js";
import { state } from "./state.js";
import { getBasePath } from "./url-path.js";

export const QUARTER_SECONDS = 900;
const MAX_QUARTERS = 196;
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

export function normalizeMarketPreview(data) {
  const window = readTariffWindow(data);
  const validity = data.valid_seconds;
  if (data.source !== "market_preview" || !Number.isInteger(validity) || validity < 1 || validity > 3600)
    throw new Error("market-preview-format");
  return window && { ...window, source: data.source, validity };
}

function chartVisible() {
  return state.appView === "settings" && state.settingsGroup === "tariffs"
    && state.settingsAdvancedOpen?.["market-preview"] && !state.nativeOpen && !globalThis.document?.hidden;
}

export function getTariffChartState() {
  const forecast = requestState?.forecast;
  const now = Date.now() / 1000;
  if (forecast && performance.now() < requestState.expires && forecast.prices.some((price, index) =>
    Number.isFinite(price) && forecast.start + (index + 1) * QUARTER_SECONDS > now)) return requestState;
  return { error: requestState?.error || (forecast ? "unavailable" : "") };
}

function clearRequest() {
  requestState?.controller?.abort();
  requestState = null;
}

export function retryMarketPreview() {
  if (!chartVisible() || requestState?.controller) return;
  clearRequest();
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
  if (!chartVisible()) {
    clearRequest();
    return;
  }
  if (requestState) return;
  const controller = createCancellationController();
  const current = requestState = { controller };
  const stillCurrent = () => current === requestState && chartVisible();
  try {
    const url = `${getBasePath()}/openquatt/electricity/market-preview`;
    const forecast = await loadMarketPreview(url, controller.signal, stillCurrent);
    if (!stillCurrent()) return;
    current.forecast = forecast;
    current.expires = performance.now() + (forecast?.validity ?? 0) * 1000;
    current.error = forecast === undefined ? "unsupported" : forecast ? "" : "unavailable";
  } catch (_error) {
    if (stillCurrent()) current.error = "unavailable";
  } finally {
    current.controller = null;
    if (stillCurrent()) patchSettingsDom();
  }
}

globalThis.document?.addEventListener?.("visibilitychange", () => {
  void refreshTariffChart();
});
