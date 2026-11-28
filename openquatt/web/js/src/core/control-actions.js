import { invokeActionMap } from "./action-router.js";
import { CURVE_POINTS } from "./config.js";
import { hasEntity } from "./app-shared.js";
import { verifyEntityBackupSelectState } from "./entity-backup.js";
import { getCurveFallbackSuggestion, getEntityValue } from "./entity-store.js";
import { commitNumber, commitSelect, commitSwitch, triggerButton } from "./entity-write-actions.js";
import { refreshEntities } from "./entity-sync.js";
import { fetchWithTimeout } from "./browser-utils.js";
import { getBasePath } from "./url-path.js";
import { getHeatingEnableRecommendation } from "./heating-strategy-matrix.js";
import { t } from "../i18n/index.js";
import { state } from "./state.js";
import { applySimpleCurveBatch, applySimpleCurvePoints, getCurvePointDraft } from "./simple-curve.js";
import { addSecondWeekSchedule, getWeekScheduleKeys, readWeekSchedule, removeSecondWeekSchedule, toggleWeekDay } from "./week-schedule.js";
import { render } from "./render-scheduler.js";

async function commitConfirmedSelection(key, value, commit, confirm) {
  const writeAccepted = await commit(key, value);
  if (!writeAccepted) {
    return { ok: false, writeAccepted: false, error: state.controlError };
  }
  try {
    const confirmed = await confirm(key, value);
    return {
      ok: confirmed,
      writeAccepted: true,
      error: confirmed ? "" : t("controlActions.notConfirmed", { field: t(key === "strategy" ? "controlActions.strategy" : "controlActions.heatingEnable") }),
    };
  } catch (error) {
    return {
      ok: false,
      writeAccepted: true,
      error: t("controlActions.confirmFailed", { field: t(key === "strategy" ? "controlActions.strategy" : "controlActions.heatingEnable"), error: error.message }),
    };
  }
}

export async function commitQuickStartStrategySelection(option, commit = commitSelect, confirm = verifyEntityBackupSelectState) {
  const previousStrategy = String(getEntityValue("strategy") || "");
  const previousHeatingEnable = String(getEntityValue("heatingEnableSource") || "");
  const strategyResult = await commitConfirmedSelection("strategy", option, commit, confirm);
  if (!strategyResult.ok) {
    let rolledBack = previousStrategy === option;
    if (previousStrategy && previousStrategy !== option) {
      rolledBack = (await commitConfirmedSelection("strategy", previousStrategy, commit, confirm)).ok;
    }
    state.controlNotice = "";
    state.controlError = rolledBack
      ? t("controlActions.heatingEnableUnchanged", { error: strategyResult.error })
      : t("controlActions.strategyRestoreFailed", { error: strategyResult.error });
    return false;
  }
  if (!state.quickStartModalOpen || !hasEntity("heatingEnableSource")) {
    return true;
  }

  const recommended = getHeatingEnableRecommendation(option);
  const current = String(getEntityValue("heatingEnableSource") || "");
  if (!recommended || current === recommended) {
    return true;
  }

  const heatingEnableResult = await commitConfirmedSelection("heatingEnableSource", recommended, commit, confirm);
  if (heatingEnableResult.ok) {
    return true;
  }

  const heatingEnableRolledBack = previousHeatingEnable === recommended
    ? true
    : previousHeatingEnable
      ? (await commitConfirmedSelection("heatingEnableSource", previousHeatingEnable, commit, confirm)).ok
      : false;
  const strategyRolledBack = previousStrategy === option
    ? true
    : previousStrategy
      ? (await commitConfirmedSelection("strategy", previousStrategy, commit, confirm)).ok
      : false;
  state.controlNotice = "";
  state.controlError = heatingEnableRolledBack && strategyRolledBack
    ? t("controlActions.strategyReverted", { error: heatingEnableResult.error })
    : t("controlActions.combinationRestoreFailed", { error: heatingEnableResult.error });
  return false;
}

export async function submitSimpleCurveBatch(points) {
  if (__OQ_PREVIEW__) return "unsupported";
  const statusResponse = await fetchWithTimeout(`${getBasePath()}/auth/status`, { cache: "no-store" }, 8000);
  if (!statusResponse.ok) return "rejected";
  const csrfToken = String((await statusResponse.json()).csrf_token || "");
  if (!csrfToken) return "rejected";
  const body = new URLSearchParams({ csrf_token: csrfToken });
  for (const point of points) body.set(point.key, point.value.toFixed(1));
  const response = await fetchWithTimeout(`${getBasePath()}/openquatt/curve/apply`, {
    method: "POST",
    headers: { "Content-Type": "application/x-www-form-urlencoded" },
    body,
  }, 8000);
  if (response.status === 404) return "unsupported";
  if (response.status !== 202) return "rejected";
  const result = await response.json();
  return result.ok === true && result.queued === true ? "accepted" : "rejected";
}

