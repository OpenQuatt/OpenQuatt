import { invalidateWeatherForecast } from "./weather-forecast.js";
import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { downloadJsonFile, fetchWithTimeout } from "../core/browser-utils.js";
import { requestConfirmation } from "../core/confirmation.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { patchLearningDom } from "../core/view-patch-controls.js";
import { getBasePath } from "../core/url-path.js";
import { weatherForecastIsCurrent } from "../core/weather-forecast.js";
import { CAPACITY_SUPPLY_CHOICES, HOUSE_LEARNING_SERIES, rememberHiddenHouseLearningSeries, rememberHouseCapacitySupply } from "../core/house-learning-chart-preferences.js";
import { normalizeHouseLearningExport } from "../settings/house-learning-chart.js";
import { normalizeHouseCapacity } from "../settings/house-learning-capacity.js";
import { patchForecastProgress } from "../settings/forecast-progress.js";
import { t } from "../i18n/index.js";

export const HOUSE_LEARNING_STATUS_INTERVAL_MS = 10000;

const numberOrNull = (value) => value === null || value === undefined || value === "" || !Number.isFinite(Number(value))
  ? null
  : Number(value);
const countOrNull = (value) => {
  if (typeof value !== "number" && typeof value !== "string") return null;
  if (typeof value === "string" && !value.trim()) return null;
  const number = numberOrNull(value);
  return number != null && Number.isInteger(number) && number >= 0 ? number : null;
};
const stringList = (value) => Array.isArray(value)
  ? value.filter((item) => typeof item === "string" && item.trim()).map((item) => item.trim()).slice(0, 24)
  : [];
const localizedMessage = (translationKey, vars = {}) => ({ translationKey, vars });
const translatedError = (translationKey) => Object.assign(new Error(t(translationKey)), { translationKey });
const errorDetail = (error, timeoutToken, timeoutKey) => error?.translationKey
  ? localizedMessage(error.translationKey)
  : error?.message === timeoutToken
  ? localizedMessage(timeoutKey)
  : error?.message || String(error);
const collectionPhase = (collection, prefix) => {
  const keys = ["active", "elapsed_s", "target_s", "intervals"].map((suffix) => `${prefix}_${suffix}`);
  if (prefix === "batch") keys.push("batch_gap_pending", "batch_restore_pending", "batch_resume_status");
  if (!keys.some((key) => Object.hasOwn(collection, key))) return null;
  return {
    active: collection[`${prefix}_active`] === true,
    ...(prefix === "batch" ? { gapPending: collection.batch_gap_pending === true } : {}),
    ...(prefix === "batch" && Object.hasOwn(collection, "batch_resume_status") ? {
      restorePending: collection.batch_restore_pending === true,
      resumeStatus: typeof collection.batch_resume_status === "string" ? collection.batch_resume_status : "unknown",
      missingEnergyUncertaintyWh: numberOrNull(collection.batch_missing_energy_uncertainty_wh),
    } : {}),
    ...(prefix === "batch" && Object.hasOwn(collection, "batch_resume_reason") ? {
      resumeReason: typeof collection.batch_resume_reason === "string" ? collection.batch_resume_reason : "unknown",
    } : {}),
    ...(prefix === "batch" && Object.hasOwn(collection, "batch_source_status") ? {
      sourceStatus: typeof collection.batch_source_status === "string" ? collection.batch_source_status : "unknown",
    } : {}),
    ...(prefix === "batch" && Object.hasOwn(collection, "batch_missing_energy_budget_wh") ? {
      missingEnergyBudgetWh: numberOrNull(collection.batch_missing_energy_budget_wh),
    } : {}),
    ...(prefix === "batch" && Object.hasOwn(collection, "batch_budget_scope") ? {
      budgetScope: collection.batch_budget_scope === "model_advice_only" ? "model_advice_only" : "unknown",
    } : {}),
    elapsedSeconds: numberOrNull(collection[`${prefix}_elapsed_s`]),
    targetSeconds: numberOrNull(collection[`${prefix}_target_s`]),
    intervals: numberOrNull(collection[`${prefix}_intervals`]),
  };
};

