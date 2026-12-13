import { formatNumber } from "../i18n/index.js";

// Display only: inputs, entity values and transport payloads stay locale-independent.
export function formatNumericState(value, decimals, unit = "", trimZeros = false) {
  const numeric = Number(value);
  if (value == null || value === "" || !Number.isFinite(numeric)) return "—";
  const maximumFractionDigits = Math.max(0, decimals);
  const number = formatNumber(numeric, { minimumFractionDigits: trimZeros ? 0 : maximumFractionDigits, maximumFractionDigits });
  return unit ? `${number} ${String(unit).trim()}` : number;
}

// A raw sensor state includes the controller's original display precision.
export const formatWireReading = (text) =>
  text.replace(/^-?\d+(?:\.(\d+))?(?=$| [^\d])/, (value, fraction) =>
    formatNumericState(value, fraction?.length ?? 0));

export function formatDurationFromMinutes(totalMinutes) {
  if (!Number.isFinite(totalMinutes) || totalMinutes < 0) {
    return "—";
  }
  const wholeMinutes = Math.floor(totalMinutes);
  const days = Math.floor(wholeMinutes / 1440);
  const hours = Math.floor((wholeMinutes % 1440) / 60);
  const minutes = wholeMinutes % 60;
  if (days > 0) {
    return `${days}d ${hours}u`;
  }
  if (hours > 0) {
    return `${hours}u ${minutes}m`;
  }
  return `${minutes}m`;
}
