import { renderOqIcon } from "../core/config.js";
import { escapeHtml } from "../core/html.js";
import { renderModalShell } from "../core/modal-shell.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { legacyTariffRate, tariffSource } from "../core/tariff-source.js";
import { tariffWorkspace, updateTariffWorkspace, CONTRACT_LIMIT, contractThrough, contractDateInput, contractDateKey, currentContract, dayBefore, expiredContract, parseContractPrice, resetTariffCatalog, saveContractChange } from "../core/tariff-contracts.js";
import { getIntlLocale, t } from "../i18n/index.js";

const modal = "tariff-contracts";
const carriers = ["electricity", "gas"];
const name = carrier => t(carrier === "both" ? "contractPlan.both" : carrier === "gas" ? "costs.gasProduct" : "costs.electricityProduct");
const carrierIcon = carrier => renderOqIcon(carrier === "gas" ? "flame" : "zap");
const disabled = value => value ? " disabled" : "";
let session;

const statuses = { removed: "contractPlan.removed", stopped: "contractPlan.stopped", keepPast: "contractPlan.keepPast", keepCurrent: "contractPlan.keepCurrent", activated: "contractPlan.activated", saved: "contractPlan.saved", stale: "contractPlan.stale", invalid: "contractPlan.invalid",
  saving: "contractPlan.saving", unchanged: "contractPlan.unchanged", conflict: "contractPlan.conflict",
  dates: "contractPlan.dates", price: "contractPlan.invalidPrice", hours: "costs.offPeakEqualHours",
  full: "contractPlan.full", clock_unavailable: "contractPlan.clock_unavailable", busy: "contractPlan.busy",
  storage_unavailable: "contractPlan.storage_unavailable", unconfirmed: "contractPlan.unconfirmed" };

function button(action, label, off, primary, attributes = "") {
  return `<button type="button" class="oq-helper-button ${primary ? "oq-helper-button--primary" : "oq-helper-button--ghost"}"
    data-oq-action="${action}"${disabled(off)} ${attributes}>${escapeHtml(label)}</button>`;
}

function dateLabel(date) {
  return new Intl.DateTimeFormat(getIntlLocale(), { dateStyle: "medium", timeZone: "UTC" })
    .format(new Date(`${contractDateInput(date)}T00:00:00Z`));
}

function rangeLabel(row, next) {
  const start = dateLabel(row.start);
  const end = contractThrough(row, next);
  return end ? t("contractPlan.range", { start, end: dateLabel(end) }) : t("contractPlan.noEnd", { start });
}

function priceLabel(micros) {
  return new Intl.NumberFormat(getIntlLocale(), { minimumFractionDigits: 2, maximumFractionDigits: 6 })
    .format(micros / 1e6);
}

function rateLabel(carrier, row) {
  const unit = carrier === "gas" ? "€/m³" : "€/kWh";
  if (row.mode === "dynamic") return `${escapeHtml(t("costs.sourceDynamic"))}
    · ${escapeHtml(t("electricityTariffs.fee"))} <b>${priceLabel(row.fee_micros)} ${unit}</b>`;
  if (row.mode) return `${escapeHtml(t("contractPlan.dual"))}
    <b>${priceLabel(row.normal_micros)} / ${priceLabel(row.off_micros)} ${unit}</b>
    <small>${escapeHtml(t(row.mode === "nl" ? "contractPlan.nl" : "contractPlan.daily"))} · ${hour(row.off_start)}–${hour(row.off_end)}</small>`;
  return `${escapeHtml(t("contractPlan.fixed"))} <b>${priceLabel(row.price_micros)} ${unit}</b>`;
}