const SHADOW_REASONS = new Set([
  "ready", "inactive", "startup", "warmup_active", "external_override", "stale_frame", "source_changed",
  "settings_changed", "service_or_ota", "reset_pending", "invalid_inputs", "batch_not_ready", "context_mismatch",
  "outside_range", "invalid_candidate",
]);

function normalizeHouseLearningShadow(payload, requestStartedAt) {
  if (payload.shadow_expired === true) return { available: false, reason: "stale_frame" };
  if (!Object.hasOwn(payload, "shadow")) return null;
  const value = payload.shadow;
  const invalid = { available: false, reason: "invalid_inputs" };
  if (!value || value.schema !== 1 || value.semantics !== "one_step_from_observed_state"
      || value.scope !== "base_before_start_stop_dispatch" || value.source !== "actual" || value.state_origin !== "live_pre_tick"
      || value.run_id !== null || value.auto_apply_allowed !== false || payload.auto_apply_allowed !== false
      || typeof value.available !== "boolean" || !SHADOW_REASONS.has(value.reason)
      || value.available !== (value.reason === "ready") || !Number.isSafeInteger(value.tick_ms) || value.tick_ms < 0
      || !Number.isInteger(value.context_revision) || value.context_revision < 0) return invalid;
  const { manual_w: manualW, candidate_w: candidateW, delta_w: deltaW } = value;
  const matchingFrame = value.tick_ms > 0 && value.context_revision > 0 && value.context_revision === payload.context_revision;
  if (!value.available) return [manualW, candidateW, deltaW].every(item => item === null)
    ? { available: false, reason: value.reason, ...(value.reason === "outside_range" && matchingFrame ? { lineEstimate: true } : {}) }
    : invalid;
  const ttl = payload.shadow_ttl_ms;
  if (!Number.isInteger(ttl) || ttl <= 0 || ttl > 30000 || !matchingFrame
      || ![manualW, candidateW, deltaW].every(Number.isFinite) || manualW < 0 || candidateW < 0
      || Math.abs(candidateW - manualW - deltaW) > Math.max(0.01, Math.abs(manualW) * 0.00001, Math.abs(candidateW) * 0.00001)) return invalid;
  return { available: true, reason: "ready", manualW, candidateW, deltaW, expiresAt: requestStartedAt + ttl };
}

