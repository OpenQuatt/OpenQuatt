import { getTariffHistoryHref, isTariffHistoryOpen } from "../core/navigation.js";
import { escapeHtml } from "../core/html.js";
import { renderModalShell } from "../core/modal-shell.js";
import { render } from "../core/render-scheduler.js";
import { patchSettingsDom } from "../core/settings-render-controls.js";
import { state } from "../core/state.js";
import { getUnpricedHistory, invalidateUnpricedHistory, refreshUnpricedHistory } from "./unpriced-history.js";
import { fetchHistoryResource } from "./storage-history.js";
import { refreshEnergyHistoryData } from "../core/storage-history-controls.js";
import { dateText, addHistoricalRate, periodCalendarAction, periodFields, renderAndFocus, typedContractDate } from "../settings/tariff-contract-planner.js";
import { contractDateInput, historicalContractRanges, loadContractPlan, tariffWorkspace } from "../core/tariff-contracts.js";
import { method, correctionEuros, correctionRule, dateBefore, dual, dutchDual, getTariffCosts, invalidateTariffCosts, loadCorrections, refreshTariffCosts, reprice, runCorrection } from "../core/tariff-corrections.js";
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

const average = id => id === method.average || id === method.repriceAverage;
const quantity = (units, carrier) => new Intl.NumberFormat(getIntlLocale(), { maximumFractionDigits: 6 }).format(units / 1e6)
  + (carrier === "gas" ? " m³" : " kWh");
const rate = (micros, carrier) => new Intl.NumberFormat(getIntlLocale(), {
  minimumFractionDigits: 2, maximumFractionDigits: 6,
}).format(micros / 1e6) + " " + unit(carrier);

export function renderUnpricedHistory(index) {
  if (index?.failed) return `<p role="status">${escapeHtml(t("tariffCorrection.gapsUnavailable"))}</p>`;
  if (!index) return `<p role="status">${escapeHtml(t("common.loading"))}</p>`;
  if (!index.periods.length) return `<p>${escapeHtml(t("tariffCorrection.noGaps"))}</p>`;
  const items = index.periods.map((row, i) => {
    const { carrier, start, through, units, count, contract } = row;
    const period = start === through ? date(start) : t("contractPlan.range", { start: date(start), end: date(through) });
    const label = t(!contract ? "contractPlan.newRate" : contract.mode === "dynamic" ? "tariffCorrection.manualOpen"
      : dual(method[contract.mode]) ? "tariffCorrection.options" : "tariffCorrection.seeExtra");
    const note = [quantity(units, carrier), contract && priceSource({ ...contract, from_contract: true }),
      contract?.mode === "dynamic" && t("tariffCorrection.pricesMissing"), count > 1 && t("tariffCorrection.days", { count }),
      row.estimated && t("tariffCorrection.estimate")].filter(Boolean).join(" · ");
    const context = [period, carrierName(carrier)].join(" · ");
    return `<li><div><strong>${escapeHtml(context)}</strong><small>${escapeHtml(note)}</small></div>
      <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="link-tariff-corrections"
        data-index="${i}" data-revision="${index.revision}" aria-label="${escapeHtml(label + " · " + context)}">${escapeHtml(label)}</button></li>`;
  });
  return `<ul>${items.join("")}</ul>`;
}

let management;
const renderedHistory = new WeakMap();

function managementCatalogKey() {
  const plan = tariffWorkspace.plan;
  return plan && `${plan.csrfToken}/${plan.revision}/${plan.today}`;
}

async function refreshManagement() {
  const current = management = { catalogKey: managementCatalogKey() };
  if (isTariffHistoryOpen()) void refreshSavedAdjustments(current);
  for (let attempt = 0; attempt < 2 && management === current; ++attempt) {
    try {
      const raw = await fetchHistoryResource("/energy/history?hours=0");
      if (management !== current) return;
      await refreshTariffCosts(raw);
      if (management !== current) return;
      const costs = getTariffCosts();
      if (costs.pending || costs.unavailable) throw new Error("corrections-unavailable");
      invalidateUnpricedHistory();
      await refreshUnpricedHistory(raw, fetchHistoryResource, () => {});
      if (management !== current) return;
      const index = getUnpricedHistory();
      if (index.failed) throw new Error("history-index-unavailable");
      current.index = index;
      current.prices = { revision: Number(/^@pricing\|(\d+)\|/m.exec(raw)?.[1]), days: costs.days };
      break;
    } catch {
      if (attempt === 0 && management === current) await new Promise(resolve => setTimeout(resolve, 750));
      else current.index = { failed: true };
    }
  }
  if (management === current) patchSettingsDom();
}

