import { escapeHtml } from "../core/html.js";
import { renderModalShell } from "../core/modal-shell.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { getUnpricedHistory, invalidateUnpricedHistory } from "./unpriced-history.js";
import { refreshEnergyHistoryData } from "../core/storage-history-controls.js";
import { dateText, addHistoricalRate, handleContractPlannerAction, periodCalendarAction, periodFields, renderAndFocus, takeHistoricalReview, typedContractDate } from "../settings/tariff-contract-planner.js";
import { setAppView } from "../core/navigation.js";
import { contractDateInput, historicalContractRanges, loadContractPlan } from "../core/tariff-contracts.js";
import { method, correctionEuros, correctionRule, dateBefore, invalidateTariffCosts, loadCorrections, runCorrection } from "../core/tariff-corrections.js";
import { getIntlLocale, t } from "../i18n/index.js";

const modal = "tariff-corrections";
let session;
const unit = carrier => carrier === "gas" ? "€/m³" : "€/kWh";
const carrierName = carrier => carrier === "gas" ? t("costs.gasProduct") : t("costs.electricityProduct");
const disabled = value => value ? " disabled" : "";
const sameRule = (a, b) => a && b && ["carrier", "start", "until", "price_micros"].every(key => a[key] === b[key])
  && ["method", "off_micros", "off_start", "off_end", "basis"].every(key => (a[key] ?? 0) === (b[key] ?? 0))
  && Boolean(a.from_contract) === Boolean(b.from_contract);
const date = value => new Intl.DateTimeFormat(getIntlLocale(), { dateStyle: "medium", timeZone: "UTC" })
  .format(new Date(`${contractDateInput(value)}T00:00:00Z`));

function button(action, label, off, primary = false, i, context) {
  return `<button type="button" class="oq-helper-button ${primary ? "oq-helper-button--primary" : "oq-helper-button--ghost"}"
    data-oq-action="${action}-tariff-corrections"${context ? ` aria-label="${escapeHtml(label + " · " + context)}"` : ""}${i === undefined ? "" : ` data-index="${i}"`}${disabled(off)}>${escapeHtml(label)}</button>`;
}

export const renderCorrectionLauncher = () =>
  typeof __OQ_PREVIEW__ !== "undefined" && __OQ_PREVIEW__ && globalThis.__OQ_TARIFF_DEMO__
    ? `<oq-reprice data-theme="${state.overviewTheme === "dark" ? "dark" : "light"}"></oq-reprice>` : button("manage", t("tariffCorrection.manage"));

const dual = id => id === method.daily || id === method.nl;
const average = id => id === method.average || id === method.repriceAverage;
const reprice = id => id === method.repriceFixed || id === method.repriceAverage;
const quantity = (units, carrier) => new Intl.NumberFormat(getIntlLocale(), { maximumFractionDigits: 6 }).format(units / 1e6)
  + (carrier === "gas" ? " m³" : " kWh");
const rate = (micros, carrier) => new Intl.NumberFormat(getIntlLocale(), {
  minimumFractionDigits: 2, maximumFractionDigits: 6,
}).format(micros / 1e6) + " " + unit(carrier);

export function renderUnpricedHistory(index) {
  if (index?.failed) return `<p role="status">${escapeHtml(t("tariffCorrection.gapsUnavailable"))}</p>`;
  if (!index?.periods.length) return "";
  const items = index.periods.map((row, i) => {
    const { carrier, start, through, units, count, contract } = row;
    const period = start === through ? date(start) : t("contractPlan.range", { start: date(start), end: date(through) });
    const label = t(!contract ? "contractPlan.newRate" : contract.mode === "dynamic" ? "tariffCorrection.manualOpen"
      : dual(method[contract.mode]) ? "tariffCorrection.options" : "tariffCorrection.seeExtra");
    const note = [contract && priceSource({ ...contract, from_contract: true }),
      contract?.mode === "dynamic" && t("tariffCorrection.pricesMissing"), count > 1 && t("tariffCorrection.days", { count }),
      row.estimated && t("tariffCorrection.estimate")].filter(Boolean).join(" · ");
    const markup = `<li><div><strong>${escapeHtml(period)}</strong><small>${escapeHtml(quantity(units, carrier))}</small>
      ${note ? `<small>${escapeHtml(note)}</small>` : ""}</div>
      <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="link-tariff-corrections"
        data-index="${i}" data-revision="${index.revision}"
        aria-label="${escapeHtml([label, carrierName(carrier), period].join(" · "))}">${escapeHtml(label)}</button></li>`;
    return { carrier, markup };
  });
  const groups = ["electricity", "gas"].map(carrier => {
    const rows = items.filter(item => item.carrier === carrier).map(item => item.markup);
    return rows.length ? `<section><h4>${escapeHtml(carrierName(carrier))}</h4>
      <ul>${rows.slice(0, 3).join("")}</ul>
      ${rows.length > 3 ? `<details><summary><span>${escapeHtml(t("tariffCorrection.showAll"))}</span>
        <span>${escapeHtml(t("tariffCorrection.showLess"))}</span></summary><ul>${rows.slice(3).join("")}</ul></details>` : ""}</section>` : "";
  });
  return `<details class="oq-unpriced"><summary>${escapeHtml(t("tariffCorrection.gaps"))} (${items.length})</summary>
    <small>${escapeHtml(t("tariffCorrection.allDays"))}</small>
    <div class="oq-unpriced-groups">${groups.join("")}</div></details>`;
}

