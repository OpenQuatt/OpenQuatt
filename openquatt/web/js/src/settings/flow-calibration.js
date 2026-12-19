import { escapeHtml } from "../core/html.js";
import { formatNumber, t } from "../i18n/index.js";
import { formatSettingsNumberValue } from "./controls.js";

export function getFlowCalibrationStep(status) {
  const match = /^RUNNING (\d{1,2})\/(\d{1,2}) \(iPWM (\d{1,4})\)$/.exec(status);
  if (!match) return null;
  const [step, total, ipwm] = match.slice(1).map(Number);
  return step > 0 && step <= total && ipwm <= 1000 ? { step, total, ipwm } : null;
}

function readPoints(value) {
  const entries = value.split(",").map(entry => /^\s*(\d{1,4})=(\d{1,9})\s*$/.exec(entry));
  if (entries.length < 2 || entries.length > 32 || entries.some(entry => !entry)) return [];
  const points = entries.map(([, ipwm, flow]) => ({ ipwm: Number(ipwm), flow: Number(flow) }));
  if (points[0].ipwm > 1000 || points.some((point, index) => index > 0 && point.ipwm >= points[index - 1].ipwm)) return [];
  return points;
}

function renderCurve(points) {
  const maxFlow = Math.max(...points.map(point => point.flow), 2);
  const magnitude = 10 ** Math.floor(Math.log10(maxFlow / 2));
  const half = Math.ceil(maxFlow / (2 * magnitude)) * magnitude;
  const top = 2 * half;
  const start = points[0].ipwm;
  const end = points.at(-1).ipwm;
  const coordinates = points.map(({ ipwm, flow }) => ({
    x: 100 * (start - ipwm) / (start - end),
    y: 100 * (1 - flow / top),
  }));
  const path = (coordinates, offset = 0) => coordinates.map(({ x, y }) =>
    `${x.toFixed(2)}% ${(y + offset).toFixed(2)}%`).join(", ");
  const fill = `polygon(${path(coordinates)}, 100% 100%, 0 100%)`;
  const lowerEdge = coordinates.slice().reverse();
  const line = `polygon(${path(coordinates, -0.75)}, ${path(lowerEdge, 0.75)})`;
  const ticks = points.length > 2 ? [start, points[Math.floor((points.length - 1) / 2)].ipwm, end] : [start, end];
  return `
    <div class="oq-flow-chart" aria-hidden="true">
      <span class="oq-flow-chart-unit">L/h</span>
      <div class="oq-flow-chart-scale">
        ${[top, half, 0].map(value => `<span>${escapeHtml(formatNumber(value))}</span>`).join("")}
      </div>
      <div class="oq-flow-chart-plot">
        <div class="oq-flow-chart-fill" style="clip-path:${fill}"></div>
        <div class="oq-flow-chart-line" style="clip-path:${line}"></div>
        ${coordinates.map(({ x, y }) => `<i style="left:${x.toFixed(2)}%;top:${y.toFixed(2)}%"></i>`).join("")}
      </div>
      <div class="oq-flow-chart-ticks">${ticks.map(ipwm => `<span>${ipwm}</span>`).join("")}</div>
      <span class="oq-flow-chart-input">iPWM</span>
    </div>
  `;
}