async function refreshSavedAdjustments(current) {
  current.savedRequested = true;
  try {
    current.plan = await loadCorrections();
  } catch {
    current.savedFailed = true;
  }
  if (management === current) patchSettingsDom();
}

export function tariffHistorySummary(index) {
  if (!index || index.failed) return t("tariffCorrection.historyLinkCopy");
  const count = index.periods.length;
  return t(count === 1 ? "tariffCorrection.oneGap" : "tariffCorrection.gapCount", {
    count: new Intl.NumberFormat(getIntlLocale()).format(count),
  });
}

function savedAmount(row, days) {
  if (!days || row.needs_review) return "";
  let amount = 0n;
  let found = false;
  let estimated = false;
  for (const [day, carriers] of days) {
    const price = carriers[row.carrier];
    if (!price || day < row.start || day >= row.until) continue;
    amount += BigInt(price.pico);
    estimated ||= price.estimated;
    found = true;
  }
  if (!found) return "";
  const formatted = correctionEuros(String(amount), getIntlLocale());
  return formatted && (estimated ? `≈ ${formatted}` : formatted);
}

export function renderTariffHistory({ index, plan, prices, savedFailed } = {}) {
  const saved = plan?.rules.map((row, i) => {
    const label = `${carrierName(row.carrier)} · ${rulePeriod(row)}`;
    const status = t(row.needs_review ? "tariffCorrection.recheck" : reprice(row.method) ? "tariffCorrection.repriced" : "tariffCorrection.extra");
    const detail = [status, savedAmount(row, prices?.revision === plan.revision ? prices?.days : null)].filter(Boolean).join(" · ");
    return `<li><div><strong>${escapeHtml(label)}</strong><small>${escapeHtml(detail)}</small></div>
      ${button("open-saved", t("tariffCorrection.viewCorrection"), false, false, i, label)}</li>`;
  }).reverse().join("");
  return `<a class="oq-tariff-history-back" href="${escapeHtml(getTariffHistoryHref(false))}" data-oq-action="select-tariff-history"><span aria-hidden="true">‹</span>
      ${escapeHtml(t("settingsGroups.tariffs"))}</a>
    <header class="oq-settings-section-head">
      <h3 id="oq-tariff-history-title" tabindex="-1">${escapeHtml(t("tariffCorrection.historyTitle"))}</h3>
      <p>${escapeHtml(t("tariffCorrection.allDays"))}</p>
    </header>
    <div class="oq-tariff-history-columns">
      <section><h4>${escapeHtml(t("tariffCorrection.gaps"))}</h4>
        <p>${escapeHtml(t("tariffCorrection.gapsCopy"))}</p>${renderUnpricedHistory(index)}</section>
      <section><h4>${escapeHtml(t("tariffCorrection.savedHistory"))}</h4>
        <p>${escapeHtml(t("tariffCorrection.savedCopy"))} <strong>${escapeHtml(t("contractPlan.past"))}</strong>.</p>
        ${saved ? `<ul>${saved}</ul>` : `<p role="status">${escapeHtml(t(savedFailed
          ? "tariffCorrection.unavailable" : plan ? "tariffCorrection.noSaved" : "common.loading"))}</p>`}</section>
    </div>
    ${index?.failed || savedFailed ? button("retry-history", t("common.retry")) : ""}`;
}

export function patchTariffHistory(node, summary) {
  if (!node && !summary) {
    management = undefined;
    return;
  }
  if (!management || management.catalogKey !== managementCatalogKey()) void refreshManagement();
  if (summary) {
    const caption = tariffHistorySummary(management.index);
    if (summary.textContent !== caption) summary.textContent = caption;
  }
  if (!node) return;
  if (!management.savedRequested) void refreshSavedAdjustments(management);
  const markup = renderTariffHistory(management);
  if (renderedHistory.get(node) !== markup) {
    node.innerHTML = markup;
    renderedHistory.set(node, markup);
  }
}

