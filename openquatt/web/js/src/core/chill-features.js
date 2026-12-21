// Features a Chill controller reports in its telemetry ("fe", oq_chill_link::kFeature* bits).
export const CHILL_FEATURE_STARTUP_SOUND = 0x01;

// Whether a telemetry JSON text reports that the controller takes a startup sound.
export function chillTelemetryTakesStartupSound(text) {
  try {
    const raw = JSON.parse(String(text ?? "") || "{}");
    return Number.isInteger(raw?.fe) && (raw.fe & CHILL_FEATURE_STARTUP_SOUND) !== 0;
  } catch {
    return false;
  }
}