export function renderTariffWorkspace(plan, sources, chart) {
  const actions = (carrier, row) => {
    const index = plan.timelines[carrier].indexOf(row);
    const attrs = `data-carrier="${carrier}" data-start="${row.start}" data-index="${index}"`;
    const context = escapeHtml(`${name(carrier)} · ${dateLabel(row.start)}`);
    const action = (id, label, extra = "") => button(id, label, false, false,
      `${attrs} ${extra} aria-label="${escapeHtml(label)} · ${context}"`);
    return `<div class="oq-contract-actions">
      ${action("open-tariff-contracts", t("contractPlan.edit"))}
      ${action("open-tariff-contracts", t("contractPlan.removeShort"), 'data-secondary data-remove="1"')}</div>`;
  };
  const card = carrier => {
    const rows = plan.timelines[carrier];
    const current = currentContract(rows, plan.today);
    const past = rows.filter((_, i) => expiredContract(rows, i, plan.today)).reverse();
    const planned = rows.filter(row => row.start > plan.today);
    const period = row => escapeHtml(rangeLabel(row, rows[rows.indexOf(row) + 1]));
    const item = (row, { inactive = false, showRate = true, note = "" } = {}) => `<div class="oq-rate-entry"><div>
      ${inactive ? `<small>${escapeHtml(t("contractPlan.inactive"))}</small>` : ""}
      <strong>${period(row)}</strong>
      ${showRate ? `<span class="oq-contract-price">${rateLabel(carrier, row)}</span>` : ""}
      ${note ? `<small>${escapeHtml(note)}</small>` : ""}</div>${actions(carrier, row)}</div>`;
    const active = plan.using[carrier];
    const managed = plan.live[carrier].managed;
    const end = current && contractThrough(current, planned[0]);
    const next = planned[0];
    const startsNext = next && next.scheduled &&
      end === dayBefore(next.start);
    const stops = active && end && !startsNext;
    return `<section class="oq-tariff-product">
      <div class="oq-contract-heading"><h3>${carrierIcon(carrier)}${escapeHtml(name(carrier))}</h3>
        <span class="oq-contract-state${active ? " is-current" : ""}">${escapeHtml(t(active ? "contractPlan.inUse"
          : managed ? "contractPlan.inactive" : "contractPlan.regular"))}</span></div>
      ${active ? `<span class="oq-rate-kind">${escapeHtml(t(!current.mode ? "contractPlan.fixed"
        : current.mode === "dynamic" ? "costs.sourceDynamic" : "contractPlan.dual"))}</span>` : ""}
      ${sources[carrier]}
      ${!managed ? `<div class="oq-contract-actions">${button("open-tariff-contracts", t("contractPlan.addPeriod"),
        !plan.today, false, `data-carrier="${carrier}" aria-label="${escapeHtml(t("contractPlan.addPeriod"))} · ${escapeHtml(name(carrier))}"`)}</div>` : ""}
      ${current ? item(current, { inactive: !active, showRate: !active || Boolean(current.mode),
        note: stops ? t("contractPlan.noNext", { date: dateLabel(end) }) : "" }) : ""}
      ${planned.length ? `<h4>${escapeHtml(t("contractPlan.planned"))}</h4>${planned.map(row => item(row, {
        note: t(row.scheduled ? "contractPlan.scheduled" : "contractPlan.manualStart"),
      })).join("")}` : ""}
      ${past.length ? `<details data-rate-panel="past-${carrier}"><summary>${escapeHtml(t("contractPlan.past"))} (${past.length})</summary>${past.map(row => item(row)).join("")}</details>` : ""}
    </section>`;
  };
  return `<div class="oq-tariff-layout oq-contracts oq-rates">
    <div class="oq-contract-heading oq-settings-section-head"><h3>${escapeHtml(t("contractPlan.rates"))}</h3>
      <div class="oq-contract-actions">${button("open-tariff-contracts", t("contractPlan.newRate"), !plan.today, true)}</div></div>
    ${tariffWorkspace.notice ? `<p role="status">${escapeHtml(t(statuses[tariffWorkspace.notice]))}</p>` : ""}
    <div class="oq-tariff-products">${carriers.map(card).join("")}</div>${chart}</div>`;
}

const pad = n => String(n).padStart(2, "0");
const hour = n => pad(n) + ":00";
export const dateText = key => contractDateInput(key).split("-").reverse().join("-");

export function typedContractDate(text) {
  const value = String(text || "").trim();
  const match = /^(\d{1,2})[-./](\d{1,2})[-./](\d{4})$/.exec(value) || /^(\d{2})(\d{2})(\d{4})$/.exec(value);
  return contractDateKey(match ? `${match[3]}-${pad(match[2])}-${pad(match[1])}` : value);
}

function dateField(draft, key, label, busy) {
  const id = "oq-contract-field-" + key;
  return `<div class="oq-contract-field"><label for="${id}">${escapeHtml(label)}</label>
    <div class="oq-contract-date">
      <input type="text" id="${id}" data-oq-contract-field="${key}" inputmode="numeric" autocomplete="off"
        class="oq-helper-input" value="${escapeHtml(draft[key] || "")}" placeholder="${t("contractPlan.dateHint")}"${disabled(busy)}>
      <button type="button" data-oq-action="calendar-tariff-contract" data-field="${key}" aria-expanded="${draft.calendar === key}"
        aria-label="${escapeHtml(t("contractPlan.calendar") + " · " + label)}"${disabled(busy)}>
        <svg aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round">
          <rect x="3" y="5" width="18" height="16" rx="3"/><path d="M7 3v4m10-4v4M3 10h18"/></svg>
      </button>
    </div></div>`;
}