function ruleLabel(row, through = dateBefore(row.until)) {
  const start = date(row.start), end = date(through);
  const period = start === end ? start : t("contractPlan.range", { start, end });
  return `${carrierName(row.carrier)} · ${period} · ${priceSource(row)}`;
}

function priceSource(row) {
  const price = rate(row.price_micros, row.carrier);
  return row.mode === "dynamic" ? t("costs.sourceDynamic")
    : dual(row.method) || row.mode === "nl" || row.mode === "daily" ? t("tariffCorrection.dualPrices", {
      normal: rate(row.normal_micros ?? row.price_micros, row.carrier), off: rate(row.off_micros, row.carrier),
    }) : average(row.method) ? (row.from_contract ? t("costs.sourceDynamic") + " · " : "") + t("tariffCorrection.manualSource", { price })
      : (row.from_contract ? t("contractPlan.fixed") : t("tariffCorrection.manual")) + " · " + price;
}

function contractDraft(contract) {
  const id = contract.mode === "dynamic" ? method.average : contract.price_micros != null ? method.fill : method[contract.mode];
  return { method: id, contract, carrier: contract.carrier, start: dateText(contract.start), through: dateText(contract.through),
    price: id === method.average ? "" : String((contract.price_micros ?? contract.normal_micros) / 1e6) };
}

function draftRule(draft) {
  return correctionRule({ ...draft, start: contractDateInput(typedContractDate(draft.start)),
    through: contractDateInput(typedContractDate(draft.through)),
    basis: session.plan.hourly_dual && dual(draft.method) ? (draft.estimate ? 2 : 1) : 0 });
}

function contractFor(row) {
  return session.contracts?.find(c => c.carrier === row.carrier && (average(row.method) ? c.mode === "dynamic"
    : dual(row.method) ? method[c.mode] === row.method && c.normal_micros === row.price_micros &&
      ["off_micros", "off_start", "off_end"].every(key => row[key] === c[key]) : c.price_micros === row.price_micros)
    && c.start <= row.start && c.through >= dateBefore(row.until));
}

const canReprice = contract => !session.gap && !session.review && session.plan.reprice === true && (!contract.mode || contract.mode === "dynamic");

