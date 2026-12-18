import { createCancellationController, fetchWithTimeout } from "./browser-utils.js";
import { getEntityValue } from "./entity-store.js";
import { patchSettingsDom } from "./settings-render-controls.js";
import { state } from "./state.js";
import { managedTariff, tariffWorkspace } from "./tariff-contracts.js";
import { tariffSource } from "./tariff-source.js";
import { getBasePath } from "./url-path.js";

export const QUARTER_SECONDS = 900;
const REFRESH_MS = 30_000;
let requestState = null;

function periods(values, max, electricity) {
  let previousEnd = 0;
  if (!Array.isArray(values) || values.length > max) throw new Error("tariff-forecast-format");
  return values.map(row => {
    if (!Array.isArray(row) || row.length !== 3 || !row.every(Number.isSafeInteger)) throw new Error("tariff-forecast-format");
    const [start, end, price] = row;
    if (start <= 0 || start < previousEnd || end <= start || end > 0xffffffff || Math.abs(price) > 25_000_000
      || (electricity && (start % QUARTER_SECONDS || end - start !== QUARTER_SECONDS))) throw new Error("tariff-forecast-format");
    previousEnd = end;
    return [start, end, price / 1e6];
  });
}

export function normalizeTariffForecast(payload, configuredFee) {
  if (typeof payload?.dynamicElectricity !== "boolean" || typeof payload?.dynamicGas !== "boolean")
    throw new Error("tariff-forecast-format");
  const quarters = periods(payload.electricity, 292, true);
  const gas = periods(payload.gas, 4, false);
  let forecast = null;
  if (payload.dynamicElectricity && quarters.length) {
    const start = quarters[0][0];
    const end = quarters.at(-1)[1];
    const slots = (end - start) / QUARTER_SECONDS;
    if (slots > 300) throw new Error("tariff-forecast-format");
    const prices = Array(slots).fill(null);
    for (const [timestamp, , price] of quarters) prices[(timestamp - start) / QUARTER_SECONDS] = price;
    const fee = configuredFee == null || configuredFee === "" ? NaN : Number(configuredFee);
    forecast = { start, prices, fee: Number.isFinite(fee) && fee >= 0 && fee <= 1 ? fee : null };
  }
  return { forecast, gas: payload.dynamicGas ? gas : [] };
}

function requestKey() {
  if ((__OQ_PREVIEW__ && !globalThis.__OQ_TARIFF_CONTROLLER__) || state.appView !== "settings" || state.settingsGroup !== "tariffs" || state.nativeOpen || globalThis.document?.hidden)
    return null;
  const electricity = tariffSource("electricity") === "Dynamic";
  const gas = tariffSource("gas") === "Dynamic";
  if (!electricity && !gas) return null;
  const fee = carrier => managedTariff(carrier)?.mode === "dynamic" ? managedTariff(carrier).fee_micros / 1e6
    : getEntityValue(`${carrier}PurchaseFee`);
  return JSON.stringify([electricity, gas, fee("electricity"), fee("gas"), tariffWorkspace.plan?.revision]);
}

export function getTariffChartState() {
  return requestState?.key === requestKey() ? requestState?.snapshot : null;
}

export async function refreshTariffChart() {
  const key = requestKey();
  if (!key) {
    requestState?.controller?.abort();
    requestState = null;
    return;
  }
  if (requestState?.key !== key) {
    requestState?.controller?.abort();
    requestState = { key, snapshot: null, stamp: -Infinity };
  }
  const request = requestState;
  if (request.controller || Date.now() - request.stamp < REFRESH_MS) return;
  request.controller = createCancellationController();
  request.stamp = Date.now();
  try {
    const response = await fetchWithTimeout(`${getBasePath()}/energy/tariffs`, {
      cache: "no-store", signal: request.controller.signal,
    }, 5000);
    if (!response.ok) throw new Error("tariff-forecast-response");
    const next = normalizeTariffForecast(await response.json(), JSON.parse(request.key)[2]);
    if (JSON.stringify(request.snapshot) !== JSON.stringify(next)) request.snapshot = next;
  } catch {
    request.snapshot = { forecast: null, gas: [], error: "electricityTariffs.unavailable" };
  } finally {
    request.controller = null;
    if (request === requestState && key === requestKey()) patchSettingsDom();
  }
}