export function normalizeHouseLearningStatus(payload = {}, requestStartedAt = performance.now()) {
  if (Number(payload.schema) !== 1 || payload.mode !== "passive") throw translatedError("houseLearning.errors.unknownStatusFormat");
  const source = (key) => {
    const item = payload.sources?.[key];
    return item && typeof item === "object"
      ? { route: String(item.route || "unknown"), valid: item.valid === true }
      : { route: "unknown", valid: false };
  };
  const fit = payload.batch_fit;
  const counts = fit && ["train_segments", "holdout_segments", "train_days", "holdout_days"].map(key => fit[key]);
  const validCounts = fit?.metadata_prepared === true
    && counts?.every(value => Number.isInteger(value) && value >= 0 && value <= 128)
    && fit.train_days <= fit.train_segments && fit.holdout_days <= fit.holdout_segments
    && fit.train_segments + fit.holdout_segments <= payload.records;
  const ranges = fit && ["train_p10_c", "train_p90_c", "train_min_c", "train_max_c"].map(key => fit[key]);
  const validRanges = ranges?.every(value => value === null || Number.isFinite(value))
    && (ranges.every(value => value === null)
      || ranges.every(Number.isFinite) && fit.train_min_c <= fit.train_p10_c
        && fit.train_p10_c <= fit.train_p90_c && fit.train_p90_c <= fit.train_max_c);
  const check = payload.batch_check;
  const proposal = payload.manual_line_proposal;
  const validCheck = validCounts && validRanges && fit.holdout_days >= 1 && typeof check?.passed === "boolean"
    && [check.min_c, check.max_c, check.min_spread_c, check.error_w, check.error_limit_w].every(Number.isFinite)
    && check.min_c <= check.max_c && check.min_spread_c > 0 && check.error_w >= 0 && check.error_limit_w >= 0;
  const preview = payload.batch_preview;
  const validPreview = preview && [preview.segments, preview.days].every(value => Number.isInteger(value) && value >= 0 && value <= 128)
    && preview.days <= preview.segments && preview.segments <= payload.records
    && [preview.h, preview.t0, preview.min_c, preview.max_c].every(value => value === null || Number.isFinite(value))
    && ((preview.h === null && preview.t0 === null)
      || preview.h > 0 && preview.t0 !== null && preview.days >= 6 && preview.segments >= 6)
    && ((preview.min_c === null && preview.max_c === null && preview.segments === 0)
      || preview.min_c !== null && preview.max_c !== null && preview.min_c <= preview.max_c);
  return {
    enabled: payload.enabled === true,
    heatingCapacity: normalizeHouseCapacity(payload.heating_capacity),
    shadow: normalizeHouseLearningShadow(payload, requestStartedAt),
    controlMode: numberOrNull(payload.control_mode),
    storageReady: payload.storage_ready === true,
    status: String(payload.status || "unknown"),
    batchStatus: String(payload.batch_status || "unknown"),
    sourceStatus: String(payload.source_status || "unknown"),
    modelValidationStatus: String(payload.model_validation_status || "unknown"),
    journalStatus: String(payload.journal_status || "unknown"),
    invalidReasons: stringList(payload.invalid_reasons),
    records: Math.max(0, Math.trunc(numberOrNull(payload.records) || 0)),
    dailyRecordCount: countOrNull(payload.daily_record_count),
    legacyRecordCount: countOrNull(payload.legacy_record_count),
    referenceRoomC: typeof payload.reference_room_c === "number" ? numberOrNull(payload.reference_room_c) : null,
    batchAdviceReady: payload.batch_advice_ready === true,
    batchFit: validCounts && validRanges ? {
      trainCount: fit.train_segments, checkCount: fit.holdout_segments,
      trainDays: fit.train_days, checkDays: fit.holdout_days,
      p10: fit.train_p10_c, p90: fit.train_p90_c, minC: fit.train_min_c, maxC: fit.train_max_c, ...(Object.hasOwn(fit, "cov_00") ? { cov00: numberOrNull(fit.cov_00), cov01: numberOrNull(fit.cov_01), cov11: numberOrNull(fit.cov_11) } : {}),
    } : null,
    manualLineRestore: typeof payload.manual_line_restore === "boolean" ? payload.manual_line_restore : null,
    manualLineRetesting: typeof payload.manual_line_retesting === "boolean" ? payload.manual_line_retesting : null,
    manualLineProposal: proposal === undefined ? undefined
      : proposal && [proposal.cold_c, proposal.rated_w, proposal.cutoff_c].every(Number.isFinite)
        && proposal.rated_w > 0 && proposal.cutoff_c > proposal.cold_c
        ? { coldC: proposal.cold_c, ratedW: proposal.rated_w, zeroC: proposal.cutoff_c } : null,
    batchCheck: validCheck ? {
      passed: check.passed, minC: check.min_c, maxC: check.max_c, minSpreadC: check.min_spread_c,
      errorW: check.error_w, errorLimitW: check.error_limit_w,
    } : null,
    // Undefined means older firmware. Null means a present but unusable preview.
    batchPreview: Object.hasOwn(payload, "batch_preview") ? validPreview ? {
      h: preview.h, t0: preview.t0, count: preview.segments, days: preview.days,
      minC: preview.min_c, maxC: preview.max_c,
      ...(Object.hasOwn(preview, "cov_00") ? { cov00: numberOrNull(preview.cov_00), cov01: numberOrNull(preview.cov_01), cov11: numberOrNull(preview.cov_11) } : {}),
    } : null : undefined,
    adviceReady: payload.advice_ready === true,
    hBatch: numberOrNull(payload.h_batch),
    t0Batch: numberOrNull(payload.t0_batch),
    cov00: numberOrNull(payload.cov_00),
    cov01: numberOrNull(payload.cov_01),
    cov11: numberOrNull(payload.cov_11),
    uRls: numberOrNull(payload.u_rls),
    cRlsWhPerK: numberOrNull(payload.c_rls_wh_per_k),
    capacityValidated: payload.capacity_validated === true,
    rlsSamples: Math.max(0, Math.trunc(numberOrNull(payload.rls_samples) || 0)),
    rlsReady: payload.rls_ready === true,
    rlsReadinessReasons: stringList(payload.rls_readiness_reasons),
    tickEpoch: numberOrNull(payload.tick_epoch),
    blockedReasons: stringList(payload.blocked_reasons),
    sources: Object.fromEntries(["room", "setpoint", "outside", "flow"].map((key) => [key, source(key)])),
    collection: payload.collection && typeof payload.collection === "object"
      ? {
        batch: collectionPhase(payload.collection, "batch"),
        batchLastRejection: typeof payload.collection.batch_last_rejection === "string"
          ? payload.collection.batch_last_rejection.trim() || null
          : null,
        batchLastSourceStatus: typeof payload.collection.batch_last_source_status === "string"
          ? payload.collection.batch_last_source_status.trim() || null
          : null,
        thermal: collectionPhase(payload.collection, "thermal"),
        thermalAfterDefrost: payload.collection.thermal_after_defrost === true,
      }
      : null,
  };
}

