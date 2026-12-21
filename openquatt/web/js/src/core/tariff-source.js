import { managedTariff } from "./tariff-contracts.js";
import { getEntityValue, hasEntity, parseLooseNumber } from "./entity-store.js";
import { state } from "./state.js";

export function isTariffSelectionField(key) {
  return key === "electricityTariffSource" || key === "gasTariffSource" || key === "electricityFixedPlan";
}

export function tariffSource(carrier) {
  const row = managedTariff(carrier);
  if (row !== undefined) return !row ? "Off" : row.mode === "dynamic" ? "Dynamic" : "Fixed";
  const key = carrier === "electricity" ? "electricityTariffSource" : "gasTariffSource";
  if (hasEntity(key)) {
    const source = getEntityValue(key);
    return source === "Fixed" || source === "Dynamic" ? source : "Off";
  }
  // Existing fixed-only firmware and older test builds.
  const suffix = carrier === "electricity" ? "ElectricityEnabled" : "GasEnabled";
  if (getEntityValue(`dynamic${suffix}`) === true) return "Dynamic";
  return getEntityValue(`fixed${suffix}`) === true ? "Fixed" : "Off";
}

export function legacyTariffRate(carrier) {
  const value = key => parseLooseNumber(state.entities[key]?.value ?? state.entities[key]?.state);
  const price = (key, min = -25, max = 25) => {
    const number = value(key);
    return number >= min && number <= max ? Math.round(number * 1e6) : null;
  };
  const source = tariffSource(carrier);
  if (source === "Dynamic") {
    const fee = price(carrier + "PurchaseFee", 0, carrier === "gas" ? 2 : 1);
    return fee === null ? null : { mode: "dynamic", fee_micros: fee };
  }
  if (source !== "Fixed") return null;
  const normal = price(carrier + "FixedTariff");
  if (normal === null) return null;
  const mode = carrier === "electricity" ? getEntityValue("electricityFixedPlan") : "";
  if (mode !== "Dual rate daily" && mode !== "Dual rate NL") return { price_micros: normal };
  const off = price("electricityOffPeakTariff");
  const start = value("electricityOffPeakStart"), end = value("electricityOffPeakEnd");
  if (off === null || start === end || ![start, end].every(hour => Number.isInteger(hour) && hour >= 0 && hour < 24)) return null;
  return { mode: mode === "Dual rate NL" ? "nl" : "daily", normal_micros: normal, off_micros: off,
    off_start: start, off_end: end };
}
