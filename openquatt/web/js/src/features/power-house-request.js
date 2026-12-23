import { getEntityNumericValue, getEntityStateText, hasEntity, isEntityActive } from "../core/app-shared.js";
import { renderModalShell } from "../core/modal-shell.js";
import { formatNumericState } from "../core/formatting.js";
import { escapeHtml } from "../core/html.js";
import { t } from "../i18n/index.js";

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
  const outside = getEntityNumericValue("outsideTempSelected");
  const room = getEntityNumericValue("roomTemp");
  const setpoint = getEntityNumericValue("roomSetpoint");
  const houseW = getEntityNumericValue("phouseHouse");
  const requestW = getEntityNumericValue("phouseReq");
  const strategyRequestW = getEntityNumericValue("strategyRequestedPower");
  const effectiveRequestW = Number.isFinite(requestW) ? requestW : strategyRequestW;

  const modelledBaseW = getEntityNumericValue("phouseModelledBase");
  const selectedFeedforwardW = getEntityNumericValue("phouseSelectedFeedforward");
  const roomFeedbackW = getEntityNumericValue("phouseRoomFeedback");
  const roomProportionalW = getEntityNumericValue("phouseRoomProportional");
  const roomIntegratingW = getEntityNumericValue("phouseRoomIntegrating");
  const adaptiveW = getEntityNumericValue("phouseAdaptive");
  const correctionW = roomFeedbackW;

  const comfortMemory = getEntityNumericValue("phComfortMemory");
  const effectiveTarget = Number.isFinite(setpoint) && Number.isFinite(comfortMemory) ? setpoint + comfortMemory : Number.NaN;
  const roomError = Number.isFinite(effectiveTarget) && Number.isFinite(room) ? effectiveTarget - room : Number.NaN;

  const kp = getEntityNumericValue("phKp");
  const memoryMax = getEntityNumericValue("phMemoryMaxC");
  const comfortBelow = getEntityNumericValue("phComfortBelow");
  const comfortAbove = getEntityNumericValue("phComfortAbove");
  const integratorPower = getEntityNumericValue("phIntegratorPower");

  const warmupActive = isEntityActive("warmupActive");
  const warmupBoost = getEntityNumericValue("warmupBoost");
  const warmupIntermediate = getEntityNumericValue("warmupIntermediateTarget");
  const warmupEffective = getEntityNumericValue("warmupEffectiveTarget");
  const warmupStatus = getEntityStateText("warmupStatus", "");

  const belowBand = Number.isFinite(comfortBelow) ? comfortBelow : Number.NaN;
  const aboveBand = Number.isFinite(comfortAbove) ? comfortAbove : Number.NaN;
  const lowEdge = Number.isFinite(effectiveTarget) && Number.isFinite(belowBand) ? effectiveTarget - belowBand : Number.NaN;
  const highEdge = Number.isFinite(effectiveTarget) && Number.isFinite(aboveBand) ? effectiveTarget + aboveBand : Number.NaN;

  let reactionHint = t("overview.phRequestReactionUnknown");
  if (Number.isFinite(room) && Number.isFinite(lowEdge) && Number.isFinite(highEdge)) {
    if (room < lowEdge - 0.05) reactionHint = t("overview.phRequestReactionBelow");
    else if (room > highEdge + 0.05) reactionHint = t("overview.phRequestReactionAbove");
    else reactionHint = t("overview.phRequestReactionWithin");
  }

  const hasMemory = hasEntity("phComfortMemory");
  const hasWarmup = hasEntity("warmupActive") || hasEntity("warmupBoost") || hasEntity("warmupEffectiveTarget");
  const hasTuning = hasEntity("phKp") || hasEntity("phMemoryMaxC") || hasEntity("phComfortBelow") || hasEntity("phComfortAbove");
  const hasRoomBreakdown = hasEntity("phouseRoomProportional") || hasEntity("phouseRoomIntegrating");

  const summaryRows = [
    row(t("overview.phRequestHouseNeed"), formatNumericState(houseW, 0, "W"), t("overview.phRequestHouseNeedNote")),
    row(t("overview.phRequestSelectedFeedforward"), formatNumericState(selectedFeedforwardW, 0, "W"), t("overview.phRequestSelectedFeedforwardNote")),
    hasRoomBreakdown && hasEntity("phouseRoomProportional")
      ? row(t("overview.phRequestRoomProportionalPower"), formatSignedWatts(roomProportionalW), t("overview.phRequestRoomProportionalPowerNote"), Number.isFinite(roomProportionalW) && Math.abs(roomProportionalW) >= 1 ? (roomProportionalW > 0 ? "warm" : "cool") : "")
      : "",
    hasRoomBreakdown && hasEntity("phouseRoomIntegrating")
      ? row(t("overview.phRequestRoomIntegratingPower"), formatSignedWatts(roomIntegratingW), t("overview.phRequestRoomIntegratingPowerNote"), Number.isFinite(roomIntegratingW) && Math.abs(roomIntegratingW) >= 1 ? (roomIntegratingW > 0 ? "warm" : "cool") : "")
      : "",
    hasEntity("phouseAdaptive")
      ? row(t("overview.phRequestAdaptivePower"), formatSignedWatts(adaptiveW), t("overview.phRequestAdaptivePowerNote"))
      : "",
    row(t("overview.phRequestFinal"), formatNumericState(effectiveRequestW, 0, "W"), t("overview.phRequestFinalNote"), "total"),
  ].join("");

  const roomRows = [
    row(t("overview.tempRoom"), formatTemp(room)),
    row(t("overview.tempRoomSetpoint"), formatTemp(setpoint)),
    row(t("overview.phRequestEffectiveTarget"), formatTemp(effectiveTarget), hasMemory ? t("overview.phRequestEffectiveTargetNote") : t("overview.phRequestEffectiveTargetNoMemory")),
    row(t("overview.phRequestRoomError"), Number.isFinite(roomError) ? formatSignedWatts(roomError * 1000) /* placeholder replaced below */ : "—", t("overview.phRequestRoomErrorNote")),
  ].join("");

  // replace the placeholder row with temperature-formatted error
  const roomErrorText = Number.isFinite(roomError)
    ? `${roomError > 0 ? "+" : roomError < 0 ? "−" : ""}${formatNumericState(Math.abs(roomError), 2, "°C")}`
    : "—";
  const roomRowsFixed = [
    row(t("overview.tempRoom"), formatTemp(room)),
    row(t("overview.tempRoomSetpoint"), formatTemp(setpoint)),
    row(t("overview.phRequestEffectiveTarget"), formatTemp(effectiveTarget), hasMemory ? t("overview.phRequestEffectiveTargetNote") : t("overview.phRequestEffectiveTargetNoMemory")),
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
    row(t("overview.phRequestWarmupActive"), warmupActive ? t("common.yes") : t("common.no"), warmupStatus || ""),
    row(t("overview.phRequestWarmupIntermediate"), formatTemp(warmupIntermediate)),
    row(t("overview.phRequestWarmupEffective"), formatTemp(warmupEffective)),
    row(t("overview.phRequestWarmupBoost"), formatNumericState(warmupBoost, 2, "°C"), t("overview.phRequestWarmupBoostNote")),
  ].join("");

  const contextRows = [
    row(t("overview.tempOutside"), formatTemp(outside), t("overview.phRequestOutsideNote")),
    hasEntity("phouseModelledBase") ? row(t("overview.phRequestModelledBase"), formatNumericState(modelledBaseW, 0, "W"), t("overview.phRequestModelledBaseNote")) : "",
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
            <strong>${escapeHtml(formatSignedWatts(correctionW))}</strong>
          </div>
          <span class="oq-phreq-equation-op" aria-hidden="true">+</span>
          <div class="oq-phreq-equation-term">
            <span class="oq-phreq-equation-label">${escapeHtml(t("overview.phRequestAdaptivePower"))}</span>
            <strong>${escapeHtml(formatSignedWatts(adaptiveW))}</strong>
          </div>
          <span class="oq-phreq-equation-op" aria-hidden="true">→</span>
          <div class="oq-phreq-equation-term oq-phreq-equation-term--result">
            <span class="oq-phreq-equation-label">${escapeHtml(t("overview.phRequestFinal"))}</span>
            <strong>${escapeHtml(formatNumericState(effectiveRequestW, 0, "W"))}</strong>
          </div>
        </div>

        ${section(t("overview.phRequestSummaryTitle"), t("overview.phRequestSummaryCopy"), summaryRows)}
        ${section(t("overview.phRequestRoomTitle"), t("overview.phRequestRoomCopy"), roomRowsFixed)}
        ${hasTuning ? section(t("overview.phRequestTuningTitle"), t("overview.phRequestTuningCopy"), tuningRows) : ""}
        ${hasWarmup ? section(t("overview.phRequestWarmupTitle"), t("overview.phRequestWarmupCopy"), warmupRows) : ""}
        ${section(t("overview.phRequestContextTitle"), "", contextRows)}

        <p class="oq-phreq-footnote">${escapeHtml(t("overview.phRequestFootnote"))}</p>
      </div>
    `,
  });
}