function select(key, label, values, active, busy, format = String) {
  return `<label class="oq-contract-field">${escapeHtml(label)}
    <select class="oq-helper-input" id="oq-contract-field-${key}" data-oq-contract-field="${key}"${disabled(busy)}>
      ${values.map(v => `<option value="${v}"${v === active ? " selected" : ""}>${escapeHtml(format(v))}</option>`).join("")}
    </select></label>`;
}

function calendar(draft, today, busy) {
  const { month, year } = draft;
  const count = new Date(Date.UTC(year, month, 0)).getUTCDate();
  const offset = (new Date(Date.UTC(year, month - 1, 1)).getUTCDay() + 6) % 7;
  const selected = typedContractDate(draft[draft.calendar]);
  const range = (n, start = 1) => Array.from({ length: n }, (_, i) => i + start);
  const names = option => new Intl.DateTimeFormat(getIntlLocale(), { ...option, timeZone: "UTC" });
  const months = names({ month: "long" }), weekdays = names({ weekday: "short" });
  return `<div class="oq-contract-calendar">
    <div class="oq-contract-dates">
      ${select("month", t("contractPlan.month"), range(12), month, busy, m => months.format(Date.UTC(year, m - 1, 1)))}
      ${select("year", t("contractPlan.year"), range(88, 2019), year, busy)}
    </div>
    <div class="oq-contract-days">
      ${range(7).map(day => `<span>${weekdays.format(Date.UTC(2024, 0, day))}</span>`).join("")}
      ${"<span></span>".repeat(offset)}
      ${range(count).map(day => {
        const date = year * 10000 + month * 100 + day;
        return `<button type="button" data-oq-action="day-tariff-contract" data-day="${date}" aria-label="${dateLabel(date)}"
          aria-pressed="${date === selected}"${date === today ? ' aria-current="date"' : ""}${disabled(busy)}>${day}</button>`;
      }).join("")}
    </div>
  </div>`;
}

function rateFields(draft, carrier, both, busy) {
  const unit = carrier === "gas" ? "€/m³" : "€/kWh";
  const type = draft[carrier + "Type"] || "fixed";
  const types = carrier === "gas" ? ["fixed", "dynamic"] : ["fixed", "dual", "dynamic"];
  const labels = { fixed: t("contractPlan.fixed"), dual: t("contractPlan.dual"), dynamic: t("costs.sourceDynamic") };
  const price = (key, label) => `<label class="oq-contract-field">${escapeHtml(label)}
    <input id="oq-contract-field-${key}" class="oq-helper-input" type="text" inputmode="decimal"
      data-oq-contract-field="${key}" value="${escapeHtml(draft[key] || "")}"${disabled(busy)}></label>`;
  const hours = Array.from({ length: 24 }, (_, i) => i);
  const mode = draft.schedule || "nl";
  return `<fieldset class="oq-contract-rate"><legend>${escapeHtml(both ? name(carrier) : t("contractPlan.rateType"))}</legend>
    <div class="oq-contract-choice">${types.map(v => `<label>
      <input type="radio" name="oq-${carrier}-type" id="oq-contract-${carrier}-${v}" value="${v}"
        data-oq-contract-field="${carrier}Type"${type === v ? " checked" : ""}${disabled(busy)}>
      <span>${escapeHtml(labels[v])}</span></label>`).join("")}</div>
    ${type === "fixed" ? price(carrier, t("contractPlan.price", { unit }))
    : type === "dynamic" ? `${price(carrier + "Fee", t("contractPlan.fee", { unit }))}
      <p>${escapeHtml(t("contractPlan.dynamicNote"))}</p>`
    : `<div class="oq-contract-dates">
        ${price("normal", t("costs.normalTariff") + " (€/kWh)")}${price("off", t("costs.offPeakTariff") + " (€/kWh)")}
      </div>
      ${select("schedule", t("contractPlan.schedule"), ["nl", "daily"], mode, busy, v => t(v === "nl" ? "contractPlan.nl" : "contractPlan.daily"))}
      <div class="oq-contract-dates">
        ${select("offStart", t("costs.offPeakStart"), hours, Number(draft.offStart ?? 23), busy, hour)}
        ${select("offEnd", t("costs.offPeakEnd"), hours, Number(draft.offEnd ?? 7), busy, hour)}
      </div>
      ${mode === "nl" ? `<p>${escapeHtml(t("contractPlan.nlNote"))}</p>` : ""}`}
  </fieldset>`;
}