function form(draft, locked) {
  const { contract } = draft;
  const option = (replace, label, help) => `<label><input type="radio" name="oq-price-action" data-oq-correction-field="action"
      value="${replace ? "replace" : "fill"}"${replace === reprice(draft.method) ? " checked" : ""}${disabled(locked)}>
      <span><strong>${escapeHtml(t(label))}</strong><small>${escapeHtml(t(help))}</small></span></label>`;
  return `<div class="oq-correction-form">
    <strong>${escapeHtml(ruleLabel({ ...contract, from_contract: true }, contract.through))}</strong>
    ${session.gap ? "" : periodFields(draft, session.today, locked, t("tariffCorrection.through"))}
    ${average(draft.method) ? `<label class="oq-contract-field">${escapeHtml(t(session.gap ? "tariffCorrection.manualRate" : "tariffCorrection.average"))} (${unit(draft.carrier)})
      <input type="text" inputmode="decimal" class="oq-helper-input" data-oq-correction-field="price"
        value="${escapeHtml(draft.price)}"${disabled(locked)}>
      <small>${escapeHtml(t(session.gap ? "tariffCorrection.manualHelp" : "tariffCorrection.averageHelp"))}</small></label>` : ""}
    ${canReprice(contract) ? `<fieldset class="oq-correction-choice">
      <legend>${escapeHtml(t("tariffCorrection.existing"))}</legend>
      ${option(false, "tariffCorrection.fill", "tariffCorrection.fillHelp")}
      ${option(true, "tariffCorrection.replace", average(draft.method) ? "tariffCorrection.replaceAverage" : "tariffCorrection.replaceHelp")}
    </fieldset>` : dual(draft.method) && session.plan.hourly_dual ? `<label class="oq-contract-field">
      <span><input type="checkbox" data-oq-correction-field="estimate"${draft.estimate ? " checked" : ""}${disabled(locked)}>
      ${escapeHtml(t("tariffCorrection.estimateRemainder"))}</span>
      <small>${escapeHtml(t("tariffCorrection.hourlyHelp"))}</small></label>` : `<p>${escapeHtml(t(dual(draft.method) ? "tariffCorrection.dualHelp" : "tariffCorrection.fillHelp"))}</p>`}
  </div>`;
}

function totals(result, rule) {
  if (!result) return "";
  const { original_pico: booked, corrected_pico: corrected, covered, days, priced_units: priced, unpriced_units: missing } = result;
  const estimated = result.estimated_units > 0 || rule.carrier === "gas" || average(rule.method) || (dual(rule.method) && !rule.basis);
  const complete = covered === days;
  const fill = rule.method && !reprice(rule.method);
  const volume = units => quantity(units, rule.carrier);
  const euros = value => correctionEuros(value, getIntlLocale());
  const amount = (label, value, count, estimate) => {
    const coverage = days === 1 && count === 1 ? "" : t(count < days ? "tariffCorrection.partial" : "tariffCorrection.coverage", { count, days });
    const details = value === null ? "" : [estimate && t("tariffCorrection.estimate"), coverage].filter(Boolean).join(" · ");
    return `<div><dt>${escapeHtml(t(label))}</dt><dd>${escapeHtml(euros(value) ?? t("common.notAvailable"))}</dd>
      ${details ? `<small>${escapeHtml(details)}</small>` : ""}</div>`;
  };
  const volumes = covered && Number.isSafeInteger(priced) && Number.isSafeInteger(missing)
    ? t("tariffCorrection.volumes", { priced: volume(priced), missing: volume(missing) }) : "";
  const units = result.measured_units + result.estimated_units;
  const calculation = corrected !== null && units > 0 && !dual(rule.method) &&
      BigInt(units) * BigInt(rule.price_micros) === BigInt(corrected)
    ? `${volume(units)} × ${rate(rule.price_micros, rule.carrier)} = ${euros(corrected)}` : "";
  const total = complete && (booked !== null || !result.original_days) && (corrected !== null || !result.corrected_days)
    && (booked !== null || corrected !== null) ? String(BigInt(booked ?? 0) + BigInt(corrected ?? 0)) : null;
  const comparable = complete && (missing === 0 || !rule.method) && result.original_days === days && result.corrected_days === days &&
    booked !== null && corrected !== null && result.difference_pico !== null;
  const originalPrice = complete && rule.method && booked !== null && Number.isSafeInteger(priced) && priced > 0
    ? t("costs.bookedAverage", { price: rate(Number(booked) / priced, rule.carrier) }) : t("tariffCorrection.originalSource");
  const original = amount("tariffCorrection.original", booked, result.original_days, rule.carrier === "gas");
  const additions = rule.basis && "hourly_pico" in result
    ? amount("tariffCorrection.measuredHours", result.hourly_pico, result.hourly_days, false)
      + (result.estimated_days ? amount("tariffCorrection.estimatedDays", result.estimated_pico, result.estimated_days, true) : "")
    : amount("tariffCorrection.extra", corrected, result.corrected_days, estimated);
  const values = fill ? original + additions
      + amount("tariffCorrection.after", total, covered, estimated && corrected !== null)
    : original + amount(reprice(rule.method) ? "tariffCorrection.afterReview" : "tariffCorrection.corrected", corrected, result.corrected_days, estimated)
      + (comparable ? amount("tariffCorrection.difference", result.difference_pico, days, estimated) : "");
  const notice = !complete ? t("tariffCorrection.skipped", { count: days - covered, days })
    : fill && corrected === null && !result.corrected_days ? t("tariffCorrection.nothing")
      : result.status === "preview" && !result.can_confirm ? t("tariffCorrection.noPreview") : "";
  return `${volumes ? `<p>${escapeHtml(volumes)}</p>` : ""}
    <dl class="oq-correction-totals">${values}</dl>
    ${calculation ? `<p class="oq-contract-summary">${escapeHtml(calculation)}</p>` : ""}
    ${dual(rule.method) && !rule.basis ? `<p>${escapeHtml(t("tariffCorrection.dualHelp"))}</p>` : ""}
    ${!fill && !comparable ? `<small>${escapeHtml(t("tariffCorrection.notComparable"))}</small>` : ""}
    ${booked !== null ? `<small>${escapeHtml(originalPrice)}</small>` : ""}
    ${rule.carrier === "gas" ? `<small>${escapeHtml(t("tariffCorrection.gasEstimate"))}</small>` : ""}
    ${notice ? `<p class="oq-contract-alert">${escapeHtml(notice)}</p>` : ""}`;
}