function rulePeriod(row, through = dateBefore(row.until)) {
  const start = date(row.start), end = date(through);
  return start === end ? start : t("contractPlan.range", { start, end });
}

function ruleLabel(row, through) {
  return `${carrierName(row.carrier)} · ${rulePeriod(row, through)} · ${priceSource(row)}`;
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
    basis: dual(draft.method) ? (draft.estimate ? 2 : 1) : 0 });
}

function contractFor(row) {
  return session.contracts?.find(c => c.carrier === row.carrier && (average(row.method) ? c.mode === "dynamic"
    : dual(row.method) ? dual(method[c.mode]) && (c.mode === "nl") === dutchDual(row.method) && c.normal_micros === row.price_micros &&
      ["off_micros", "off_start", "off_end"].every(key => row[key] === c[key]) : c.price_micros === row.price_micros)
    && c.start <= row.start && c.through >= dateBefore(row.until));
}

const canReprice = contract => !session.gap && (contract.mode || !session.review);

function replacementMethod(contract) {
  if (contract.mode === "dynamic") return method.repriceAverage;
  if (contract.price_micros != null) return method.repriceFixed;
  return contract.mode === "nl" ? method.repriceNl : method.repriceDaily;
}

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
    </fieldset>` : ""}
    ${dual(draft.method) ? `<label class="oq-contract-field">
      <span><input type="checkbox" data-oq-correction-field="estimate"${draft.estimate ? " checked" : ""}${disabled(locked)}>
      ${escapeHtml(t("tariffCorrection.estimateRemainder"))}</span>
      <small>${escapeHtml(t("tariffCorrection.hourlyHelp"))}</small></label>` : canReprice(contract) ? "" : `<p>${escapeHtml(t("tariffCorrection.fillHelp"))}</p>`}
  </div>`;
}

function totals(result, rule) {
  if (!result) return "";
  const { original_pico: booked, corrected_pico: corrected, covered, days, priced_units: priced, unpriced_units: missing } = result;
  const estimated = result.estimated_units > 0 || rule.carrier === "gas" || average(rule.method) || (dual(rule.method) && !rule.basis);
  const complete = covered === days;
  const fill = !reprice(rule.method);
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
  const comparable = complete && missing === 0 && result.original_days === days && result.corrected_days === days &&
    booked !== null && corrected !== null && result.difference_pico !== null;
  const originalPrice = complete && booked !== null && Number.isSafeInteger(priced) && priced > 0
    ? t("costs.bookedAverage", { price: rate(Number(booked) / priced, rule.carrier) }) : t("tariffCorrection.originalSource");
  const original = amount("tariffCorrection.original", booked, result.original_days, rule.carrier === "gas");
  const hasBreakdown = dual(rule.method) && "hourly_pico" in result;
  const additions = hasBreakdown
    ? amount("tariffCorrection.measuredHours", result.hourly_pico, result.hourly_days, false)
      + (result.estimated_days ? amount(fill ? "tariffCorrection.estimatedDays" : "tariffCorrection.estimatedRepriceDays", result.estimated_pico, result.estimated_days, true) : "")
    : amount("tariffCorrection.extra", corrected, result.corrected_days, estimated);
  const values = fill ? original + additions
      + amount("tariffCorrection.after", total, covered, estimated && corrected !== null)
    : original + amount("tariffCorrection.afterReview", corrected, result.corrected_days, estimated)
      + (hasBreakdown ? additions : "")
      + (comparable ? amount("tariffCorrection.difference", result.difference_pico, days, estimated) : "");
  const notice = !complete ? t("tariffCorrection.skipped", { count: days - covered, days })
    : fill && corrected === null && !result.corrected_days ? t("tariffCorrection.nothing")
      : result.status === "preview" && !result.can_confirm ? t("tariffCorrection.noPreview") : "";
  return `${volumes ? `<p>${escapeHtml(volumes)}</p>` : ""}
    <dl class="oq-correction-totals">${values}</dl>
    ${calculation ? `<p class="oq-contract-summary">${escapeHtml(calculation)}</p>` : ""}
    ${!fill && !comparable ? `<small>${escapeHtml(t("tariffCorrection.notComparable"))}</small>` : ""}
    ${booked !== null ? `<small>${escapeHtml(originalPrice)}</small>` : ""}
    ${rule.carrier === "gas" ? `<small>${escapeHtml(t("tariffCorrection.gasEstimate"))}</small>` : ""}
    ${notice ? `<p class="oq-contract-alert">${escapeHtml(notice)}</p>` : ""}`;
}