function rateDraft(carrier, row) {
  if (!row.mode) return { [carrier]: priceLabel(row.price_micros) };
  if (row.mode === "dynamic") return { [carrier + "Type"]: "dynamic", [carrier + "Fee"]: priceLabel(row.fee_micros) };
  return { electricityType: "dual", schedule: row.mode, normal: priceLabel(row.normal_micros), off: priceLabel(row.off_micros),
    offStart: row.off_start, offEnd: row.off_end };
}

function readRate(draft, carrier) {
  const type = draft[carrier + "Type"];
  if (type === "dynamic") {
    const fee = parseContractPrice(draft[carrier + "Fee"]);
    return fee !== null && fee >= 0 ? { mode: "dynamic", fee_micros: fee } : null;
  }
  if (type === "dual") {
    const normal = parseContractPrice(draft.normal), off = parseContractPrice(draft.off);
    if (carrier !== "electricity" || normal === null || off === null) return null;
    return { mode: draft.schedule || "nl", normal_micros: normal, off_micros: off,
      off_start: Number(draft.offStart ?? 23), off_end: Number(draft.offEnd ?? 7) };
  }
  const price = parseContractPrice(draft[carrier]);
  return price === null ? null : { price_micros: price };
}

function includesToday(draft, plan) {
  const from = typedContractDate(draft.start);
  const through = typedContractDate(draft.through);
  return !!(plan.today && from && from <= plan.today && (!draft.through?.trim() || through >= plan.today));
}

function canUse(draft, plan) {
  const from = typedContractDate(draft.start);
  const selected = draft.carrier === "both" ? carriers : [draft.carrier];
  if (draft.pastStart || draft.cancel || !includesToday(draft, plan)) return false;
  if (draft.index < 0 && selected.some(carrier => plan.using[carrier])) return false;
  return selected.every(carrier => !plan.timelines[carrier].some((row, i) =>
    draft.index !== i && row.start >= from && row.start <= plan.today));
}

function canFollow(draft, plan) {
  const start = typedContractDate(draft.start);
  return start > plan.today && !draft.pastStart && (!draft.current || draft.active);
}

function canStop(draft, plan) {
  if (!draft.active) return false;
  const from = typedContractDate(draft.start), through = typedContractDate(draft.through);
  return from && from <= plan.today && through >= from && through < plan.today;
}

const removable = draft => draft.index >= 0;

// This entry from Verbruik can only add a closed interval for one carrier.
export function addHistoricalRate(plan, gap, saved) {
  const { carrier, start, through } = gap;
  if (session?.busy || !plan.today || through >= plan.today) return;
  session = { plan, saved, draft: { gap, carrier, index: -1, start: dateText(start), through: dateText(through) } };
  state.systemModal = modal;
  renderAndFocus("editor-title");
}

function actions(draft, plan, busy) {
  if (draft.gap) return button("discard-tariff-contract", t("common.cancel"), busy)
    + button("save-tariff-contract", t("tariffCorrection.saveRate"), busy, true);
  if (draft.cancel) return button("discard-tariff-contract", t("common.cancel"), busy, false, 'id="oq-contract-back"')
    + button("confirm-remove-tariff-contract", t(draft.active ? "contractPlan.removeActive" : "contractPlan.remove"), busy);
  const cancel = button("discard-tariff-contract", t("common.cancel"), busy);
  if (canStop(draft, plan)) return cancel + button("stop-tariff-contract", t("contractPlan.stop"), busy, true);
  if (canFollow(draft, plan))
    return cancel + button("save-tariff-contract", t("common.save"), busy, true);
  const offer = canUse(draft, plan);
  if (offer || (!draft.pastStart && includesToday(draft, plan)) || draft.active)
    return cancel + button("use-tariff-contract", t("common.save"), busy || !offer, true);
  return cancel + button("save-tariff-contract", t("common.save"), busy, true);
}