// Writes both day masks; the mask that gains days goes first so a moved day never
// passes through "no schedule" (schedule 1 wins while a day is briefly in both).
async function commitWeekDayMasks(keys, next) {
  if (state.weekDaysSaving) return false;
  const current = readWeekSchedule(getEntityValue, keys);
  const writes = [[keys.daysA, next.maskA, current.maskA], [keys.daysB, next.maskB, current.maskB]]
    .filter(([, value, previous]) => value !== previous)
    .sort((left, right) => Number((right[1] & ~right[2]) !== 0) - Number((left[1] & ~left[2]) !== 0));
  if (!writes.length) return true;
  state.weekDaysSaving = true;
  try {
    const written = [];
    for (const [key, value, previous] of writes) {
      if (!(await commitNumber(key, value))) {
        // Show the stored mask again instead of the rejected value, and undo the mask that was
        // already written so a move or removal never stays half applied.
        delete state.drafts[key];
        delete state.inputDrafts[key];
        for (const [doneKey, donePrevious] of written) {
          await commitNumber(doneKey, donePrevious);
        }
        return false;
      }
      written.push([key, previous]);
    }
    return true;
  } finally {
    state.weekDaysSaving = false;
    render();
  }
}

// `data-oq-week` names the weekly schedule (silent or cooling) a day button or action belongs to.
function updateWeekDayMasks(button, update) {
  const keys = getWeekScheduleKeys(button?.dataset?.oqWeek);
  if (!keys) return false;
  return commitWeekDayMasks(keys, update(readWeekSchedule(getEntityValue, keys)));
}

const controlActionHandlers = {
  "apply-simple-curve": async () => {
    if (state.simpleCurveApplying) return false;
    const points = getCurvePointDraft();
    const originals = CURVE_POINTS.map((point) => {
      const value = getEntityValue(point.key);
      return value == null || value === "" ? NaN : Number(value);
    });
    if (!points || points.some((point) => !Number.isFinite(point.value)) || originals.some((value) => !Number.isFinite(value))) return false;
    const simpleDraft = state.simpleCurveDraft;
    const pointDraft = state.curvePointDraft;
    state.draggingCurveKey = "";
    state.simpleCurveApplying = true;
    try {
      render();
      const batch = await applySimpleCurveBatch(points, submitSimpleCurveBatch,
        () => refreshEntities(CURVE_POINTS.map((point) => point.key), "state"), getEntityValue);
      const result = batch.unsupported
        ? await applySimpleCurvePoints(points, originals,
          (key, value) => commitNumber(key, value),
          getEntityValue)
        : batch;
      if (!result.applied) {
        state.controlError = batch.unsupported
          ? t(result.restored ? "settingsHeating.simpleApplyFailed" : "settingsHeating.simpleRestoreFailed")
          : t("settingsHeating.simpleApplyUnconfirmed");
      } else {
        // Draft helpers replace their objects; only clear the submitted revision.
        if (state.simpleCurveDraft === simpleDraft && state.curvePointDraft === pointDraft) {
          state.simpleCurveDraft = null;
          state.curvePointDraft = null;
        }
        state.controlNotice = t("settingsHeating.simpleApplied");
      }
      return result.applied;
    } finally {
      state.simpleCurveApplying = false;
      render();
    }
  },
  "select-settings-option": async (button) => {
    const key = button.dataset.selectKey || "";
    const option = button.dataset.selectOption || "";
    if (key && option && String(getEntityValue(key) || "") !== option) {
      if (key === "strategy" && state.quickStartModalOpen) {
        return commitQuickStartStrategySelection(option);
      }
      return commitSelect(key, option);
    }
    return true;
  },
  "toggle-overview-control": (button) => {
    const key = button.dataset.controlKey || "";
    const nextState = (button.dataset.controlState || "").toLowerCase();
    if (key && (nextState === "on" || nextState === "off")) {
      commitSwitch(key, nextState === "on");
    }
  },
  "select-overview-control-option": (button) => {
    const key = button.dataset.controlKey || "";
    const option = button.dataset.controlOption || "";
    if (key && option && String(getEntityValue(key) || "") !== option) {
      commitSelect(key, option);
    }
  },
  "suggest-curve-fallback": () => {
    const suggestion = getCurveFallbackSuggestion();
    if (suggestion) {
      commitNumber("curveFallbackSupply", suggestion.value, t("controlActions.curveFallbackApplied"));
    }
  },
  "toggle-week-day": (button) => {
    const day = Number(button.dataset.oqWeekDay);
    const schedule = button.dataset.oqWeekSchedule === "b" ? "b" : "a";
    if (!Number.isInteger(day) || day < 0 || day > 6) return false;
    return updateWeekDayMasks(button, (current) => toggleWeekDay(current, schedule, day));
  },
  "add-week-schedule": (button) => updateWeekDayMasks(button, addSecondWeekSchedule),
  "remove-week-schedule": (button) => updateWeekDayMasks(button, removeSecondWeekSchedule),
  apply: () => triggerButton("apply"),
  reset: () => triggerButton("reset"),
};

export function handleControlAction(action, button) {
  return invokeActionMap(controlActionHandlers, action, button);
}