export function shouldRefreshHouseLearningStatusSurface() {
  return !document.hidden && !state.nativeOpen && state.appView === "learning" && state.learningPanel !== "explanation"
    && (state.learningPanel !== "forecast" || (getEntityValue("houseLearningEnabled") === true
      && state.weatherForecast?.scenario?.reason === "model_unavailable" && weatherForecastIsCurrent(state.weatherForecast)))
    && hasEntity("houseLearningEnabled");
}

// One expiry follow-up and at most two short retries per normal status poll.
// Keep the normal 10-second fallback cadence even when a follow-up finishes later.
let shadowRefresh = null;
const SHADOW_REFRESH_DELAY_MS = 200;
const SHADOW_REFRESH_LIMIT = 3;

function clearShadowRefresh() {
  if (state.houseLearningShadowTimer != null) window.clearTimeout(state.houseLearningShadowTimer);
  state.houseLearningShadowTimer = null;
  shadowRefresh = null;
}

function shadowRefreshCurrent(plan) {
  return plan && plan === shadowRefresh && plan.epoch === state.houseLearningShadowEpoch
    && plan.requestId === state.houseLearningRequestId && plan.status === state.houseLearningStatus
    && state.learningPanel === "diagnostics" && shouldRefreshHouseLearningStatusSurface()
    && !state.busyAction && !["pending", "uncertain"].includes(state.houseLearningReset);
}

function scheduleShadowRefresh(previous) {
  const status = state.houseLearningStatus;
  const plan = previous || {
    epoch: state.houseLearningShadowEpoch, requestId: state.houseLearningRequestId,
    pollAt: state.houseLearningLastFetchAt, attempts: 0,
  };
  shadowRefresh = plan;
  plan.lastFetchAt = state.houseLearningLastFetchAt;
  plan.status = status;
  if (!shadowRefreshCurrent(plan)) { clearShadowRefresh(); return; }
  const shadow = status?.shadow;
  if (!status?.enabled || !status.batchAdviceReady || !shadow
    || (!shadow.available && shadow.reason !== "stale_frame") || plan.attempts >= SHADOW_REFRESH_LIMIT) return;
  const delay = shadow.available ? Math.max(SHADOW_REFRESH_DELAY_MS, shadow.expiresAt - performance.now() + SHADOW_REFRESH_DELAY_MS)
    : SHADOW_REFRESH_DELAY_MS;
  state.houseLearningShadowTimer = window.setTimeout(() => {
    if (plan !== shadowRefresh) return;
    state.houseLearningShadowTimer = null;
    if (!shadowRefreshCurrent(plan)) { clearShadowRefresh(); return; }
    plan.attempts += 1;
    void refreshHouseLearningStatus({ force: true, shadowFollowup: plan }).then(changed => {
      if (changed && shadowRefreshCurrent(plan) && !patchLearningDom()) render();
    });
  }, Math.ceil(delay));
}

