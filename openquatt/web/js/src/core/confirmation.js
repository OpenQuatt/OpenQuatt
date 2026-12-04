import { t } from "../i18n/index.js";
import { captureFocusIdentity, findFocusOrigin, renderConfirmationModal } from "./modal-shell.js";
import { render } from "./render-scheduler.js";
import { state } from "./state.js";
import { normalizeBasePath } from "./url-path.js";

const overlaySelector = '[data-oq-modal="confirmation"]';
let pending = null;

function currentSurface() {
  return [state.root, state.nativeOpen, normalizeBasePath(typeof window === "undefined" ? "" : window.location?.pathname),
    state.appView, state.settingsGroup,
    state.learningPanel, state.systemModal, state.settingsStoragePage, state.updateModalOpen,
    state.quickStartModalOpen, state.deviceReconnectMode];
}

function hasSameSurface(request) {
  return currentSurface().every((value, index) => value === request.surface[index]);
}

export function requestConfirmation(model, launcher = null) {
  if (!state.root || state.nativeOpen || state.deviceReconnectMode || pending) return Promise.resolve(false);

  const active = launcher || (typeof document !== "undefined" ? document.activeElement : null);
  return new Promise((resolve) => {
    pending = { model, resolve, surface: currentSurface(), origin: captureFocusIdentity(active) };
    render();
  });
}

export function resolveConfirmation(confirmed) {
  if (!pending) return false;
  const request = pending;
  pending = null;
  const sameSurface = hasSameSurface(request);
  render();
  if (sameSurface) findFocusOrigin(state.root, request.origin)?.focus({ preventScroll: true });
  request.resolve(confirmed === true && sameSurface);
  return true;
}

export function renderPendingConfirmation() {
  if (!pending) return "";
  if (!hasSameSurface(pending)) {
    const { resolve } = pending;
    pending = null;
    resolve(false);
    return "";
  }
  return renderConfirmationModal({
    id: "confirmation",
    titleId: "oq-pending-confirmation-title",
    ...pending.model,
    kicker: pending.model.kicker || t("system.factoryKicker"),
    cancelAction: "cancel-app-confirmation",
    confirmAction: "accept-app-confirmation",
  });
}

export function syncPendingConfirmationFocus(root) {
  const overlay = root.querySelector(overlaySelector);
  if (!overlay) return;

  // The dialog is appended after the existing surface so its focus and keyboard
  // navigation stay isolated even when it opens over another OpenQuatt dialog.
  for (const child of root.children) {
    if (child !== overlay) child.inert = true;
  }
  if (!overlay.contains(document.activeElement)) {
    overlay.querySelector("[data-oq-confirm-cancel]")?.focus({ preventScroll: true });
  }
}

export function handleConfirmationClick(event) {
  const overlay = event.target.closest?.(overlaySelector);
  if (!overlay) return false;
  const action = event.target.closest("[data-oq-action]")?.dataset.oqAction;
  if (action === "accept-app-confirmation") resolveConfirmation(true);
  else if (action === "cancel-app-confirmation" || event.target === overlay) resolveConfirmation(false);
  return true;
}

export function handleConfirmationKeyDown(event) {
  if (event.defaultPrevented || (event.key !== "Escape" && event.key !== "Tab")) return false;
  const dialog = event.target.closest?.("[data-oq-confirmation]");
  if (!dialog) return false;

  if (event.key === "Escape") {
    event.preventDefault();
    dialog.querySelector("[data-oq-confirm-cancel]:not(:disabled)")?.click();
    return true;
  }

  const buttons = [...dialog.querySelectorAll("button:not(:disabled)")];
  const first = buttons[0];
  const last = buttons.at(-1);
  if ((event.shiftKey && event.target === first) || (!event.shiftKey && event.target === last)) {
    event.preventDefault();
    (event.shiftKey ? last : first)?.focus();
    return true;
  }
  return false;
}