function supplementPreview(result, rule) {
  const { corrected_pico: corrected, original_pico: booked, corrected_days: addedDays, covered, days } = result;
  const units = result.measured_units + result.estimated_units;
  const carrier = rule.carrier;
  const volume = quantity(units, carrier);
  const period = rulePeriod(rule);
  const locale = getIntlLocale();
  const euros = pico => correctionEuros(pico, locale);
  const amount = euros(corrected);
  const estimated = carrier === "gas" || result.estimated_units > 0 || average(rule.method);
  if (amount === null || !units || !addedDays) return {
    title: t("tariffCorrection.fillTitle"),
    markup: `<p>${escapeHtml(period)}</p><p>${escapeHtml(t(covered < days
      ? "tariffCorrection.skipped" : result.unpriced_units > 0 ? "tariffCorrection.noPreview" : "tariffCorrection.nothing",
    { count: days - covered, days }))}</p>`,
  };
  const title = t(carrier === "gas" ? "tariffCorrection.addGasCost" : "tariffCorrection.addPowerCost", {
    amount: estimated ? `≈ ${amount}` : amount,
  });
  const price = rate(rule.price_micros, carrier);
  const priceInSentence = new Intl.NumberFormat(locale, { style: "currency", currency: "EUR", maximumFractionDigits: 6 })
    .format(rule.price_micros / 1e6);
  const dualRate = dual(rule.method);
  const remaining = result.unpriced_units - units;
  const total = booked !== null && covered === days && remaining === 0
    ? euros(String(BigInt(booked) + BigInt(corrected))) : null;
  const count = new Intl.NumberFormat(locale).format(addedDays);
  const details = [];
  if (dualRate) {
    if (result.hourly_pico != null) details.push(`${t("tariffCorrection.measuredHours")} · ${euros(result.hourly_pico)}`);
    if (result.estimated_pico != null) details.push(`${t("tariffCorrection.estimatedDays")} · ${euros(result.estimated_pico)}`);
  } else if (BigInt(units) * BigInt(rule.price_micros) === BigInt(corrected)) {
    details.push(`${volume} × ${price} = ${amount}`);
  }
  if (total !== null) details.push(t("tariffCorrection.supplementTotal", {
    booked: euros(booked), amount, total: estimated ? `≈ ${total}` : total,
  }));
  return { title, markup: `<p>${escapeHtml(t(dualRate ? "tariffCorrection.supplementDual"
    : average(rule.method) ? "tariffCorrection.supplementAverage" : "tariffCorrection.supplementPrice",
  { volume, price: priceInSentence, unit: carrier === "gas" ? "m³" : "kWh", rates: dualRate ? priceSource(rule) : "" }))}</p>
    <p>${escapeHtml(period)}. ${escapeHtml(t(addedDays === 1 ? "tariffCorrection.supplementDay" : "tariffCorrection.supplementDays", { count }))}</p>
    ${carrier === "gas" ? `<p>${escapeHtml(t("tariffCorrection.gasEstimate"))}</p>` : ""}
    ${covered < days ? `<p>${escapeHtml(t("tariffCorrection.skipped", { count: days - covered, days }))}</p>` : ""}
    ${remaining > 0 ? `<p>${escapeHtml(t("tariffCorrection.supplementRemaining", { volume: quantity(remaining, carrier) }))}</p>` : ""}
    ${!result.can_confirm ? `<p class="oq-contract-alert">${escapeHtml(t("tariffCorrection.noPreview"))}</p>` : ""}
    ${details.length ? `<details><summary>${escapeHtml(t("tariffCorrection.view"))}</summary>
      ${details.map(line => `<p>${escapeHtml(line)}</p>`).join("")}</details>` : ""}
    <p>${escapeHtml(t("tariffCorrection.supplementNote"))}</p>` };
}