export const getHouseLearningStatusEndpoint = () => `${getBasePath()}/openquatt/learning/status`;
export const getHouseLearningExportEndpoint = () => `${getBasePath()}/openquatt/learning/export`;

export function changeHouseCapacitySupply(input) {
  const supplyC = Number(input.value);
  if (!CAPACITY_SUPPLY_CHOICES.includes(supplyC)) return;
  state.houseLearningCapacitySupplyC = supplyC;
  rememberHouseCapacitySupply(supplyC);
  if (!patchLearningDom()) render();
}

// The measurement card is always open, so its data loads once the status is known.
// A cleared journal has nothing to show, and a failed load waits for the refresh button.
function autoLoadHouseLearningChart() {
  const status = state.houseLearningStatus;
  if (state.learningPanel !== "measurements" || !status || !state.houseLearningEndpointAvailable || state.houseLearningChart !== null
    || state.houseLearningChartLoading || state.houseLearningChartError
    || (status.records === 0 && status.journalStatus === "cleared")
    || !shouldRefreshHouseLearningStatusSurface()) return;
  void loadHouseLearningChart();
}

export async function loadHouseLearningChart() {
  if (state.houseLearningChartLoading || state.busyAction || state.houseLearningReset === "pending") return false;
  const requestId = Number(state.houseLearningChartRequestId || 0) + 1;
  state.houseLearningChartRequestId = requestId;
  state.houseLearningChartLoading = true;
  state.houseLearningChartError = "";
  if (!patchLearningDom()) render();
  try {
    const payload = await fetchWithTimeout(
      getHouseLearningExportEndpoint(),
      { cache: "no-store", headers: { "Cache-Control": "no-store" } },
      8000,
      "house-learning-chart-timeout",
      (response) => {
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        return response.json();
      },
    );
    const records = normalizeHouseLearningExport(payload);
    if (requestId !== state.houseLearningChartRequestId) return false;
    state.houseLearningChart = records;
    state.houseLearningChartFetchedAt = Date.now();
    return true;
  } catch (error) {
    if (requestId !== state.houseLearningChartRequestId) return false;
    state.houseLearningChart = null;
    state.houseLearningChartFetchedAt = 0;
    state.houseLearningChartError = localizedMessage("houseLearning.errors.chartLoadFailed", {
      error: errorDetail(error, "house-learning-chart-timeout", "houseLearning.errors.chartTimeout"),
    });
    return false;
  } finally {
    if (requestId === state.houseLearningChartRequestId) {
      state.houseLearningChartLoading = false;
      if (!patchLearningDom()) render();
    }
  }
}

export async function downloadHouseLearningExport() {
  if (state.busyAction) return;
  state.busyAction = "houseLearningExport";
  state.houseLearningStatusError = "";
  render();
  try {
    const payload = await fetchWithTimeout(
      getHouseLearningExportEndpoint(),
      { cache: "no-store", headers: { "Cache-Control": "no-store" } },
      8000,
      "house-learning-export-timeout",
      (response) => {
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        return response.json();
      },
    );
    downloadJsonFile("openquatt-house-learning.json", payload);
  } catch (error) {
    state.houseLearningStatusError = localizedMessage("houseLearning.errors.exportFailed", {
      error: errorDetail(error, "house-learning-export-timeout", "houseLearning.errors.exportTimeout"),
    });
  } finally {
    state.busyAction = "";
    render();
  }
}