export function renderFlowCalibration({ status, label, step, running, cm100Ready, pointsText, detailsOpen, measured, remainingSeconds, estimate }) {
  const points = readPoints(pointsText);
  const estimateLph = estimate === "" || estimate == null ? NaN : Number(estimate);
  const saved = status === "DONE";
  const failed = /^(?:FAILED|REFUSED|ABORT)/.test(status);
  const activeStage = saved ? 2 : running ? 1 : 0;
  const steps = [t("settingsService.flowCalibrationPrepare"), t("settingsService.flowCalibrationMeasuring"), t("settingsService.flowCalibrationCurve")];
  const statusHeading = step
    ? t("settingsService.flowCalibrationRunningStep", step)
    : status === "IDLE"
      ? t(cm100Ready ? "settingsService.flowCalibrationReady" : "settingsService.phaseWaitCm100")
      : label;
  const instructions = status === "IDLE" && !cm100Ready
    ? t("settingsService.autotuneStartFirst")
    : t("settingsService.flowCalibrationConditions");
  const count = step ? step.step - 1 : 0;
  const resultTitle = points.length && (running || failed)
    ? t("settingsService.flowCalibrationPreviousCurve")
    : t("settingsService.flowCalibrationPoints");

  return `
    <div class="oq-flow-calibration" data-oq-commissioning-task="flow-calibration">
      <ol class="oq-flow-calibration-phases">
        ${steps.map((text, index) => `<li${index === activeStage ? ' aria-current="step"' : ""} ${index < activeStage ? 'class="is-done"' : ""}>${escapeHtml(text)}</li>`).join("")}
      </ol>
      <div class="oq-flow-calibration-layout">
        <div class="oq-flow-calibration-operation${failed ? " is-warning" : ""}">
          <div role="status"><h3>${escapeHtml(statusHeading)}</h3></div>
          ${step ? `
            <div class="oq-flow-calibration-progress" role="progressbar" aria-label="${escapeHtml(t("settingsService.flowCalibrationProgress"))}" aria-valuenow="${count}" aria-valuemax="${step.total}">
              ${Array.from({ length: step.total }, (_, index) => `<span class="${index < count ? "is-done" : index === count ? "is-active" : ""}"></span>`).join("")}
            </div>
          ` : ""}
          ${running && Number.isFinite(remainingSeconds) && remainingSeconds > 0 ? `
            <p>${escapeHtml(remainingSeconds < 60
              ? t("settingsService.flowCalibrationRemainingShort")
              : t("settingsService.flowCalibrationRemaining", { minutes: formatNumber(Math.ceil(remainingSeconds / 60)) }))}</p>
          ` : ""}
          ${running ? `
            <dl class="oq-flow-calibration-live">
              ${step ? `<div><dt>${escapeHtml(t("settingsService.flowCalibrationCommand"))}</dt><dd>${step.ipwm} <small>iPWM</small></dd></div>` : ""}
              <div><dt>${escapeHtml(t("settingsService.flowCalibrationMeasured"))}</dt><dd>${escapeHtml(measured)}</dd></div>
            </dl>
          ` : ""}
          ${running || status === "IDLE" ? `<p>${escapeHtml(instructions)}</p>` : ""}
        </div>
        <section class="oq-flow-calibration-result" aria-labelledby="oq-flow-calibration-result-title">
          <div class="oq-flow-calibration-result-head">
            <h3 id="oq-flow-calibration-result-title">${escapeHtml(resultTitle)}</h3>
            ${points.length && Number.isFinite(estimateLph) && estimateLph >= 0 ? `
              <dl class="oq-flow-calibration-estimate">
                <dt>${escapeHtml(t("settingsService.flowCalibrationEstimate"))}</dt>
                <dd>${escapeHtml(formatSettingsNumberValue(estimateLph, "L/h", 0))}</dd>
              </dl>
            ` : ""}
          </div>
          ${points.length ? `
            ${renderCurve(points)}
            <details class="oq-flow-calibration-details"${detailsOpen ? " open" : ""}>
              <summary data-oq-action="toggle-flow-calibration-points">${escapeHtml(t("settingsService.flowCalibrationPointDetails"))}</summary>
              <table class="oq-flow-calibration-table">
                <thead><tr><th scope="col">iPWM</th><th scope="col">${escapeHtml(t("settingsService.flowCalibrationMeasured"))} (L/h)</th></tr></thead>
                <tbody>${points.map(({ ipwm, flow }) => `<tr><th scope="row">${ipwm}</th><td>${escapeHtml(formatNumber(flow))}</td></tr>`).join("")}</tbody>
              </table>
            </details>
          ` : `<p class="oq-flow-calibration-empty">${escapeHtml(t("settingsService.flowCalibrationNoCurve"))}</p>`}
        </section>
      </div>
    </div>
  `;
}