function actionLabel(row) {
  return t(reprice(row.method) ? "tariffCorrection.replace" : "tariffCorrection.fill");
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
  const { plan, draft, busy, result, selected, status, removing, retry, contracts } = session;
  const labels = {
    averageRequired: t("tariffCorrection.averageRequired"), full: t("tariffCorrection.full"),
    conflict: t("tariffCorrection.conflict"), invalid: t("tariffCorrection.invalid"), stale: t("tariffCorrection.stale"),
    unavailable: t("tariffCorrection.unavailable"), unconfirmed: t("tariffCorrection.unconfirmed"),
    busy: t("contractPlan.busy"), saved: t("tariffCorrection.saved"), unchanged: t("tariffCorrection.unchanged"),
    undone: t("tariffCorrection.undone"),
  };
  const focusRule = selected || (result && draft && draftRule(draft));
  const supplement = draft && !selected && result && focusRule && !reprice(focusRule.method)
    ? supplementPreview(result, focusRule) : null;
  const detached = selected?.from_contract && !contractFor(selected);
  const step = removing ? "tariffCorrection.remove" : selected ? "tariffCorrection.detail"
    : result && focusRule && reprice(focusRule.method) ? "tariffCorrection.repriceTitle"
    : session.review ? "tariffCorrection.reviewTitle" : session.gap ? "tariffCorrection.fillTitle"
      : session.savedOnly ? "tariffCorrection.savedList" : result ? "tariffCorrection.previewTitle"
        : draft ? "tariffCorrection.period" : "tariffCorrection.title";
  const reviewToggle = session.review && draft && result && !retry && !draft.contract.mode
    && (result.priced_units > 0 || reprice(draft.method));
  const message = busy ? t("common.busy") : labels[status];
  const toggle = reviewToggle ? button("toggle-review", t(reprice(draft.method)
    ? "tariffCorrection.fill" : "tariffCorrection.alsoReprice"), busy) : "";
  const listing = !session.management && plan && (session.savedOnly
    ? listSection(plan.rules, true, busy || retry) || `<p>${escapeHtml(t("tariffCorrection.noSaved"))}</p>`
    : listSection(contracts, false, busy || retry) + listSection(plan.rules, true, busy || retry));
  const body = `<div class="oq-correction-body" id="oq-contract-step" tabindex="-1">
    ${message ? `<p role="status">${escapeHtml(message)}</p>` : ""}
    ${focusRule && !supplement ? `<strong>${escapeHtml(ruleLabel(focusRule))}</strong><span>${escapeHtml(actionLabel(focusRule))}</span>` : ""}
    ${detached && !removing ? `<p class="oq-contract-alert">${escapeHtml(t(session.catalogUnavailable ? "tariffCorrection.noCatalog" : "tariffCorrection.detached"))}</p>` : ""}
    ${session.review && result && !removing ? button("review-dates", t("tariffCorrection.reviewDates"), busy) : ""}
    ${removing ? `<p>${escapeHtml(t("tariffCorrection.removeConfirm"))}</p>`
      : supplement ? supplement.markup + (session.gap && average(draft.method)
        ? button("back", t("tariffCorrection.editManual"), busy) : "") + toggle
        : result ? totals(result, focusRule) + toggle
        : draft ? form(draft, busy || retry) : !selected && !session.review && !session.gap ? listing || "" : ""}
    </div>`;
  const back = button("back", t("common.back"), busy);
  const actions = retry ? button("load", t("common.retry"), busy, true)
    : removing ? back + button("undo", t("tariffCorrection.remove"), busy)
      : selected ? (session.management ? button("close", t("common.close"), busy) : back) + button("remove", t("tariffCorrection.remove"), busy)
        : draft ? (session.review || session.gap ? button("close", t("common.cancel"), busy) : back) + (result?.can_confirm
          ? button("apply", t(reprice(draft.method) ? "tariffCorrection.saveReplace" : "tariffCorrection.saveExtra"), busy, true)
          : !result ? button("preview", t("tariffCorrection.preview"), busy, true) : "")
          : "";
  return renderModalShell({
    modalId: modal, titleId: "oq-corrections-title", kicker: t(session.management ? "settingsGroups.tariffs" : "navigation.results"), title: supplement?.title ?? t(step),
    modalClass: "oq-helper-modal--scrollable oq-contracts oq-corrections" + (supplement ? " oq-supplement-preview" : ""),
    copy: !draft && !selected && !session.review && !session.gap && !session.savedOnly ? t("tariffCorrection.intro")
      : result?.can_confirm && draft && !supplement ? t("tariffCorrection.previewNote") : "",
    closeAction: busy ? "" : "close-tariff-corrections", closeLabel: t("common.close"), bodyMarkup: body, actions,
  });
}