async function submitHouseLine(action, values) {
  const request = (path, options) => fetchWithTimeout(getBasePath() + path,
    { cache: "no-store", ...options }, 1800, "", async response => ({
      code: response.status, body: response.ok ? await response.json() : null,
    }));
  const auth = await request("/auth/status");
  if (!auth.body?.csrf_token) return "refused";
  const path = "/openquatt/learning/line";
  const posted = await request(path, { method: "POST",
    body: new URLSearchParams({ action, ...values, csrf_token: auth.body.csrf_token }) });
  if ([400, 401, 403, 409].includes(posted.code)) return "refused";
  const ticket = posted.body?.ticket;
  if (posted.code !== 202 || !Number.isInteger(ticket) || ticket <= 0 || ticket > 0xffffffff) return "uncertain";
  for (let attempt = 0; attempt < 6; attempt += 1) {
    const { code, body } = await request(path + "?ticket=" + ticket);
    if (code === 200 && body?.stored === true) return action === "restore" ? "restored" : "stored";
    if (code !== 202) return code === 409 ? "refused" : "uncertain";
    await new Promise(resolve => setTimeout(resolve, 200));
  }
  return "uncertain";
}

async function changeHouseLine(action, button, refreshEntities) {
  if (state.busyAction || !button || button.disabled || state.houseLearningRetest
      || action === "apply" && state.houseLearningStatus?.manualLineRetesting) return;
  const data = button.dataset;
  const values = { cold: data.coldC, rated: data.expectedRatedW, cutoff: data.expectedZeroC };
  if (action === "apply") Object.assign(values, { proposed_rated: data.ratedW, proposed_cutoff: data.zeroC });
  if (Object.values(values).some(value => !value?.trim() || !Number.isFinite(Number(value)))) return;
  state.houseLearningLineNotice = "";
  if (action === "restore" && typeof state.houseLearningStatus?.manualLineRetesting === "boolean")
    state.houseLearningRetest = state.houseLearningStatus;
  state.busyAction = "houseLearningLine";
  render();
  try {
    state.houseLearningLineNotice = await submitHouseLine(action, values);
  } catch {
    state.houseLearningLineNotice = "uncertain";
  }
  if (state.houseLearningLineNotice !== "restored") state.houseLearningRetest = null;
  try {
    await refreshEntities(["houseColdTemp", "houseOutdoorMax", "housePower"]);
    await refreshHouseLearningStatus({ force: true });
  } catch {
    // A failed readback is retried by normal polling, never by repeating the write.
  } finally {
    state.busyAction = "";
    render();
  }
}

export function handleHouseLearningAction(action, button, pressNamedButton, refreshEntities) {
  if (action === "toggle-house-learning-series") {
    const series = button?.dataset?.oqHouseLearningSeries;
    if (HOUSE_LEARNING_SERIES.includes(series)) {
      const hidden = state.houseLearningHiddenSeries;
      state.houseLearningHiddenSeries = hidden.includes(series) ? hidden.filter(item => item !== series) : [...hidden, series];
      rememberHiddenHouseLearningSeries(state.houseLearningHiddenSeries);
      if (!patchLearningDom()) render();
    }
    return true;
  }
  if (action === "apply-house-line" || action === "restore-house-line") {
    void changeHouseLine(action === "apply-house-line" ? "apply" : "restore", button, refreshEntities);
    return true;
  }
  if (action === "download-house-learning") {
    void downloadHouseLearningExport();
    return true;
  }
  if (action === "load-house-learning-chart") {
    void loadHouseLearningChart();
    return true;
  }
  if (action === "clear-house-learning-data"
      || (action === "press-named-button" && button?.dataset.oqButtonKey === "houseLearningReset")) {
    if (hasEntity("houseLearningReset")) void resetHouseLearningData(pressNamedButton, { launcher: button });
    return true;
  }
  return false;
}

