import { state } from "../core/state.js";
import { renderModalShell } from "../core/modal-shell.js";
import { formatNumericState } from "../core/formatting.js";
import { escapeHtml } from "../core/html.js";
import { t } from "../i18n/index.js";
import { fetchWithTimeout } from "../core/browser-utils.js";
import { getBasePath } from "../core/url-path.js";

const SNAPSHOT_MAX_AGE_MS = 30000;

export async function fetchPowerHouseRequestSnapshot() {
  const response = await fetchWithTimeout(
    `${getBasePath()}/openquatt/power-house/snapshot`,
    { cache: "no-store", credentials: "same-origin" },
    8000,
    t("overview.phRequestSnapshotFailed"),
  );
  if (!response.ok) throw new Error(t("overview.phRequestSnapshotFailed"));
  const payload = await response.json();
  if (payload?.ok !== true) throw new Error(t("overview.phRequestSnapshotFailed"));
  return payload.available === true && payload.snapshot
    ? { status: "ready", snapshot: payload.snapshot, receivedAt: Date.now() }
    : { status: "unavailable", snapshot: null, receivedAt: Date.now() };
}

function formatSignedWatts(value) {
  if (!Number.isFinite(value)) return "—";
  const abs = formatNumericState(Math.abs(value), 0, "W");
  if (abs === "—") return "—";
  if (Math.abs(value) < 0.5) return abs;
  return `${value > 0 ? "+" : "−"}${abs}`;
}

function formatTemp(value) {
  return formatNumericState(value, 2, "°C");
}

function row(label, value, note = "", tone = "") {
  const toneClass = tone ? ` oq-phreq-row--${tone}` : "";
  return `
    <div class="oq-phreq-row${toneClass}">
      <div class="oq-phreq-row-main">
        <span class="oq-phreq-row-label">${escapeHtml(label)}</span>
        ${note ? `<span class="oq-phreq-row-note">${escapeHtml(note)}</span>` : ""}
      </div>
      <strong class="oq-phreq-row-value">${escapeHtml(value)}</strong>
    </div>
  `;
}

function section(title, copy, rowsMarkup) {
  return `
    <section class="oq-phreq-section">
      <div class="oq-phreq-section-head">
        <h3>${escapeHtml(title)}</h3>
        ${copy ? `<p>${escapeHtml(copy)}</p>` : ""}
      </div>
      <div class="oq-phreq-rows">
        ${rowsMarkup}
      </div>
    </section>
  `;
}

