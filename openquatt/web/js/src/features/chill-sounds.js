import { t } from "../i18n/index.js";

// Labels for the "Chill N opstartgeluid" options (the oq_chill_link::kStartupSounds keys).
const STARTUP_SOUND_LABELS = {
  "zoals op de controller": () => t("chillSound.controller"),
  "uit": () => t("chillSound.off"),
  "dansje": () => t("chillSound.dansje"),
  "oq chill": () => t("chillSound.oqChill"),
  "zigzag": () => t("chillSound.zigzag"),
  "bovenin": () => t("chillSound.bovenin"),
  "schommel": () => t("chillSound.schommel"),
  "raketje": () => t("chillSound.raketje"),
  "pingpong": () => t("chillSound.pingpong"),
  "trillertje": () => t("chillSound.trillertje"),
  "vraag en antwoord": () => t("chillSound.vraagAntwoord"),
  "wilhelm tell": () => t("chillSound.wilhelmTell"),
  "bergkoning": () => t("chillSound.bergkoning"),
  "ode an die freude": () => t("chillSound.odeFreude"),
  "the entertainer": () => t("chillSound.entertainer"),
  "westminster": () => t("chillSound.westminster"),
  "kleine nachtmusik": () => t("chillSound.nachtmusik"),
  "fur elise": () => t("chillSound.furElise"),
  "alla turca": () => t("chillSound.allaTurca"),
  "eigen melodie": () => t("chillSound.custom"),
};

// Whether a telemetry JSON text reports that the controller takes a startup sound (bit 0 of "fe").
export function chillTelemetryTakesStartupSound(text) {
  try {
    const raw = JSON.parse(String(text ?? "") || "{}");
    return Number.isInteger(raw?.fe) && (raw.fe & 0x01) !== 0;
  } catch {
    return false;
  }
}

export function isChillStartupSoundKey(key) {
  return /^chillStartupSound\d+$/.test(String(key || ""));
}

export function getChillStartupSoundLabel(option) {
  const label = STARTUP_SOUND_LABELS[option];
  return label ? label() : String(option ?? "");
}