function periodHints(draft, plan) {
  if (draft.gap) return '<p>' + escapeHtml(t("tariffCorrection.closedOnly")) + '</p>';
  const from = typedContractDate(draft.start);
  if (!from) return "";
  const through = typedContractDate(draft.through);
  const selected = draft.carrier === "both" ? carriers : [draft.carrier];
  let current = false;
  const hints = selected.flatMap(carrier => {
    const rows = plan.timelines[carrier].filter((_, i) => i !== draft.index);
    const previous = rows.filter(row => row.start < from).at(-1);
    const next = rows.find(row => row.start > from);
    const messages = [];
    if (from <= plan.today && (draft.through ? through >= plan.today : !next || next.start > plan.today)) current = true;
    if (previous && (!previous.through || (from > plan.today && previous.through >= from))) messages.push(t("contractPlan.successor", { carrier: name(carrier), date: dateLabel(from) }));
    if (next && (!draft.through || (next.scheduled && through >= next.start))) messages.push(t("contractPlan.bound", { carrier: name(carrier), date: dateLabel(dayBefore(next.start)) }));
    return messages;
  });
  if (canFollow(draft, plan)) {
    hints.push(t("contractPlan.scheduledNote", { date: dateLabel(from) }));
    if (draft.active) {
      const rows = plan.timelines[draft.carrier];
      const next = rows.find(row => row.start > plan.today && row.start < from);
      const end = contractThrough(rows[draft.index], next || { start: from });
      hints.push(t(end === dayBefore(from) ? "contractPlan.keepUntilSwitch" : "contractPlan.activeUntil",
        { date: dateLabel(end) }));
    }
    return hints.map(message => `<p>${escapeHtml(message)}</p>`).join("");
  }
  if (draft.pastStart) hints.push(t("contractPlan.pastNote"));
  else if (canStop(draft, plan)) hints.push(t("contractPlan.stopNote"));
  else if (draft.active && !canUse(draft, plan)) hints.push(t("contractPlan.keepCurrent"));
  else if (current) hints.push(t(canUse(draft, plan)
    ? "contractPlan.saveActiveNote"
    : "contractPlan.existingActiveNote"));
  return hints.map(message => `<p>${escapeHtml(message)}</p>`).join("") +
    (current && !draft.current && !draft.pastStart && from < plan.today ? button("past-tariff-contract", t("contractPlan.pastOnly"), session.busy) : "");
}


export function periodFields(draft, today, busy, throughLabel) {
  return `<div class="oq-contract-dates">
      ${dateField(draft, "start", t("contractPlan.start"), busy)}
      ${dateField(draft, "through", throughLabel, busy)}
    </div>
    ${draft.calendar ? calendar(draft, today, busy) : ""}`;
}

function removal(draft, rows) {
  const { carrier, index, active } = draft;
  const previous = rows[index - 1], row = rows[index], next = rows[index + 1];
  const extendsPrevious = previous && !previous.through;
  const consequence = extendsPrevious ? t("contractPlan.extend", { range: rangeLabel(previous, next) }) : "";
  return `<h3 id="oq-contract-editor-title" tabindex="-1">${escapeHtml(t("contractPlan.removeTitle"))}</h3>
    <div class="oq-contract-summary"><strong>${escapeHtml(name(carrier))} · ${escapeHtml(rangeLabel(row, next))}</strong>
      <span>${rateLabel(carrier, row)}</span></div>
    ${active ? `<p class="oq-contract-alert">${escapeHtml(t("contractPlan.removeWarning"))}</p>` : ""}
    ${consequence ? `<p>${escapeHtml(consequence)}</p>` : ""}
    <p>${escapeHtml(t("contractPlan.removeNote"))}</p>`;
}

function form(draft, plan, busy) {
  const selected = draft.carrier === "both" ? carriers : [draft.carrier];
  const rows = plan.timelines[draft.carrier];
  const editing = draft.index >= 0;
  if (draft.cancel) return removal(draft, rows);
  const title = draft.fromLegacy ? t("contractPlan.addCarrierPeriod", { carrier: name(draft.carrier) })
    : draft.gap ? name(draft.carrier) : editing
    ? t("contractPlan.editTitle", { carrier: name(draft.carrier) }) : t("contractPlan.add");
  const heading = `<div><h3 id="oq-contract-editor-title" tabindex="-1">${escapeHtml(title)}</h3>
    ${editing ? `<p>${escapeHtml(rangeLabel(rows[draft.index], rows[draft.index + 1]))}</p>` : ""}</div>`;
  return heading + `${editing || draft.gap || draft.fromLegacy ? "" : `<fieldset class="oq-contract-choice">
    <legend>${escapeHtml(t("tariffCorrection.carrier"))}</legend>
    ${[...carriers, "both"].map(carrier => `<label><input type="radio" name="oq-contract-carrier" id="oq-contract-choice-${carrier}"
      data-oq-contract-field="carrier" value="${carrier}"${carrier === draft.carrier ? " checked" : ""}${disabled(busy)}>
      <span>${escapeHtml(name(carrier))}</span></label>`).join("")}</fieldset>`}
    ${periodFields(draft, plan.today, busy, t(draft.gap ? "tariffCorrection.through" : "contractPlan.through"))}
    <div id="oq-contract-hints" aria-live="polite">${periodHints(draft, plan)}</div>
    ${selected.map(carrier => rateFields(draft, carrier, selected.length > 1, busy)).join("")}`;
}

