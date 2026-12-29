import { CHILL_LINK_STATES } from "./config.js";
import { getEntityValue, hasEntity } from "./entity-store.js";
import { t } from "../i18n/index.js";

export function getChillPeerId(panel) {
  const id = String(getEntityValue(panel.keys.peerId) ?? "").toLowerCase().replace(/[:-]/g, "").trim();
  return /^[0-9a-f]{12}$/.test(id) ? id : "";
}

export function isChillSlotPaired(panel) {
  return Boolean(getChillPeerId(panel));
}

export function getChillLinkState(panel) {
  const value = String(getEntityValue(panel.keys.linkState) ?? "");
  return CHILL_LINK_STATES.includes(value) ? value : "";
}

export function getChillUnitLabel(panel) {
  const label = hasEntity(panel.keys.label) ? String(getEntityValue(panel.keys.label) ?? "").trim() : "";
  return label || t("chillView.unitTitle", { n: panel.slot });
}
