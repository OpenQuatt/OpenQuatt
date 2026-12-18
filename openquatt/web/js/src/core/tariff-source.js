import { managedTariff } from "./tariff-contracts.js";
import { getEntityValue, hasEntity } from "./entity-store.js";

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