export function renderContractPlanner() {
  if (state.systemModal !== modal || !session) return "";
  const { plan, draft, busy, message, reloadRequired, conflict } = session;
  const status = message ? t(statuses[message], conflict || {}) : busy ? t("common.loading") : "";
  const notice = status ? `<p id="oq-contract-notice" tabindex="-1" role="status">${escapeHtml(status)}</p>` : "";
  return renderModalShell({
    modalId: modal, titleId: "oq-contracts-title", kicker: t("costs.title"), title: t("contractPlan.rates"),
    modalClass: "oq-helper-modal--scrollable oq-contracts",
    closeAction: busy ? "" : "close-tariff-contracts", closeLabel: t("common.close"),
    bodyMarkup: session.rebuild ? `<p>${escapeHtml(t("contractPlan.rebuildDetail"))}</p>${notice}`
      : draft && !reloadRequired ? `<section class="oq-contract-editor" aria-labelledby="oq-contract-editor-title">
      ${form(draft, plan, busy)}
      ${notice}
      <div class="oq-contract-actions" id="oq-contract-buttons">${actions(draft, plan, busy)}</div>
      ${removable(draft) && !draft.cancel ? button("cancel-tariff-contract", t("contractPlan.remove"), busy, false, 'id="oq-contract-remove"') : ""}
    </section>` : notice,
    actions: reloadRequired ? button("reload-tariff-contracts", t("common.retry"))
      : session.rebuild ? button("close-tariff-contracts", t("common.cancel"), busy)
        + button("confirm-rebuild-tariff-catalog", t("contractPlan.rebuild"), busy, true) : "",
  });
}

// Move focus after the shell has restored the previous dialog's scroll position.
export function renderAndFocus(id) {
  render();
  if (id && state.root) window.requestAnimationFrame(() => {
    const target = state.root?.querySelector(`#oq-contract-${id}`);
    target?.focus({ preventScroll: true });
    const anchor = id === "field-month" ? target?.closest(".oq-contract-calendar") : target;
    anchor?.scrollIntoView({ block: "nearest" });
  });
}

async function save(current, { activate = false, stopUse = false, remove = false, review } = {}) {
  const { plan, draft } = current;
  if (!draft || !plan.today || current.reloadRequired || remove !== !!draft.cancel || (remove && !removable(draft))) return;
  const follow = !remove && canFollow(draft, plan);
  // Schedule a successor in the same commit, using the existing firmware route.
  // Removing the original row would stop the live rate before the switch.
  const retainActive = draft.active && follow;
  if (remove) stopUse = !!draft.active;
  const start = typedContractDate(draft.start), through = typedContractDate(draft.through);
  if (draft.gap && (activate || stopUse || remove || follow || draft.carrier !== draft.gap.carrier ||
      start < draft.gap.start || through < start || through > draft.gap.through || through >= plan.today)) {
    current.message = "dates";
    return renderAndFocus("notice");
  }
  const targets = draft.carrier === "both" ? carriers : [draft.carrier];
  const changes = {};
  const shouldUse = !remove && !stopUse && !draft.gap && !draft.pastStart &&
    includesToday(draft, plan);
  if ((stopUse && !remove && !canStop(draft, plan)) || ((activate || shouldUse) && !canUse(draft, plan)) ||
      (draft.active && !activate && !stopUse && !follow)) {
    current.message = "keepCurrent";
    renderAndFocus("notice");
    return;
  }
  activate ||= shouldUse;
  current.conflict = null;
  for (const carrier of targets) {
    if (remove) break;
    const existing = plan.timelines[carrier].filter((_, i) => retainActive || i !== draft.index);
    const rate = readRate(draft, carrier);
    const badDates = !start || (draft.through?.trim() && through < start);
    if (badDates || !rate || (rate.off_start !== undefined && rate.off_start === rate.off_end)) {
      current.message = badDates ? "dates" : !rate ? "price" : "hours";
      return renderAndFocus("notice");
    }
    const overlapping = existing.find(row => row.start === start ||
      (row.start < start ? !follow && row.through >= start : !row.scheduled && through >= row.start));
    if (overlapping) {
      current.conflict = { carrier: name(carrier), range: rangeLabel(overlapping) };
      current.message = "conflict";
      return renderAndFocus("notice");
    }
    if (existing.length >= CONTRACT_LIMIT) {
      current.message = "full";
      return renderAndFocus("notice");
    }
    changes[carrier] = { start, through, ...rate };
  }
  Object.assign(current, { busy: true, message: "saving" });
  render();
  const result = await saveContractChange({ ...plan, carrier: draft.carrier },
    changes[draft.carrier === "gas" ? "gas" : "electricity"], {
      gasRow: changes.gas, originalStart: retainActive ? 0 : plan.timelines[draft.carrier]?.[draft.index]?.start,
      use: stopUse ? "stop" : activate ? "now" : follow ? "schedule" : "",
    });
  const next = result.plan;
  const message = next && remove ? "removed" : next && stopUse ? "stopped" : next && activate ? "activated" : result.status;
  const reloadRequired = ["stale", "unconfirmed", "clock_unavailable", "storage_unavailable"].includes(message);
  Object.assign(current, { busy: false, message, reloadRequired });
  if (next && (!tariffWorkspace.plan || next.revision >= tariffWorkspace.plan.revision))
    updateTariffWorkspace(next, message);
  else if (!next && reloadRequired)
    updateTariffWorkspace(null);
  if (session !== current || state.systemModal !== modal) return;
  if (!next) return renderAndFocus("notice");
  if (review && result.status === "saved" && !remove && draft.pastStart) {
    const timeline = next.timelines[draft.carrier];
    const index = timeline.findIndex(row => row.start === start);
    const row = timeline[index];
    const end = row && contractThrough(row, timeline[index + 1]);
    if (row && end && end < next.today) {
      session = null;
      return review(draft.carrier, row.start, next.revision);
    }
  }
  session = null;
  state.systemModal = "";
  if (current.saved) return current.saved(next, start, through);
  render();
}