export async function refreshHouseLearningStatus(options = {}) {
  const resetReconcile = options.resetReconcile === true;
  const shadowFollowup = options.shadowFollowup;
  if (shadowFollowup && !shadowRefreshCurrent(shadowFollowup)) return false;
  if (!resetReconcile && !shouldRefreshHouseLearningStatusSurface()) { clearShadowRefresh(); return false; }
  if (state.houseLearningReset === "pending" && !resetReconcile) return false;
  if (state.houseLearningFetchPromise) return state.houseLearningFetchPromise;
  const intervalAt = shadowRefreshCurrent(shadowRefresh) && shadowRefresh.lastFetchAt === state.houseLearningLastFetchAt
    ? shadowRefresh.pollAt : state.houseLearningLastFetchAt;
  if (!options.force && Date.now() - Number(intervalAt || 0) < HOUSE_LEARNING_STATUS_INTERVAL_MS) {
    autoLoadHouseLearningChart();
    return false;
  }
  if (!shadowFollowup) clearShadowRefresh();
  const initialCapabilityCheck = !state.houseLearningEndpointAvailable && !state.houseLearningEndpointChecked;
  const requestGeneration = Number(state.houseLearningRequestId || 0);
  const before = JSON.stringify([state.houseLearningEndpointAvailable, state.houseLearningEndpointChecked, state.houseLearningStatus, state.houseLearningStatusError]);
  const requestStartedAt = performance.now();
  const shadowEpoch = state.houseLearningShadowEpoch;
  state.houseLearningEndpointChecking = true;
  state.houseLearningFetchPromise = (async () => {
    let probeCompleted = false;
    try {
      const { response, payload } = await fetchWithTimeout(
        getHouseLearningStatusEndpoint(),
        { cache: "no-store", headers: { "Cache-Control": "no-store" } },
        8000,
        "house-learning-status-timeout",
        async (response) => ({ response, payload: response.ok ? await response.json() : null }),
      );
      if ((!resetReconcile && !shouldRefreshHouseLearningStatusSurface()) || requestGeneration !== state.houseLearningRequestId) return false;
      if (response.status === 404) {
        state.houseLearningEndpointAvailable = false;
        state.houseLearningStatus = null;
        state.houseLearningRetest = null;
        state.houseLearningStatusError = "";
      } else {
        if (!response.ok) {
          state.houseLearningEndpointAvailable = true;
          throw new Error(`HTTP ${response.status}`);
        }
        const status = normalizeHouseLearningStatus(payload, requestStartedAt);
        if ((!resetReconcile && !shouldRefreshHouseLearningStatusSurface()) || requestGeneration !== state.houseLearningRequestId) return false;
        state.houseLearningEndpointAvailable = true;
        // Navigation can leave and return while the HTTPD still sends an
        // already copied frame. Keep the learning status, fence its live comparison.
        if (shadowEpoch !== state.houseLearningShadowEpoch || state.busyAction
          || ["pending", "uncertain"].includes(state.houseLearningReset)) status.shadow = null;
        state.houseLearningStatus = status;
        if (!status.enabled || status.records === 0 || status.manualLineRetesting === null
            || state.houseLearningLineNotice === "restored" && status.manualLineRestore === false
              && status.manualLineRetesting === false) state.houseLearningRetest = null;
        if (status.records === 0 && status.journalStatus === "cleared") {
          state.houseLearningChartRequestId = Number(state.houseLearningChartRequestId || 0) + 1;
          state.houseLearningChart = null;
          state.houseLearningChartLoading = false;
          state.houseLearningChartError = "";
          state.houseLearningChartFetchedAt = 0;
        }
        state.houseLearningStatusError = "";
      }
      probeCompleted = true;
    } catch (error) {
      if ((!resetReconcile && !shouldRefreshHouseLearningStatusSurface()) || requestGeneration !== state.houseLearningRequestId) return false;
      state.houseLearningStatus = null;
      state.houseLearningStatusError = localizedMessage("houseLearning.errors.statusLoadFailed", {
        error: errorDetail(error, "house-learning-status-timeout", "houseLearning.errors.statusTimeout"),
      });
      probeCompleted = true;
    } finally {
      if (requestGeneration === state.houseLearningRequestId) {
        if (probeCompleted) {
          state.houseLearningEndpointChecked = true;
          if (shadowEpoch === state.houseLearningShadowEpoch) state.houseLearningLastFetchAt = Date.now();
        }
        state.houseLearningEndpointChecking = false;
      }
    }
    const changed = before !== JSON.stringify([state.houseLearningEndpointAvailable, state.houseLearningEndpointChecked, state.houseLearningStatus, state.houseLearningStatusError]);
    // The initial probe must replace its loading panel immediately. Later status
    // polls retain the partial-patch path while the panel is present.
    if (changed && state.learningPanel === "forecast") patchForecastProgress();
    else if (changed && !state.focusedField && (initialCapabilityCheck || !state.root?.querySelector("[data-oq-house-learning]"))) render();
    return changed;
  })();
  if (initialCapabilityCheck && state.learningPanel !== "forecast") render();
  try {
    return await state.houseLearningFetchPromise;
  } finally {
    state.houseLearningFetchPromise = null;
    if (!resetReconcile && requestGeneration === state.houseLearningRequestId && shadowEpoch === state.houseLearningShadowEpoch) {
      scheduleShadowRefresh(shadowFollowup);
    }
    if (!resetReconcile) autoLoadHouseLearningChart();
  }
}

