import { t } from "../i18n/index.js";

export const SETTINGS_BACKUP_MIN_SCHEMA_VERSION = 1;

export const SETTINGS_BACKUP_MQTT_INPUT_KEYS = Object.freeze([
  "cooling_dew_point",
  "outside_temperature",
  "room_temperature",
  "room_setpoint",
  "heating_curve_modifier",
  "heating_enable",
  "cooling_enable",
]);

export const SETTINGS_BACKUP_MQTT_RETAINED_KEYS = Object.freeze([
  "room_setpoint",
  "heating_enable",
  "cooling_enable",
]);

const SETTINGS_BACKUP_MQTT_SOURCE_KEYS = new Set([
  "coolingDewPointSource",
  "outsideTempSource",
  "roomTempSource",
  "roomSetpointSource",
  "heatingCurveModifierSource",
  "heatingEnableSource",
  "coolingEnableSource",
]);

function isObject(value) {
  return Boolean(value) && typeof value === "object" && !Array.isArray(value);
}

function pickBooleanMap(source, keys, fallback = false) {
  const values = isObject(source) ? source : {};
  return Object.fromEntries(keys.map((key) => [key, Object.prototype.hasOwnProperty.call(values, key)
    ? values[key] === true || String(values[key]).toLowerCase() === "true"
    : fallback]));
}

export function buildSettingsBackupMqttConfig(status) {
  if (!isObject(status)) {
    return null;
  }

  const port = Number(status.port || 1883);
  return {
    enabled: status.enabled === true,
    broker: String(status.broker || "").trim(),
    port: Number.isInteger(port) && port >= 1 && port <= 65535 ? port : 1883,
    username: String(status.username || "").trim(),
    password_was_set: status.password_set === true,
    input_enabled: pickBooleanMap(status.input_enabled, SETTINGS_BACKUP_MQTT_INPUT_KEYS, true),
    input_accept_retained: pickBooleanMap(status.input_accept_retained, SETTINGS_BACKUP_MQTT_RETAINED_KEYS, true),
  };
}

export function normalizeSettingsBackupMqttConfig(value) {
  if (value === null || value === undefined) {
    return null;
  }
  if (!isObject(value)) {
    throw new Error(t("settingsBackup.invalidMqttConfig"));
  }

  const broker = String(value.broker || "").trim();
  const username = String(value.username || "").trim();
  const port = Number(value.port);
  const enabled = value.enabled === true;
  if (!Number.isInteger(port) || port < 1 || port > 65535) {
    throw new Error(t("settingsBackup.invalidMqttPort"));
  }
  if (broker.length > 64 || (enabled && !broker)) {
    throw new Error(t("settingsBackup.invalidMqttBroker"));
  }
  if (username.length > 64) {
    throw new Error(t("settingsBackup.invalidMqttUsername"));
  }

  return {
    enabled,
    broker,
    port,
    username,
    password_was_set: value.password_was_set === true,
    input_enabled: pickBooleanMap(value.input_enabled, SETTINGS_BACKUP_MQTT_INPUT_KEYS, true),
    input_accept_retained: pickBooleanMap(value.input_accept_retained, SETTINGS_BACKUP_MQTT_RETAINED_KEYS, true),
  };
}

export function settingsBackupMqttNeedsPassword(mqtt) {
  return Boolean(mqtt?.password_was_set);
}

