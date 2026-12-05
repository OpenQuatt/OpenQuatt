import { fetchWithTimeout } from "./browser-utils.js";
import { ENTITY_DEFS } from "./config.js";
import { buildEntityPath } from "./domain-helpers.js";
import { normalizeDateTimeValue, normalizeNumber, normalizeTimeValue } from "./entity-store.js";
import { t } from "../i18n/index.js";

async function writeBackupEntity(path) {
  const response = await fetchWithTimeout(path, { method: "POST" }, 8000, t("installationBackup.writeUnconfirmed"),
    null, { timerHost: globalThis });
  if (!response.ok) throw new Error(`HTTP ${response.status}`);
}

function readBackupEntity(entity) {
  return fetchWithTimeout(buildEntityPath(entity.domain, entity.name), {
    cache: "no-store",
    headers: { "Cache-Control": "no-store" },
  }, 8000, t("installationBackup.writeUnconfirmed"), (response) => {
    if (!response.ok) throw new Error(t("entityBackup.verifyHttp", { status: response.status }));
    return response.json();
  }, { timerHost: globalThis });
}

export async function setEntityBackupValue(key, value) {
  const entity = ENTITY_DEFS[key];
  if (!entity) {
    throw new Error(t("entityBackup.unknownField", { key }));
  }

  if (entity.domain === "select") {
    const option = String(value || "").trim();
    await writeBackupEntity(`${buildEntityPath(entity.domain, entity.name, "set")}?option=${encodeURIComponent(option)}`);
    return option;
  }

  if (entity.domain === "number") {
    const normalized = normalizeNumber(key, value);
    await writeBackupEntity(`${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(normalized)}`);
    return normalized;
  }

  if (entity.domain === "time") {
    const normalized = normalizeTimeValue(value);
    if (!normalized) {
      throw new Error(t("entityBackup.timeExpected", { name: entity.name }));
    }
    await writeBackupEntity(`${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(normalized)}`);
    return normalized;
  }

  if (entity.domain === "datetime") {
    const normalized = normalizeDateTimeValue(value);
    await writeBackupEntity(`${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(normalized)}`);
    return normalized;
  }

  if (entity.domain === "text") {
    const normalized = String(value || "").trim();
    await writeBackupEntity(`${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(normalized)}`);
    return normalized;
  }

  if (entity.domain === "switch" || entity.domain === "binary_sensor") {
    if (key === "phDefrostRecoveryEnabled" && typeof value !== "boolean") {
      throw new Error(t("entityBackup.cannotRestore", { name: entity.name }));
    }
    const enabled = Boolean(value);
    const action = enabled ? "turn_on" : "turn_off";
    await writeBackupEntity(buildEntityPath(entity.domain, entity.name, action));
    return enabled;
  }

  throw new Error(t("entityBackup.cannotRestore", { name: entity.name }));
}

export function getEntityBackupSwitchState(payload) {
  if (typeof payload?.value === "boolean") {
    return payload.value;
  }
  const raw = String(payload?.state ?? payload?.value ?? "").trim().toLowerCase();
  if (["on", "true", "1"].includes(raw)) {
    return true;
  }
  if (["off", "false", "0"].includes(raw)) {
    return false;
  }
  return null;
}

export async function verifyEntityBackupValue(key, expected, normalize = (value) => String(value ?? "").trim()) {
  const entity = ENTITY_DEFS[key];
  if (!entity || !["select", "time", "number"].includes(entity.domain)) {
    throw new Error(t("entityBackup.unknownField", { key }));
  }
  const normalizedExpected = normalize(expected);

  const payload = await readBackupEntity(entity);
  const actual = normalize(payload?.value ?? payload?.state);
  if (!actual || !normalizedExpected) {
    throw new Error(t("entityBackup.invalidStatus", { name: entity.name }));
  }
  return actual === normalizedExpected;
}

export const verifyEntityBackupSelectState = verifyEntityBackupValue;

export async function verifyEntityBackupSwitchState(key, expected) {
  const entity = ENTITY_DEFS[key];
  if (!entity || entity.domain !== "switch") {
    throw new Error(t("entityBackup.unknownSwitch", { key }));
  }

  const payload = await readBackupEntity(entity);
  const actual = getEntityBackupSwitchState(payload);
  if (actual === null) {
    throw new Error(t("entityBackup.invalidStatus", { name: entity.name }));
  }
  return actual === Boolean(expected);
}
