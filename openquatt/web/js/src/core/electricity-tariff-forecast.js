import { createCancellationController, fetchWithTimeout } from "./browser-utils.js";
import { getEntityValue, parseLooseNumber } from "./entity-store.js";
import { patchSettingsDom } from "./settings-render-controls.js";
import { state } from "./state.js";
import { getBasePath } from "./url-path.js";

export const QUARTER_SECONDS = 900;
const MAX_QUARTERS = 192;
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

export function getTariffChartState() {
  const context = requestContext();
  return context && requestState?.key === context.key ? requestState : null;
}

export function invalidateTariffChart() {
  requestState?.controller?.abort();
  requestState = null;
}

export async function refreshTariffChart() {
  const context = requestContext();
  if (!context || requestState?.key !== context.key) {
    invalidateTariffChart();
    requestState = context && { key: context.key, lastFetch: -Infinity };
  }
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
    current.error = forecast === undefined ? "heatSourceAdvice.chartUnsupported" : "";
  } catch (_error) {
    if (!stillCurrent()) return;
    current.forecast = null;
    current.error = "heatSourceAdvice.chartFailed";
  } finally {
    current.controller = null;
    current.lastFetch = performance.now();
    if (stillCurrent()) patchSettingsDom();
  }
}

globalThis.document?.addEventListener?.("visibilitychange", () => { if (document.hidden) invalidateTariffChart(); });
