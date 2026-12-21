import { fetchWithTimeout } from "../core/browser-utils.js";
import { getBasePath } from "../core/url-path.js";
import { t } from "../i18n/index.js";

const BACKUP_PATH = "/openquatt/flow-calibration/backup";
const CURVE = /^2-[0-9a-f]{112}$/;
const UNBOUND_CURVE = /^1-[0-9a-f]{80}$/;
const TIMEOUT_MS = 8000;

async function readFlowCalibrationBackup(signal) {
  return fetchWithTimeout(`${getBasePath()}${BACKUP_PATH}`, { cache: "no-store", signal }, TIMEOUT_MS,
    t("storageHistory.flowCurveUnavailable"), async (response) => {
      if (response.status === 404) return null;
      if (!response.ok) throw new Error(t("storageHistory.flowCurveUnavailable"));
      const { value } = await response.json();
      const [result, curve] = String(value ?? "").split(";");
      if (curve === "-" || UNBOUND_CURVE.test(curve)) return { result, curve: null };
      if (!CURVE.test(curve)) throw new Error(t("storageHistory.flowCurveUnavailable"));
      return { result, curve };
    }, { timerHost: globalThis });
}

export async function exportFlowCalibrationBackup(signal) {
  return (await readFlowCalibrationBackup(signal))?.curve ?? null;
}

export async function restoreFlowCalibrationBackup(curve) {
  if (typeof curve === "string" && UNBOUND_CURVE.test(curve)) {
    throw new Error(t("storageHistory.flowCurveControllerMismatch"));
  }
  if (typeof curve !== "string" || !CURVE.test(curve)) throw new Error(t("storageHistory.flowCurveInvalid"));
  const requestId = Array.from(globalThis.crypto.getRandomValues(new Uint32Array(2)),
    (word) => word.toString(16).padStart(8, "0")).join("");
  const request = encodeURIComponent(`${requestId}:${curve}`);
  const path = `${getBasePath()}${BACKUP_PATH}?value=${request}`;
  const unconfirmed = t("installationBackup.writeUnconfirmed");
  const response = await fetchWithTimeout(path, { method: "POST" }, TIMEOUT_MS, unconfirmed, null, { timerHost: globalThis });
  if (!response.ok) throw new Error(response.status === 404 ? t("storageHistory.flowCurveUnsupported") : unconfirmed);

  for (const delay of [0, 100, 250, 500, 1000]) {
    if (delay) await new Promise((resolve) => setTimeout(resolve, delay));
    const status = await readFlowCalibrationBackup();
    if (!status) throw new Error(t("storageHistory.flowCurveUnsupported"));
    const [id, result] = status.result.split(":");
    if (id !== requestId) continue;
    if (result === "saved" && status.curve === curve) return;
    const message = {
      busy: "flowCurveBusy",
      invalid: "flowCurveInvalid",
      controller: "flowCurveControllerMismatch",
      incompatible: "flowCurveIncompatible",
      storage: "flowCurveStorageFailed",
    }[result];
    throw new Error(message ? t(`storageHistory.${message}`) : unconfirmed);
  }
  throw new Error(unconfirmed);
}