export function renderPowerHouseRequestModal() {
  const requestState = state.powerHouseRequestSnapshot || {};
  const snapshot = requestState.snapshot && typeof requestState.snapshot === "object" ? requestState.snapshot : null;
  const ageMs = snapshot && Number.isFinite(Number(snapshot.age_ms))
    ? Number(snapshot.age_ms) + Math.max(0, Date.now() - Number(requestState.receivedAt || 0))
    : Number.NaN;
  const stale = snapshot && (requestState.status === "error" || ageMs > SNAPSHOT_MAX_AGE_MS);
  const outside = snapshot?.outside_c ?? Number.NaN;
  const room = snapshot?.room_c ?? Number.NaN;
  const setpoint = snapshot?.setpoint_c ?? Number.NaN;
  const effectiveTarget = Number.isFinite(snapshot?.effective_target_c) && Number.isFinite(snapshot?.comfort_memory_c)
    ? snapshot.effective_target_c + snapshot.comfort_memory_c
    : Number.NaN;
  const roomError = Number.isFinite(effectiveTarget) && Number.isFinite(room) ? effectiveTarget - room : Number.NaN;
  const modelledBaseW = snapshot?.modelled_base_w ?? Number.NaN;
  const selectedFeedforwardW = snapshot?.selected_feedforward_w ?? Number.NaN;
  const roomFeedbackW = snapshot?.room_feedback_w ?? Number.NaN;
  const roomProportionalW = snapshot?.room_proportional_w ?? Number.NaN;
  const roomIntegratingW = snapshot?.room_integrating_w ?? Number.NaN;
  const adaptiveW = snapshot?.adaptive_w ?? Number.NaN;
  const composedW = snapshot?.composed_w ?? Number.NaN;
  const requestedW = snapshot?.requested_w ?? Number.NaN;
  const netAdjustmentW = Number.isFinite(composedW) && Number.isFinite(requestedW) ? requestedW - composedW : Number.NaN;
  const comfortMemory = snapshot?.comfort_memory_c ?? Number.NaN;
  const kp = snapshot?.kp_w_per_k ?? Number.NaN;
  const memoryMax = snapshot?.memory_max_c ?? Number.NaN;
  const belowBand = snapshot?.comfort_below_c ?? Number.NaN;
  const aboveBand = snapshot?.comfort_above_c ?? Number.NaN;
  const integratorPower = Number.isFinite(kp) && Number.isFinite(comfortMemory) ? kp * comfortMemory : Number.NaN;
  const warmupActive = snapshot?.warmup_active === true;

  let reactionHint = t("overview.phRequestReactionUnknown");
  const lowEdge = Number.isFinite(effectiveTarget) && Number.isFinite(belowBand) ? effectiveTarget - belowBand : Number.NaN;
  const highEdge = Number.isFinite(effectiveTarget) && Number.isFinite(aboveBand) ? effectiveTarget + aboveBand : Number.NaN;
  if (Number.isFinite(room) && Number.isFinite(lowEdge) && Number.isFinite(highEdge)) {
    if (room < lowEdge - 0.05) reactionHint = t("overview.phRequestReactionBelow");
    else if (room > highEdge + 0.05) reactionHint = t("overview.phRequestReactionAbove");
    else reactionHint = t("overview.phRequestReactionWithin");
  }

  const snapshotNote = !snapshot
    ? t(requestState.status === "loading" ? "overview.phRequestSnapshotLoading"
      : requestState.status === "error" ? "overview.phRequestSnapshotFailed" : "overview.phRequestSnapshotUnavailable")
    : stale
      ? t("overview.phRequestSnapshotStale")
      : t("overview.phRequestSnapshotAge", { age: formatNumericState(ageMs / 1000, 0, "s") });
  const snapshotRows = row(t("overview.phRequestSnapshotSample"), snapshot ? `#${snapshot.sample_id}` : "—", snapshotNote);
  const demandSource = snapshot?.demand_source === "external"
    ? t("overview.phRequestDemandSourceExternal")
    : snapshot?.demand_source === "model" ? t("overview.phRequestDemandSourceModel") : "—";
  const roomErrorText = Number.isFinite(roomError)
    ? `${roomError > 0 ? "+" : roomError < 0 ? "−" : ""}${formatNumericState(Math.abs(roomError), 2, "°C")}`
    : "—";

  const summaryRows = [
    row(t("overview.phRequestHouseNeed"), formatNumericState(modelledBaseW, 0, "W"), t("overview.phRequestHouseNeedNote")),
    row(t("overview.phRequestSelectedFeedforward"), formatNumericState(selectedFeedforwardW, 0, "W"), t("overview.phRequestSelectedFeedforwardNote")),
    row(t("overview.phRequestDemandSource"), demandSource),
    row(t("overview.phRequestCorrection"), formatSignedWatts(roomFeedbackW), t("overview.phRequestCorrectionNote"), Number.isFinite(roomFeedbackW) && Math.abs(roomFeedbackW) >= 1 ? (roomFeedbackW > 0 ? "warm" : "cool") : ""),
    row(t("overview.phRequestRoomProportionalPower"), formatSignedWatts(roomProportionalW), t("overview.phRequestRoomProportionalPowerNote"), Number.isFinite(roomProportionalW) && Math.abs(roomProportionalW) >= 1 ? (roomProportionalW > 0 ? "warm" : "cool") : ""),
    row(t("overview.phRequestRoomIntegratingPower"), formatSignedWatts(roomIntegratingW), t("overview.phRequestRoomIntegratingPowerNote"), Number.isFinite(roomIntegratingW) && Math.abs(roomIntegratingW) >= 1 ? (roomIntegratingW > 0 ? "warm" : "cool") : ""),
    row(t("overview.phRequestAdaptivePower"), formatSignedWatts(adaptiveW), t("overview.phRequestAdaptivePowerNote")),
  ].join("");

  const roomRows = [
    row(t("overview.tempRoom"), formatTemp(room)),
    row(t("overview.tempRoomSetpoint"), formatTemp(setpoint)),
    row(t("overview.phRequestEffectiveTarget"), formatTemp(effectiveTarget), t("overview.phRequestEffectiveTargetNote")),
    row(t("overview.phRequestRoomError"), roomErrorText, reactionHint),
  ].join("");

  const tuningRows = [
    row(t("overview.phRequestKp"), formatNumericState(kp, 0, "W/°C"), t("overview.phRequestKpNote")),
    row(t("overview.phRequestMemoryMax"), formatNumericState(memoryMax, 2, "°C"), t("overview.phRequestMemoryMaxNote")),
    row(t("overview.phRequestComfortBand"), (Number.isFinite(belowBand) || Number.isFinite(aboveBand)) ? `${formatNumericState(belowBand, 2, "°C")} / ${formatNumericState(aboveBand, 2, "°C")}` : "—", t("overview.phRequestComfortBandNote")),
    row(t("overview.phRequestComfortMemory"), formatNumericState(comfortMemory, 3, "°C"), t("overview.phRequestComfortMemoryNote")),
    row(t("overview.phRequestIntegratorPower"), formatSignedWatts(integratorPower), t("overview.phRequestIntegratorPowerNote")),
  ].join("");

  const warmupRows = [
    row(t("overview.phRequestWarmupActive"), snapshot ? (warmupActive ? t("common.yes") : t("common.no")) : "—"),
    row(t("overview.phRequestWarmupIntermediate"), formatTemp(snapshot?.warmup_intermediate_c)),
    row(t("overview.phRequestWarmupEffective"), formatTemp(snapshot?.effective_target_c)),
    row(t("overview.phRequestWarmupBoost"), formatNumericState(snapshot?.warmup_extra_w, 0, "W"), t("overview.phRequestWarmupBoostNote")),
  ].join("");

  const contextRows = [
    snapshotRows,
    row(t("overview.tempOutside"), formatTemp(outside), t("overview.phRequestOutsideNote")),
  ].join("");

  return renderModalShell({
    modalId: "system",
    titleId: "oq-ph-request-modal-title",
    kicker: t("overview.strategyPhTitle"),
    title: t("overview.phRequestDetailTitle"),
    copy: t("overview.phRequestDetailCopy"),
    closeAction: "close-system-modal",
    closeLabel: t("overview.phRequestDetailClose"),
    className: "oq-helper-modal--wide oq-helper-modal--scrollable oq-phreq-modal",
    actions: `
      <button class="oq-helper-button oq-helper-button--secondary" type="button" data-oq-action="close-system-modal">${escapeHtml(t("overview.phRequestDetailClose"))}</button>
    `,
    bodyMarkup: `
      <div class="oq-phreq">
        <div class="oq-phreq-equation" aria-label="${escapeHtml(t("overview.phRequestEquationAria"))}">
          <div class="oq-phreq-equation-term">
            <span class="oq-phreq-equation-label">${escapeHtml(t("overview.phRequestSelectedFeedforward"))}</span>
            <strong>${escapeHtml(formatNumericState(selectedFeedforwardW, 0, "W"))}</strong>
          </div>
          <span class="oq-phreq-equation-op" aria-hidden="true">+</span>
          <div class="oq-phreq-equation-term">
            <span class="oq-phreq-equation-label">${escapeHtml(t("overview.phRequestCorrection"))}</span>
            <strong>${escapeHtml(formatSignedWatts(roomFeedbackW))}</strong>
          </div>
          <span class="oq-phreq-equation-op" aria-hidden="true">+</span>
          <div class="oq-phreq-equation-term">
            <span class="oq-phreq-equation-label">${escapeHtml(t("overview.phRequestAdaptivePower"))}</span>
            <strong>${escapeHtml(formatSignedWatts(adaptiveW))}</strong>
          </div>
          <span class="oq-phreq-equation-op" aria-hidden="true">=</span>
          <div class="oq-phreq-equation-term oq-phreq-equation-term--result">
            <span class="oq-phreq-equation-label">${escapeHtml(t("overview.phRequestRawComposition"))}</span>
            <strong>${escapeHtml(formatNumericState(composedW, 0, "W"))}</strong>
          </div>
        </div>

        <div class="oq-phreq-equation" aria-label="${escapeHtml(t("overview.phRequestNetAdjustment"))}">
          <div class="oq-phreq-equation-term">
            <span class="oq-phreq-equation-label">${escapeHtml(t("overview.phRequestNetAdjustment"))}</span>
            <strong>${escapeHtml(formatSignedWatts(netAdjustmentW))}</strong>
          </div>
          <span class="oq-phreq-equation-op" aria-hidden="true">→</span>
          <div class="oq-phreq-equation-term oq-phreq-equation-term--result">
            <span class="oq-phreq-equation-label">${escapeHtml(t("overview.phRequestFinal"))}</span>
            <strong>${escapeHtml(formatNumericState(requestedW, 0, "W"))}</strong>
          </div>
        </div>

        ${section(t("overview.phRequestSummaryTitle"), t("overview.phRequestSummaryCopy"), summaryRows)}
        ${section(t("overview.phRequestRoomTitle"), t("overview.phRequestRoomCopy"), roomRows)}
        ${section(t("overview.phRequestTuningTitle"), t("overview.phRequestTuningCopy"), tuningRows)}
        ${section(t("overview.phRequestWarmupTitle"), t("overview.phRequestWarmupCopy"), warmupRows)}
        ${section(t("overview.phRequestContextTitle"), "", contextRows)}

        <p class="oq-phreq-footnote">${escapeHtml(t("overview.phRequestFootnote"))}</p>
      </div>
    `,
  });
}