// Backups from before the R2 run-on setting existed describe a relay without run-on. Restoring their
// function must not inherit the controller's current run-on, so an absent run-on mode means Disabled.
export function migrateLegacySettingsBackupSettings(settings) {
  const installation = settings?.installation;
  const compressor = settings?.compressor;
  const restoreRelay = isObject(installation) && Object.hasOwn(installation, "auxRelayFunction")
    && !Object.hasOwn(installation, "auxRunOnMode");
  const scopes = {};
  if (isObject(compressor)) {
    for (const hp of ["hp1", "hp2"]) {
      if (Object.hasOwn(compressor, `${hp}ExcludeMinHz`) && Object.hasOwn(compressor, `${hp}ExcludeMaxHz`)
          && !Object.hasOwn(compressor, `${hp}ExcludeScope`)) {
        scopes[`${hp}ExcludeScope`] = "Always";
      }
    }
  }
  const migratedTariffs = {};
  if (isObject(settings?.powerHouse)) {
    for (const [from, to] of [
      ["heatSourceElectricitySource", "electricityTariffSource"],
      ["heatSourceElectricityTariff", "electricityFixedTariff"],
      ["heatSourceElectricityExtras", "electricityContractExtras"],
      ["heatSourceGasTariff", "gasFixedTariff"],
    ]) {
      if (Object.hasOwn(settings.powerHouse, from)) migratedTariffs[to] = settings.powerHouse[from];
    }
  }
  return {
    ...settings,
    ...(restoreRelay ? { installation: { ...installation, auxRunOnMode: "Disabled" } } : {}),
    ...(Object.keys(scopes).length ? { compressor: { ...compressor, ...scopes } } : {}),
    ...(Object.keys(migratedTariffs).length ? { tariffs: { ...migratedTariffs, ...settings.tariffs } } : {}),
  };
}

export function normalizeSettingsBackupOduProfiles(value) {
  if (value === null || value === undefined) return {};
  if (!isObject(value)) throw new Error(t("settingsBackup.invalidOduSettings"));
  const profiles = {};
  for (const hpKey of ["hp1", "hp2"]) {
    if (!Object.prototype.hasOwnProperty.call(value, hpKey)) continue;
    const profile = value[hpKey];
    const variant = profile?.variant;
    const controlBoardItem = profile?.control_board_item;
    const mode = profile?.mode;
    const startTemperatureC = profile?.start_temperature_c;
    const stopDeltaC = profile?.stop_delta_c;
    if (!isObject(profile)
        || !Number.isInteger(variant) || variant < 1 || variant > 4
        || !Number.isInteger(controlBoardItem) || controlBoardItem < 1 || controlBoardItem > 0xFFFF
        || !Number.isInteger(mode) || mode < 0 || mode > 3
        || !Number.isInteger(startTemperatureC) || startTemperatureC < -30 || startTemperatureC > 30
        || !Number.isInteger(stopDeltaC) || stopDeltaC < 0 || stopDeltaC > 30
        || typeof profile.auto_reapply !== "boolean") {
      throw new Error(t("settingsBackup.invalidOduProfile", { hp: hpKey.toUpperCase() }));
    }
    profiles[hpKey] = {
      variant,
      control_board_item: controlBoardItem,
      mode,
      start_temperature_c: startTemperatureC,
      stop_delta_c: stopDeltaC,
      auto_reapply: profile.auto_reapply === true,
    };
  }
  return profiles;
}

export function isSettingsBackupMqttSourceSelection(key, value) {
  return SETTINGS_BACKUP_MQTT_SOURCE_KEYS.has(key) && /\bMQTT\b/i.test(String(value || ""));
}

export function collectUnknownSettingsBackupItems(settings, sections) {
  const knownSections = new Map((sections || []).map((section) => [section.id, new Set(section.keys || [])]));
  const unknown = [];
  Object.entries(isObject(settings) ? settings : {}).forEach(([sectionId, values]) => {
    const knownKeys = knownSections.get(sectionId);
    if (!knownKeys) {
      if (isObject(values)) {
        Object.keys(values).forEach((key) => unknown.push({ section: sectionId, key }));
      } else {
        unknown.push({ section: sectionId, key: sectionId });
      }
      return;
    }
    if (!isObject(values)) {
      return;
    }
    Object.keys(values).forEach((key) => {
      if (!knownKeys.has(key)) {
        unknown.push({ section: sectionId, key });
      }
    });
  });
  return unknown;
}