function actionLabel(row) {
  return t(!row.method ? "tariffCorrection.legacy" : reprice(row.method) ? "tariffCorrection.replace" : "tariffCorrection.fill");
}

function listSection(rows, saved, locked) {
  if (saved && !rows.length) return "";
  const title = t(saved ? "tariffCorrection.savedList" : "tariffCorrection.periods");
  const empty = session.catalogUnavailable ? "tariffCorrection.noCatalog" : "tariffCorrection.noPeriods";
  const items = rows.map((row, i) => {
    const label = saved ? ruleLabel(row) : ruleLabel({ ...row, from_contract: true }, row.through);
    const action = t(saved ? "tariffCorrection.view" : "tariffCorrection.choose");
    return `<li><span>${escapeHtml(label)}
      ${saved ? `<small>${escapeHtml(actionLabel(row))}</small>` : ""}
      ${row.needs_review ? `<small>${escapeHtml(t("tariffCorrection.recheck"))}</small>` : ""}</span>
      ${button(saved ? "view" : "choose", action, locked, false, i, label)}</li>`;
  }).join("");
  return `<section class="oq-correction-list"><h3>${escapeHtml(title)}</h3>
    ${items ? `<ul>${items}</ul>` : `<p>${escapeHtml(t(empty))}</p>`}</section>`;
}

