import { createCancellationController, fetchWithTimeout } from "./browser-utils.js";
import { getEntityValue, parseLooseNumber } from "./entity-store.js";
import { patchSettingsDom } from "./settings-render-controls.js";
import { state } from "./state.js";
import { getBasePath } from "./url-path.js";

export const QUARTER_SECONDS = 900;
const MAX_QUARTERS = 196;
const REFRESH_MS = 30_000;
let requestState = null;

export function normalizeTariffForecast(data) {
  if (!data || !Array.isArray(data.prices) || data.prices.length > MAX_QUARTERS
    || !data.prices.every(value => value === null || Number.isFinite(value) && Math.abs(value) <= 3.5e38))
    throw new Error("tariff-forecast-format");
  if (data.prices.length === 0 && data.start_epoch === 0) return null;
  const extras = data.contract_extras_eur_kwh;
  const source = data.source;
  if (!Number.isFinite(extras) || extras < 0 || extras > 3
    || source !== (extras > 0 ? "dynamic_contract" : "dynamic_estimate")
    || !Number.isInteger(data.start_epoch) || data.start_epoch <= 0 || data.start_epoch % QUARTER_SECONDS !== 0
    || data.start_epoch + data.prices.length * QUARTER_SECONDS > 0xffffffff
    || !data.prices.some(Number.isFinite)) throw new Error("tariff-forecast-format");
  return { start: data.start_epoch, extras, source, prices: data.prices };
}

function requestContext() {
  const extras = parseLooseNumber(getEntityValue("electricityContractExtras"));
  if (getEntityValue("electricityTariffSource") !== "Dynamic NL"
    || getEntityValue("electricityTariffsEnabled") !== true || state.drafts.electricityTariffsEnabled === false
    || ["save-electricityContractExtras", "save-electricityTariffSource", "switch-electricityTariffsEnabled"].includes(state.busyAction)
    || !Number.isFinite(extras) || extras < 0 || extras > 3) return null;
  const url = `${getBasePath()}/openquatt/electricity/forecast`;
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
  if (forecast && performance.now() - lastGood < 3 * REFRESH_MS && forecast.prices.some((price, index) =>
    Number.isFinite(price) && forecast.start + (index + 1) * QUARTER_SECONDS > now)) return requestState;
  return { error };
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
  if (!current || !chartVisible() || current.controller || performance.now() - current.lastFetch < REFRESH_MS) return;
  const controller = createCancellationController();
  current.controller = controller;
  const stillCurrent = () => !controller.signal.aborted && current === requestState && requestContext()?.key === current.key;
  try {
    const forecast = await fetchWithTimeout(context.url, { cache: "no-store", signal: controller.signal }, 10_000,
      "tariff-forecast-timeout", async response => {
        if (response.status === 404) return undefined;
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        return normalizeTariffForecast(await response.json());
      });
    if (!stillCurrent()) return;
    const updated = forecast && Math.abs(forecast.extras - context.extras) < 0.00001 ? forecast : null;
    if (!updated || current.forecast?.start !== updated.start || current.forecast.prices.length !== updated.prices.length
      || updated.prices.some((value, i) => value !== current.forecast.prices[i])) current.forecast = updated;
    current.lastGood = performance.now();
    current.error = forecast === undefined ? "electricityTariffs.chartUnsupported" : "";
  } catch (_error) {
    if (stillCurrent()) current.error = "electricityTariffs.chartFailed";
  } finally {
    current.controller = null;
    if (!controller.signal.aborted) current.lastFetch = performance.now();
    if (stillCurrent() && chartVisible()) patchSettingsDom();
  }
}

globalThis.document?.addEventListener?.("visibilitychange", () => {
  if (document.hidden) requestState?.controller?.abort();
  else void refreshTariffChart();
});