export function updateContractDraft(input) {
  const field = input.dataset.oqContractField;
  if (!field || state.systemModal !== modal) return false;
  const draft = session?.draft;
  if (state.systemModal === modal && draft && !session.busy && !draft.cancel) {
    if (field === "carrier" && (draft.gap || draft.fromLegacy || draft.index >= 0 || ![...carriers, "both"].includes(input.value))) return true;
    if (!["carrier", "start", "through", "month", "year", "electricityType", "gasType", "electricityFee", "gasFee",
      "schedule", "normal", "off", "offStart", "offEnd", ...carriers].includes(field)) return true;
    draft[field] = ["month", "year"].includes(field) ? Number(input.value) : input.value;
    session.message = "";
    state.root?.querySelector("#oq-contract-notice")?.remove();
    if (field === "start" || field === "through") {
      // Houd het veld, de selectie en de cursor intact terwijl iemand typt.
      const hints = state.root?.querySelector("#oq-contract-hints");
      if (hints) hints.innerHTML = periodHints(draft, session.plan);
      const buttons = state.root?.querySelector("#oq-contract-buttons");
      if (buttons) buttons.innerHTML = actions(draft, session.plan, false);
    } else if (["carrier", "electricityType", "gasType", "month", "year", "schedule"].includes(field)) render();
  }
  return true;
}

export function periodCalendarAction(action, launcher, draft, today) {
  let focus;
  if (action === "calendar-tariff-contract" && draft) {
    const field = launcher.dataset.field;
    if (!["start", "through"].includes(field)) return false;
    const date = typedContractDate(draft[field]) || typedContractDate(draft.start) || today;
    draft.calendar = draft.calendar === field ? null : field;
    draft.month = Math.floor(date / 100) % 100;
    draft.year = Math.floor(date / 10000);
    focus = draft.calendar ? "field-month" : "field-" + field;
  } else if (action === "day-tariff-contract" && draft?.calendar) {
    const date = Number(launcher.dataset.day);
    draft[draft.calendar] = dateText(date);
    focus = "field-" + draft.calendar;
    draft.calendar = null;
  }
  return focus;
}

async function rebuildCatalog(current) {
  current.busy = true;
  render();
  const result = await resetTariffCatalog(current.plan);
  current.busy = false;
  updateTariffWorkspace(result.plan ?? null, result.plan ? "saved" : "");
  if (session !== current || state.systemModal !== modal) return;
  if (result.plan) handleContractPlannerAction("close-tariff-contracts");
  else {
    current.message = statuses[result.status] ? result.status : "unconfirmed";
    current.reloadRequired = true;
    renderAndFocus("notice");
  }
}