export function renderTariffCorrections() {
  if (!session || state.systemModal !== modal) return "";
  const { plan, draft, busy, result, selected, status, removing, retry, contracts, origin } = session;
  const labels = {
    averageRequired: t("tariffCorrection.averageRequired"), full: t("tariffCorrection.full"),
    conflict: t("tariffCorrection.conflict"), invalid: t("tariffCorrection.invalid"), stale: t("tariffCorrection.stale"),
    unavailable: t("tariffCorrection.unavailable"), unconfirmed: t("tariffCorrection.unconfirmed"),
    busy: t("contractPlan.busy"), saved: t("tariffCorrection.saved"), unchanged: t("tariffCorrection.unchanged"),
    undone: t("tariffCorrection.undone"),
  };
  const focusRule = selected || (result && draft && draftRule(draft));
  const detached = selected?.from_contract && !contractFor(selected);
  const step = removing ? "tariffCorrection.remove" : selected ? "tariffCorrection.detail"
    : session.review ? "tariffCorrection.reviewTitle" : session.gap ? "tariffCorrection.fillTitle"
      : session.savedOnly ? "tariffCorrection.savedList" : result ? "tariffCorrection.previewTitle"
        : draft ? "tariffCorrection.period" : "tariffCorrection.title";
  const reviewToggle = session.review && draft && result && !retry && !draft.contract.mode && plan.reprice
    && (result.priced_units > 0 || reprice(draft.method));
  const backLabel = !session.inline && session.direct && draft && !result ? "tariffCorrection.returnContracts" : "common.back";
  const message = busy ? t("common.busy") : labels[status];
  const toggle = reviewToggle ? button("toggle-review", t(reprice(draft.method)
    ? "tariffCorrection.fill" : "tariffCorrection.alsoReprice"), busy) : "";
  const listing = plan && (session.savedOnly
    ? listSection(plan.rules, true, busy || retry) || `<p>${escapeHtml(t("tariffCorrection.noSaved"))}</p>`
    : listSection(contracts, false, busy || retry) + listSection(plan.rules, true, busy || retry));
  const body = `<div class="oq-correction-body" id="oq-contract-step" tabindex="-1">
    ${message ? `<p role="status">${escapeHtml(message)}</p>` : ""}
    ${focusRule ? `<strong>${escapeHtml(ruleLabel(focusRule))}</strong><span>${escapeHtml(actionLabel(focusRule))}</span>` : ""}
    ${detached && !removing ? `<p class="oq-contract-alert">${escapeHtml(t(session.catalogUnavailable ? "tariffCorrection.noCatalog" : "tariffCorrection.detached"))}</p>` : ""}
    ${session.review && result && !removing ? button("review-dates", t("tariffCorrection.reviewDates"), busy) : ""}
    ${removing ? `<p>${escapeHtml(t("tariffCorrection.removeConfirm"))}</p>`
      : result ? totals(result, focusRule) + toggle
        : draft ? form(draft, busy || retry) : !selected && !session.review && !session.gap ? listing || "" : ""}
    </div>`;
  const back = button("back", t(backLabel), busy);
  const actions = retry ? button("load", t("common.retry"), busy, true)
    : removing ? back + button("undo", t("tariffCorrection.remove"), busy)
      : selected ? back + button("remove", t("tariffCorrection.remove"), busy)
        : draft ? (session.gap && result && average(draft.method) ? button("back", t("tariffCorrection.editManual"), busy)
          : session.review || session.gap ? button("close", t("common.cancel"), busy) : back) + (result?.can_confirm
          ? button("apply", t(reprice(draft.method) ? "tariffCorrection.saveReplace" : "tariffCorrection.saveExtra"), busy, true)
          : !result ? button("preview", t("tariffCorrection.preview"), busy, true) : "")
          : origin ? button("return", t("tariffCorrection.returnContracts"), busy) : "";
  return renderModalShell({
    modalId: modal, titleId: "oq-corrections-title", kicker: t("navigation.results"), title: t(step),
    modalClass: "oq-helper-modal--scrollable oq-contracts oq-corrections",
    copy: !draft && !selected && !session.review && !session.gap && !session.savedOnly ? t("tariffCorrection.intro")
      : result?.can_confirm && draft ? t("tariffCorrection.previewNote") : "",
    closeAction: busy ? "" : "close-tariff-corrections", closeLabel: t("common.close"), bodyMarkup: body, actions,
  });
}

function clear(current) {
  Object.assign(current, { selected: null, draft: null, result: null, status: null, removing: false, direct: false });
}

function openGap(gap, catalogRevision) {
  session = { gap, catalogRevision, inline: true };
  state.systemModal = modal;
  void operation(session, "load");
}

function linkGap(current, catalog) {
  const { gap, plan, contracts } = current;
  const { carrier, start, through } = gap;
  function failed(status) {
    current.status = status;
    current.gap = null;
    current.savedOnly = true;
    invalidateUnpricedHistory();
    void refreshEnergyHistoryData({ force: true }).then(() => render());
  }
  if (current.catalogUnavailable || catalog.revision !== current.catalogRevision || through >= catalog.today)
    return failed("stale");
  if (plan.rules.some(row => row.carrier === carrier && row.start <= through && row.until > start)) return failed("conflict");
  if (plan.rules.length >= 16) return failed("full");
  const existing = contracts.find(row => row.carrier === carrier && row.start <= through && row.through >= start);
  if (!existing) {
    addHistoricalRate(catalog, gap, (next, from, to) => {
      void refreshEnergyHistoryData({ force: true }).then(() => render());
      openGap({ carrier, start: from, through: to }, next.revision);
    });
    return;
  }
  if (existing.start > start || existing.through < through) return failed("stale");
  current.direct = true;
  current.draft = contractDraft({ ...existing, start, through });
  if (!average(current.draft.method) && !dual(current.draft.method)) return draftRule(current.draft);
}

function previewCommand(current) {
  const rule = draftRule(current.draft);
  if (!rule || !current.today || rule.until > current.today) return { status: "invalid" };
  if (current.plan.rules.some(old => old.carrier === rule.carrier && old.start < rule.until && rule.start < old.until))
    return { status: "conflict" };
  if (current.plan.rules.length >= 16) return { status: "full" };
  return { rule, contractRevision: current.contractRevision };
}