function clear(current) {
  Object.assign(current, { selected: null, draft: null, result: null, status: null, removing: false, direct: false });
}

function openGap(gap, catalogRevision) {
  session = { gap, catalogRevision, management: isTariffHistoryOpen() };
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
    refreshAfterCorrection(current);
  }
  if (current.catalogUnavailable || catalog.revision !== current.catalogRevision || through >= catalog.today)
    return failed("stale");
  if (plan.rules.some(row => row.carrier === carrier && row.start <= through && row.until > start)) return failed("conflict");
  if (plan.rules.length >= 16) return failed("full");
  const existing = contracts.find(row => row.carrier === carrier && row.start <= through && row.through >= start);
  if (!existing) {
    addHistoricalRate(catalog, gap, (next, from, to) => {
      refreshAfterCorrection(current);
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
  if (average(current.draft.method) && !current.draft.price.trim()) return { status: "averageRequired" };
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

function refreshAfterCorrection(current) {
  if (current.management) void refreshManagement();
  else void refreshEnergyHistoryData({ force: true }).then(() => render());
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
      current.catalogUnavailable = !catalog?.available || !catalog.today;
      current.contractRevision = catalog?.revision;
      current.contracts = current.catalogUnavailable ? [] : historicalContractRanges(catalog);
      if (current.savedEntry && session === current && state.systemModal === modal) {
        const { revision, index } = current.savedEntry;
        if (corrections.revision !== revision || !corrections.rules[index]) {
          current.status = "stale";
          refreshAfterCorrection(current);
        } else {
          current.selected = corrections.rules[index];
          const result = await runCorrection(corrections, "read", { rule: current.selected });
          if (result.status === "saved_result") current.result = result;
          else current.status = result.status;
        }
      } else if (current.gap && session === current && state.systemModal === modal) {
        const rule = linkGap(current, catalog);
        if (rule) {
          const preview = await runCorrection(corrections, "preview", { rule, contractRevision: catalog.revision });
          if (preview.status === "preview") current.result = preview;
          else current.status = preview.status;
        }
      } else if (current.review && session === current && state.systemModal === modal) {
        const { carrier, start, revision } = current.review;
        const chosen = current.contracts.find(contract => contract.carrier === carrier && contract.start === start);
        if (!chosen || catalog?.revision !== revision) current.status = "stale";
        else {
          current.draft = contractDraft(chosen);
          if (!dual(current.draft.method) && !average(current.draft.method)) await previewReview(current);
        }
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
        if (management) void refreshManagement();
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

export function openHistoricalReview(carrier, start, revision) {
  session = { review: { carrier, start, revision } };
  state.systemModal = modal;
  void operation(session, "load");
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
      if (input.value === "replace") draft.method = replacementMethod(draft.contract);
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
  if (mode === "retry-history" && isTariffHistoryOpen()) {
    void refreshManagement();
    render();
    return true;
  }
  if (mode === "open-saved" && !session?.busy && isTariffHistoryOpen() && management?.plan) {
    const index = Number(launcher?.dataset.index);
    if (!management.plan.rules[index]) return true;
    session = { management: true, savedOnly: true, savedEntry: { index, revision: management.plan.revision } };
    state.systemModal = modal;
    void operation(session, "load");
    return true;
  }
  if (mode === "link" && !session?.busy) {
    const index = getUnpricedHistory();
    const gap = index.periods[Number(launcher?.dataset.index)];
    if (gap && index.revision === Number(launcher.dataset.revision)) openGap(gap, index.catalogRevision);
    return true;
  }
  if (mode === "open" && !session?.busy) {
    session = {};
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
  if (mode === "back" && current.draft && !current.result && current.direct)
    return handleTariffCorrectionAction("close-tariff-corrections", launcher);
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
  } else if (mode === "toggle-review" && current.review && current.result && !current.draft?.contract.mode) {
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
    const command = previewCommand(current);
    if (command.status) current.status = command.status;
    else if (mode === "preview" || current.result?.can_confirm) {
      void operation(current, mode === "preview" ? "preview" : "confirm",
        { ...command, preview: current.result?.ticket });
      return true;
    }
  }
  if (session) renderAndFocus("step");
  else render();
  return true;
}