export function isHouseLearningResetConfirmed(status = state.houseLearningStatus) {
  return Boolean(status) && status.enabled === false && status.status === "paused"
    && status.records === 0 && status.journalStatus === "cleared";
}

export async function resetHouseLearningData(pressNamedButton, options = {}) {
  if (state.houseLearningReset === "pending" || state.busyAction || state.settingsBackupBusy) return false;
  const confirmReset = options.confirmReset || (() => {
    const archiveNote = hasEntity("measurementArchiveEnabled") && hasEntity("measurementArchiveStatus")
      ? ` ${t("houseLearning.reset.archiveKept")}` : "";
    return requestConfirmation({
      title: t("houseLearning.reset.confirm"),
      copy: t("houseLearning.reset.confirmCopy") + archiveNote,
      confirmLabel: t("houseLearning.reset.button"),
    }, options.launcher);
  });
  if (!await confirmReset() || state.houseLearningReset === "pending" || state.busyAction
      || state.settingsBackupBusy || (options.launcher && !hasEntity("houseLearningReset"))) return false;
  invalidateWeatherForecast();
  clearShadowRefresh();

  const staleRequest = state.houseLearningFetchPromise;
  state.houseLearningRequestId = Number(state.houseLearningRequestId || 0) + 1;
  state.houseLearningChartRequestId = Number(state.houseLearningChartRequestId || 0) + 1;
  state.houseLearningChart = null;
  state.houseLearningChartError = "";
  state.houseLearningChartFetchedAt = 0;
  state.houseLearningChartLoading = false;
  state.houseLearningReset = "pending";
  state.houseLearningResetError = "";
  state.houseLearningStatusError = "";
  state.houseLearningStatus = null;
  render();

  await pressNamedButton("houseLearningReset");
  if (state.controlError) {
    state.houseLearningReset = "error";
    state.houseLearningResetError = state.controlError;
    render();
    return false;
  }

  if (staleRequest) await staleRequest.catch(() => false);
  const timerHost = options.timerHost || window;
  const pollDelays = options.pollDelays || [0, 1000, 3000, 7000];
  for (const delayMs of pollDelays) {
    if (delayMs) await new Promise((resolve) => timerHost.setTimeout(resolve, delayMs));
    await refreshHouseLearningStatus({ force: true, resetReconcile: true });
    if (isHouseLearningResetConfirmed()) {
      state.houseLearningRequestId += 1;
      if (hasEntity("houseLearningEnabled")) {
        state.entities.houseLearningEnabled = { ...state.entities.houseLearningEnabled, value: false, state: "OFF" };
      }
      state.houseLearningReset = "";
      state.houseLearningResetError = "";
      state.controlNotice = t("houseLearning.reset.success");
      render();
      return true;
    }
  }

  state.houseLearningReset = "uncertain";
  state.houseLearningResetError = localizedMessage("houseLearning.reset.uncertain");
  state.controlNotice = "";
  render();
  return false;
}