async function previewReview(current) {
  const command = previewCommand(current);
  if (command.status) {
    current.status = command.status;
    return;
  }
  const preview = await runCorrection(current.plan, "preview", command);
  if (preview.status === "preview") current.result = preview;
  else current.status = preview.status;
}

async function operation(current, action, command) {
  current.busy = true;
  current.status = null;
  render();
  try {
    if (action === "load") {
      clear(current);
      const [corrections, catalog] = await Promise.all([
        loadCorrections(), loadContractPlan("electricity").catch(() => null),
      ]);
      current.plan = corrections;
      current.today = catalog?.today;
      current.catalogUnavailable = !catalog?.available || !catalog.today || !corrections.supplements;
      current.contractRevision = catalog?.revision;
      current.contracts = current.catalogUnavailable ? [] : historicalContractRanges(catalog, true);
      if (current.gap && session === current && state.systemModal === modal) {
        const rule = linkGap(current, catalog);
        if (rule) {
          const preview = await runCorrection(corrections, "preview", { rule, contractRevision: catalog.revision });
          if (preview.status === "preview") current.result = preview;
          else current.status = preview.status;
        }
      } else if (current.review && session === current && state.systemModal === modal) {
        const { carrier, row, revision } = current.review;
        const chosen = current.contracts.find(contract => contract.carrier === carrier && contract.start === row.start);
        if (!chosen || catalog?.revision !== revision) current.status = "stale";
        else {
          current.draft = contractDraft(chosen);
          const command = previewCommand(current);
          if (!command.status && !dual(current.draft.method)) await previewReview(current);
          else current.status = command.status;
        }
      } else if (current.prefill) {
        const { carrier, start } = current.prefill;
        const chosen = current.contracts.find(row => row.carrier === carrier && row.start === start);
        current.prefill = null;
        if (chosen) { current.draft = contractDraft(chosen); current.direct = true; }
        else current.status = "stale";
      }
      current.retry = false;
    } else {
      const result = await runCorrection(current.plan, action, command);
      if (result.status === "preview" || result.status === "saved_result") current.result = result;
      else if (result.status === "saved" || result.status === "unchanged") {
        invalidateTariffCosts();
        const plan = await loadCorrections();
        const matched = plan.rules.find(row => sameRule(row, command.rule));
        if (action === "confirm" ? !matched || matched.needs_review : matched) throw Error("correction-readback");
        clear(current);
        current.gap = null;
        current.review = null;
        current.savedOnly = true;
        current.plan = plan;
        current.status = action === "undo" ? "undone" : result.status;
      } else {
        current.retry = ["stale", "unconfirmed"].includes(result.status) && action !== "read";
        current.status = result.status;
        if (action === "confirm") current.result = null;
      }
    }
  } catch {
    current.status = action === "load" ? "unavailable" : "unconfirmed";
    current.retry = true;
  } finally {
    current.busy = false;
    if (session === current && state.systemModal === modal) renderAndFocus("step");
  }
}

export function updateCorrectionDraft(input) {
  const field = input.dataset.oqCorrectionField || input.dataset.oqContractField;
  if (!field) return false;
  if (session?.draft && state.systemModal === modal && !session.busy && !session.result && !session.retry
      && ["start", "through", "month", "year", "price", "action", "estimate"].includes(field)) {
    const draft = session.draft;
    const calendar = field === "month" || field === "year";
    if (field === "action") {
      if (!input.checked || !canReprice(draft.contract)) return true;
      if (input.value === "replace") draft.method = draft.contract.mode === "dynamic" ? method.repriceAverage : method.repriceFixed;
      else if (input.value === "fill") draft.method = contractDraft(draft.contract).method;
    } else if (field === "estimate") draft.estimate = input.checked;
    else if (field !== "price" || average(draft.method)) draft[field] = calendar ? Number(input.value) : input.value;
    session.status = null;
    state.root?.querySelector('#oq-contract-step [role="status"]')?.remove();
    if (calendar) render();
  }
  return true;
}