export function handleContractPlannerAction(action, launcher, review) {
  if (action === "rebuild-tariff-catalog") {
    const plan = tariffWorkspace.plan;
    if (!session?.busy && plan?.resetCatalog && plan.today) {
      state.systemModal = modal;
      session = { plan, rebuild: true };
      render();
    }
    return true;
  }
  if (action === "open-tariff-contracts") {
    const plan = tariffWorkspace.plan;
    if (session?.busy || !plan?.available || !plan.today) return true;
    const { carrier, index, start } = launcher?.dataset || {};
    if (start && plan.timelines[carrier]?.[index]?.start !== Number(start)) return true;
    state.systemModal = modal;
    session = { plan };
    return handleContractPlannerAction(start ? "edit-tariff-contract" : "add-tariff-contract", launcher);
  }
  if (state.systemModal !== modal || !session || session.busy) return false;
  const { plan, draft, reloadRequired } = session;
  let focus;
  if (session.directRemoval && action === "discard-tariff-contract") action = "close-tariff-contracts";
  if (!session.directRemoval && draft?.cancel && action === "close-tariff-contracts" && !launcher) action = "discard-tariff-contract";
  if (action === "close-tariff-contracts" && !launcher && draft?.calendar) {
    focus = "field-" + draft.calendar;
    draft.calendar = null;
  } else if (action === "close-tariff-contracts") {
    state.systemModal = "";
    session = null;
  } else if (action === "reload-tariff-contracts") {
    updateTariffWorkspace(null);
    return handleContractPlannerAction("close-tariff-contracts", launcher);
  } else if (!reloadRequired && session.rebuild && action === "confirm-rebuild-tariff-catalog") {
    void rebuildCatalog(session);
    return true;
  } else if (reloadRequired || !plan?.today || session.rebuild) {
    return false;
  } else if (action === "add-tariff-contract" && !draft) {
    focus = "editor-title";
    const requested = launcher?.dataset.carrier;
    const fromLegacy = carriers.includes(requested) && !plan.live[requested].managed;
    const carrier = fromLegacy ? requested : "electricity";
    const rate = fromLegacy ? legacyTariffRate(carrier) : null;
    session.draft = { carrier, fromLegacy, index: -1, start: dateText(plan.today),
      ...(rate ? rateDraft(carrier, rate) : fromLegacy && tariffSource(carrier) === "Dynamic"
        ? { [carrier + "Type"]: "dynamic" } : {}) };
  } else if (action === "edit-tariff-contract" && !draft) {
    focus = "editor-title";
    const { carrier, index } = launcher?.dataset || {};
    const row = plan.timelines[carrier]?.[index];
    const current = row && currentContract(plan.timelines[carrier], plan.today) === row;
    const pastStart = row && expiredContract(plan.timelines[carrier], Number(index), plan.today) ? row.start : 0;
    if (row?.start > plan.today || current || pastStart) session.draft = {
      carrier, current, active: current && plan.using[carrier] === row.start, pastStart, index: Number(index), start: dateText(row.start),
      through: dateText(row.through), ...rateDraft(carrier, row) };
    if (launcher.dataset.remove === "1" && session.draft && removable(session.draft, plan)) {
      session.directRemoval = true;
      session.draft.cancel = true;
      focus = "back";
    }
  } else if (draft && !draft.cancel && (focus = periodCalendarAction(action, launcher, draft, plan.today))) {
    // De kalender houdt de focus binnen het actieve datumveld.
  } else if (action === "past-tariff-contract" && draft && !draft.current && !draft.pastStart) {
    draft.through = dateText(dayBefore(plan.today));
    draft.calendar = null;
  } else if (action === "cancel-tariff-contract" && draft && removable(draft)) {
    focus = "back";
    draft.calendar = null;
    draft.cancel = true;
  } else if (action === "discard-tariff-contract" && draft) {
    if (draft.cancel) {
      draft.cancel = false;
      focus = "remove";
    } else {
      return handleContractPlannerAction("close-tariff-contracts", launcher);
    }
  } else if (action === "confirm-remove-tariff-contract" && draft?.cancel) {
    void save(session, { remove: true });
    return true;
  } else if (["save-tariff-contract", "use-tariff-contract", "stop-tariff-contract"].includes(action)) {
    void save(session, { activate: action === "use-tariff-contract", stopUse: action === "stop-tariff-contract", review });
    return true;
  } else {
    return false;
  }
  if (session) Object.assign(session, { message: "", conflict: null });
  renderAndFocus(focus);
  return true;
}