export function handleTariffCorrectionAction(action, launcher) {
  const suffix = "-" + modal;
  if (!action.endsWith(suffix)) {
    if (state.systemModal !== modal || !session?.draft || session.busy || session.retry || session.result) return false;
    const focus = periodCalendarAction(action, launcher, session.draft, session.today || Number(new Date().toISOString().slice(0, 10).replaceAll("-", "")));
    if (!focus) return false;
    session.status = null;
    renderAndFocus(focus);
    return true;
  }
  const mode = action.slice(0, -suffix.length);
  if (mode === "link" && !session?.busy) {
    const index = getUnpricedHistory();
    const gap = index.periods[Number(launcher?.dataset.index)];
    if (gap && index.revision === Number(launcher.dataset.revision)) openGap(gap, index.catalogRevision);
    return true;
  }
  if ((mode === "review" || mode === "manage") && !session?.busy) {
    const review = mode === "review" ? takeHistoricalReview() : null;
    if (mode === "review" && !review) return true;
    session = { review, savedOnly: mode === "manage" };
    state.systemModal = modal;
    void operation(session, "load");
    return true;
  }
  if (mode === "open" && !session?.busy) {
    const { carrier, start, inline } = launcher?.dataset || {};
    session = { prefill: carrier && start ? { carrier, start: Number(start) } : null };
    session.inline = !!inline;
    session.origin = inline ? null : session.prefill;
    if (session.origin) setAppView("results", { syncMode: "push" });
    state.systemModal = modal;
    void operation(session, "load");
    return true;
  }
  if (!session || session.busy || state.systemModal !== modal) return true;
  const current = session;
  if (mode === "close" && !launcher && current.draft?.calendar) {
    const field = current.draft.calendar;
    current.draft.calendar = null;
    renderAndFocus("field-" + field);
    return true;
  }
  if (mode === "return" || (mode === "back" && current.draft && !current.result && current.direct)) {
    if (current.inline) return handleTariffCorrectionAction("close-tariff-corrections", launcher);
    if (!current.origin) return true;
    session = null;
    setAppView("settings", { syncMode: "push" });
    return handleContractPlannerAction("open-tariff-contracts", { dataset: current.origin });
  }
  if (mode === "close" && !launcher && current.removing) {
    current.removing = false;
  } else if (mode === "close") {
    session = null;
    state.systemModal = "";
  } else if (mode === "load") {
    void operation(current, "load");
    return true;
  } else if (mode === "back") {
    current.status = null;
    if (current.removing) current.removing = false;
    else if (current.result && current.draft) current.result = null;
    else clear(current);
  } else if (mode === "review-dates" && current.review && current.draft && current.result) {
    current.result = null;
    current.status = null;
  } else if (mode === "toggle-review" && current.review && current.plan.reprice && current.result && !current.draft?.contract.mode) {
    current.draft.method = reprice(current.draft.method) ? method.fill : method.repriceFixed;
    current.result = null;
    const command = previewCommand(current);
    if (command.status) current.status = command.status;
    else {
      void operation(current, "preview", command);
      return true;
    }
  } else if (mode === "choose" && !current.savedOnly && !current.review && !current.gap) {
    const chosen = current.contracts?.[launcher?.dataset.index];
    if (chosen) {
      clear(current);
      current.draft = contractDraft(chosen);
    }
  } else if (mode === "view") {
    current.selected = current.plan?.rules[launcher?.dataset.index];
    if (current.selected) void operation(current, "read", { rule: current.selected });
    return true;
  } else if (mode === "remove") {
    current.removing = true;
  } else if (mode === "undo" && current.removing && current.selected) {
    void operation(current, "undo", { rule: current.selected });
    return true;
  } else if ((mode === "preview" || mode === "apply") && current.draft) {
    current.draft.calendar = null;
    const rule = draftRule(current.draft);
    if (average(current.draft.method) && !current.draft.price.trim()) current.status = "averageRequired";
    else if (!rule || !current.today || rule.until > current.today) current.status = "invalid";
    else if (current.plan.rules.some(old => old.carrier === rule.carrier && old.start < rule.until && rule.start < old.until))
      current.status = "conflict";
    else if (current.plan.rules.length >= 16) current.status = "full";
    else if (mode === "preview" || current.result?.can_confirm) {
      void operation(current, mode === "preview" ? "preview" : "confirm",
        { rule, preview: current.result?.ticket, contractRevision: current.contractRevision });
      return true;
    }
  }
  if (session) renderAndFocus("step");
  else render();
  return true;
}
