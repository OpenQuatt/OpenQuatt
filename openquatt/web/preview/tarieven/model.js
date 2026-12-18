import { contractDateInput as iso, contractDateKey, currentContract, dayBefore, CONTRACT_LIMIT } from "../../js/src/core/tariff-contracts.js";

// De demonstratie staat stil op 15 december 2026 om 12.00 uur in Amsterdam.
export let today = 20261215;
export let yesterday = dayBefore(today);
export const carriers = ["electricity", "gas"];
export const sample = () => ({
  electricity: [
    { start: 20250101, through: 20251231, price_micros: 250000 },
    { start: 20260101, through: 20261208, price_micros: 270000 },
    { start: 20261209, through: 20261211, mode: "daily", normal_micros: 300000, off_micros: 210000, off_start: 23, off_end: 7 },
    { start: 20261212, through: 20261231, mode: "dynamic", fee_micros: 20000 },
    { start: 20270101, through: 0, price_micros: 290000 }
  ],
  gas: [{ start: 20260101, through: 0, price_micros: 1240000 }],
  using: { electricity: 20261212, gas: 20260101 },
  saved: []
});

// Twee afzonderlijke Amsterdamse demodagen, per rij vier kwartierprijzen
// in cent/kWh. De actuele prijs en grafiek gebruiken hetzelfde kwartier.
const market = [
  17,16,16,15, 16,15,14,15, 14,13,14,13, 14,15,14,15,
  15,14,15,16, 16,17,18,17, 19,21,22,23, 24,25,27,29,
  28,31,29,27, 26,25,23,24, 23,22,20,19, 21,19,18,19,
  20,18,17,18, 19,17,16,18, 22,21,23,24, 25,26,28,27,
  29,31,33,32, 32,34,35,33, 31,32,29,28, 26,25,24,26,
  24,22,23,22, 23,21,20,22, 20,19,20,18, 18,17,16,15,
  15,14,13,12, 12,13,11,12, 12,10,11,10, 11,12,11,13,
  12,13,14,13, 15,16,17,16, 18,19,21,23, 24,26,27,25,
  24,26,24,23, 22,20,19,17, 16,17,15,13, 14,12,11,10,
  11,10,9,10, 12,11,13,12, 13,15,17,19, 20,22,24,26,
  27,29,28,31, 32,35,36,37, 34,35,32,31, 29,26,27,24,
  23,24,21,20, 19,20,18,17, 16,17,16,15, 14,13,12,13
];
const localHour = new Intl.DateTimeFormat("nl-NL", { timeZone: "Europe/Amsterdam", hour: "numeric", hourCycle: "h23" });
function midnight(day) {
  const utc = Date.parse(iso(day));
  return utc / 1000 - (+localHour.format(utc - 3600000) + 1) * 3600;
}

export function activeTariff(state, carrier, day = today) {
  const row = currentContract(state[carrier], day);
  // A future period is an explicit plan. A saved historical period cannot take over.
  return row && (row.start > today || row.start === state.using[carrier]) ? row : null;
}

export function activePrice(state, carrier, day = today, minute = 720) {
  const row = activeTariff(state, carrier, day);
  if (!row) return null;
  if (row.mode === "dynamic") {
    const base = carrier === "gas" ? 1140000 : market[(minute === 1439 ? quarterCount(day) - 1 : Math.floor(minute / 15)) % 96] * 10000;
    return base + row.fee_micros;
  }
  if (row.mode) return offPeak(row, day, Math.floor(minute / 60)) ? row.off_micros : row.normal_micros;
  return row.price_micros;
}

export const marketNow = market[48] * 10000;

export function nextDay(day) {
  return contractDateKey(new Date(Date.parse(iso(day)) + 864e5).toISOString().slice(0, 10));
}

function quarterCount(day) {
  return (midnight(nextDay(day)) - midnight(day)) / 900;
}

export function quarterForecast(state, day = today, minute = 720) {
  const row = activeTariff(state, "electricity", day);
  if (row?.mode !== "dynamic") return null;
  const tomorrow = nextDay(day);
  const next = activeTariff(state, "electricity", tomorrow);
  const start = midnight(day);
  const prices = [];
  for (const [date, offset] of [[day, 0], [tomorrow, 96]]) {
    if (offset && (next?.mode !== "dynamic" || next.fee_micros !== row.fee_micros)) break;
    const count = quarterCount(date);
    for (let i = 0; i < count; i++) prices.push((market[offset + i % 96] * 10000 + row.fee_micros) / 1e6);
  }
  const now = minute === 1439 ? midnight(tomorrow) - 60 : start + minute * 60;
  return { start, now, fee: row.fee_micros / 1e6, prices };
}

export function readDate(text) {
  const match = /^(\d{1,2})[-./ ](\d{1,2})[-./ ](\d{4})$|^(\d{2})(\d{2})(\d{4})$/.exec(text.trim());
  if (!match) return contractDateKey(text.trim());
  const [day, month, year] = match.slice(match[1] ? 1 : 4);
  return contractDateKey([year, month.padStart(2, "0"), day.padStart(2, "0")].join("-"));
}

export function through(rows, row) {
  const next = rows[rows.indexOf(row) + 1];
  if (!next) return row.through;
  const beforeNext = dayBefore(next.start);
  return row.through ? Math.min(row.through, beforeNext) : beforeNext;
}

export function switchWindow(rows,row) {
  return {first:row.start===today?nextDay(today):today,last:through(rows,row)};
}

// Een al ingegane opvolger heeft de open voorganger echt beëindigd.
export function change(state, updates, action) {
  const next = structuredClone(state);
  for (const { carrier, original, row } of updates) {
    const rows = next[carrier];
    const index = rows.findIndex(r => r.start === original);
    const inUse = original && original === next.using[carrier];
    if (original && index < 0) throw Error("Dit tarief is gewijzigd. Open de periode opnieuw.");
    if (action === "use" && !original && activeTariff(state, carrier))
      throw Error("Er is al een tarief in gebruik. Kies Tarief wisselen op de tariefkaart.");
    if (index >= 0) {
      if (index && original <= today && !rows[index - 1].through && (!row || row.start > original))
        rows[index - 1].through = dayBefore(original);
      rows.splice(index, 1);
      if (inUse) next.using[carrier] = 0;
    }
    if (row) {
      if (!row.start || (row.through && row.through < row.start)) throw Error("De einddatum ligt voor de ingangsdatum.");
      if (action === "replace") {
        const previous = currentContract(rows, row.start);
        if (row.start < today || !previous || previous.start !== state.using[carrier] || previous.start >= row.start)
          throw Error("Kies een wisseldatum binnen het huidige tarief.");
        // A planned switch bounds the displayed period. Cancelling it restores the original end.
        if (row.start === today) previous.through = dayBefore(row.start);
      }
      rows.push(row);
      rows.sort((a,b) => a.start - b.start);
      if (rows.length > CONTRACT_LIMIT) throw Error("Er passen maximaal acht periodes per energiedrager.");
      for (let i = 1; i < rows.length; i++) {
        const prev = rows[i-1];
        if (prev.start === rows[i].start || (rows[i].start <= today && prev.through >= rows[i].start)) {
          const conflict = prev === row ? rows[i] : prev;
          throw Error(`${carrier === "gas" ? "Gas" : "Stroom"} overlapt met het tarief vanaf ${iso(conflict.start).split("-").reverse().join("-")}. Wijzig het bestaande tarief of kies een andere periode.`);
        }
      }
      if (action === "use" || (action === "replace" && row.start === today)) {
        if (currentContract(rows, today) !== row) throw Error("Deze periode geldt vandaag niet.");
        next.using[carrier] = row.start;
      } else if (inUse && action !== "stop") throw Error("Bevestig het stoppen van dit tarief.");
    }
    if (next.using[carrier] && currentContract(rows, today)?.start !== next.using[carrier])
      throw Error("Dit zou een actief tarief stoppen. Kies Tarief wisselen.");
  }
  return next;
}

// Voorbeeldbron met alle kwartaalprijzen van 13 december, los van de
// actuele grafiek en van de geboekte bedragen van de omliggende dagen.
const historicalQuarters = [17,16,15,14,14,16,19,24,28,26,23,21,20,19,21,25,30,34,32,28,24,22,20,18]
  .flatMap(price => [price, price + 1, price - 1, price].map(cents => cents * 10000));
// Onafhankelijke, alleen-lezen voorbeeldboekingen. Volume in Wh of liter,
// geld in micro-euro. 'priced' is het aantoonbaar geboekte volume, ook bij € 0.
let archive = {
  electricity: [
    [20251230, 12000, 0, 0], [20251231, 9000, 9000, 2250000],
    [20260329, 10000, 0, 0], [20261025, 12000, 0, 0],
    [20261206, 5000, 0, 0, { recordedPrice: 220000 }], [20261207, 7000, 7000, 1890000], [20261208, 10000, 0, 0],
    [20261209, 12000, 0, 0], [20261210, 8000, 0, 0, { off: 3000 }],
    [20261211, 7000, null, 1260000], [20261212, 9000, 9000, 2110000],
    [20261213, 8000, 0, 0, { marketQuarters: historicalQuarters }], [20261214, 10000, 6000, 1440000]
  ],
  gas: [
    [20261208, 2000, 2000, 2480000], [20261209, 1400, 0, 0],
    [20261210, 1100, 0, 0], [20261211, null, 0, 0],
    [20261212, 1600, 0, 0], [20261213, 1400, 0, 0], [20261214, 2000, 0, 0]
  ]
};

export function useDemoBackup(backupToday, backupArchive) {
  today = backupToday;
  yesterday = dayBefore(today);
  archive = backupArchive;
}

const clock = new Intl.DateTimeFormat("nl-NL", { timeZone: "Europe/Amsterdam", hour: "2-digit", hourCycle: "h23", day: "2-digit" });
export function slots(day) {
  const hours = [];
  for (let h = -2; h < 23; h++) {
    const parts = clock.formatToParts(Date.parse(iso(day)) + h * 3600000);
    if (+parts.find(p => p.type === "day").value === day % 100)
      hours.push(+parts.find(p => p.type === "hour").value);
  }
  return hours;
}

export function offPeak(row, day, h) {
  // NL-kalender voor de twee voorbeeldjaren.
  if (row.mode === "nl" && ([0,6].includes(new Date(iso(day)).getUTCDay()) ||
      [101,427,1225,1226].includes(day % 10000) ||
      [20250421,20250529,20250609,20260406,20260514,20260525].includes(day))) return true;
  return row.off_start < row.off_end ? h >= row.off_start && h < row.off_end : h >= row.off_start || h < row.off_end;
}

const cost = (volume, price) => Math.round(volume * price / 1000);
const onDay = (state, carrier, date) => currentContract(state[carrier], date);
const tariffKey = row => row ? JSON.stringify([row.mode, row.price_micros, row.fee_micros,
  row.normal_micros, row.off_micros, row.off_start, row.off_end]) : null;
const adjustments = (state, carrier) => state.saved.filter(item => item.carrier === carrier);
const appliedPrice = (state, carrier, date) =>
  adjustments(state, carrier).findLast(item => item.replacements?.some(line => line.date === date))
    ?.replacements.find(line => line.date === date);
function automaticRate(row, split) {
  // A recorded price for the missing volume takes precedence over the tariff catalogue.
  if (Number.isInteger(split?.recordedPrice)) return split.recordedPrice;
  return row && !row.mode && Number.isInteger(row.price_micros) ? row.price_micros : null;
}

function measuredOffPeak(row, date, hours, readings, total) {
  // The backup identifies hours by local time and cannot distinguish the two
  // occurrences of a repeated hour. Require one reading per distinct hour.
  if (readings?.length !== hours.length || new Set(hours).size !== hours.length) return null;
  let measured = 0, off = 0;
  for (const [index, reading] of readings.entries()) {
    if (!Number.isInteger(reading.wh) || reading.wh < 0 || reading.hour !== hours[index]) return null;
    measured += reading.wh;
    if (offPeak(row, date, reading.hour)) off += reading.wh;
  }
  return measured === total ? off : null;
}

export function calculate(state, { carrier, start, end, spread = false, dynamicEstimate = false, manualPrice = null }) {
  const days = archive[carrier].filter(([date]) => date >= start && date <= end);
  const missingDays = 1 + (Date.parse(iso(end)) - Date.parse(iso(start))) / 86400000 - days.length;
  const lines = days.map(([date, volume, priced, booked, split]) => {
    const prior = adjustments(state, carrier).flatMap(item => item.additions ?? []).find(line => line.date === date);
    const line = { date, volume, booked, priced, prior };
    if (volume == null) return { ...line, reason: "Dagverbruik ontbreekt" };
    if (priced == null) return { ...line, reason: "Geboekt volume onbekend" };
    const open = volume - priced - (prior?.open ?? 0);
    if (!open) return { ...line, open, reason: prior ? "Al aangevuld" : "Volledig geboekt" };
    const row = currentContract(state[carrier], date);
    const base = { ...line, open, row, ...(split?.imported ? { imported: true } : {}) };
    const fixed = automaticRate(row, split);
    if (fixed !== null)
      return { ...base, price: fixed, amount: cost(open, fixed), automatic: true,
        reason: Number.isInteger(split?.recordedPrice) ? "Historische prijs" : "Vast dagtarief" };
    if (row?.mode === "dynamic" && Number.isInteger(manualPrice))
      return { ...base, price: manualPrice, amount: cost(open, manualPrice), estimate: true, reason: "Eigen all-in tarief" };
    if (carrier === "electricity" && row?.mode === "dynamic" && open === volume &&
        split?.marketQuarters?.length === quarterCount(date) && split.marketQuarters.every(Number.isInteger)) {
      const quotes = split.marketQuarters;
      const price = quotes.reduce((total, quote) => total + quote, 0) / quotes.length + row.fee_micros;
      const constant = quotes.every(quote => quote === quotes[0]);
      if (constant || dynamicEstimate) return { ...base, price, amount: cost(open, price), estimate: !constant,
        dynamicMean: !constant, reason: constant ? "Historische kwartierprijzen" : "Daggemiddelde van historische kwartierprijzen" };
      return { ...base, price, dynamicMean: true, reason: "Historische kwartierprijzen beschikbaar" };
    }
    if (!row || row.mode === "dynamic") return { ...base,
      reason: row ? "Dynamische prijzen ontbreken" : "Geen tarief voor deze dag" };
    const hours = slots(date);
    const off = hours.filter(h => offPeak(row,date,h)).length;
    if (!off || off === hours.length || row.normal_micros === row.off_micros) {
      const price = off ? row.off_micros : row.normal_micros;
      return { ...base, price, amount: cost(open, price), reason: "Eén prijs op deze dag" };
    }
    if (open === volume) {
      const measuredOff = measuredOffPeak(row, date, hours, split?.hours, volume);
      if (measuredOff !== null) {
        const measuredNormal = volume - measuredOff;
        const amount = cost(measuredOff, row.off_micros) + cost(measuredNormal, row.normal_micros);
        return { ...base, amount, measuredOff, measuredNormal, reason: "Berekend met uurverbruik" };
      }
    }
    if (Number.isFinite(split?.off) && split.off >= 0 && split.off <= open &&
        row.off_start === 23 && row.off_end === 7 && open === volume)
      return { ...base, amount: cost(split.off, row.off_micros) + cost(open - split.off, row.normal_micros), reason: "Normaal en dal gemeten" };
    if (priced) return { ...base, reason: "Ontbrekende uren onbekend" };
    const price = (row.off_micros * off + row.normal_micros * (hours.length - off)) / hours.length;
    return { ...base, price, dual: true, off, hours: hours.length, ...(spread ?
      { amount: cost(open, price), estimate: true, reason: "Gelijkmatig verdeeld" } : { reason: "Verdeling ontbreekt" }) };
  });
  const sum = fn => lines.reduce((s, l) => s + (fn(l) ?? 0), 0);
  const additions = lines.filter(l => l.amount !== undefined);
  const unknown = lines.filter(l => l.volume === null || l.priced === null);
  const booked = sum(l => l.booked), prior = sum(l => l.prior?.amount);
  const extra = sum(l => l.amount), remaining = sum(l => l.amount === undefined ? l.open : 0);
  return { carrier, start, end, lines, additions, missingDays, unknown, booked, prior, extra, remaining,
    partial: !!(missingDays || unknown.length || remaining), total: booked + prior + extra };
}


// Group only proven open volume. A change of rate or calculation method gets
// a separate row so the suggested price always belongs to the whole selection.
export function unpricedPeriods(state) {
  return carriers.flatMap(carrier => {
    const days = archive[carrier];
    if (!days.length || days[0][0] > yesterday) return [];
    const { lines } = calculate(state, { carrier, start: days[0][0], end: yesterday });
    const periods = [];
    let current;
    for (const line of lines) {
      if (line.automatic || !(line.open > 0)) {
        current = null;
        continue;
      }
      const importedDual = line.imported && (line.row?.mode === "daily" || line.row?.mode === "nl") &&
        (line.amount !== undefined || line.dual);
      const method = importedDual ? "dual" : line.amount !== undefined ? "known" :
        line.dual ? "spread" : line.dynamicMean ? "dynamic-mean" : line.row?.mode === "dynamic" ? "dynamic" : "unknown";
      const key = [line.row?.start, method].join("|");
      if (!current || line.date !== nextDay(current.end) || current.key !== key) {
        current = { carrier, start: line.date, end: line.date, key, method, row: line.row, price: line.price, open: 0 };
        periods.push(current);
      }
      current.end = line.date;
      current.open += line.open;
    }
    return periods;
  }).sort((a,b)=>b.end-a.end||b.start-a.start);
}

export function historicalEditScope(before, after, carrier, row) {
  const dates = archive[carrier].flatMap(([date, volume, priced]) =>
    date < today && volume > 0 && priced !== null && onDay(after, carrier, date) === row &&
    tariffKey(onDay(before, carrier, date)) !== tariffKey(row) ? [date] : []);
  if (!dates.length) return null;
  const scope = { carrier, start: dates[0], end: dates.at(-1), dates, row };
  const result = reviewCosts(after, scope);
  return result.additions.length || result.available.length || result.lines.some(line => line.dual || line.dynamicMean) ? scope : null;
}

function bookedAtTariff(line, row) {
  if (!row || row.mode === "dynamic" || !(line.priced > 0)) return null;
  if (!row.mode) return { price: row.price_micros, amount: cost(line.priced, row.price_micros), reason: "Vast tarief" };
  const hours = slots(line.date);
  const off = hours.filter(hour => offPeak(row, line.date, hour)).length;
  if (!off || off === hours.length || row.normal_micros === row.off_micros) {
    const price = off ? row.off_micros : row.normal_micros;
    return { price, amount: cost(line.priced, price), reason: "Eén prijs op deze dag" };
  }
  return null;
}

export function validCostCorrection(correction) {
  return Number.isFinite(correction?.extra) &&
    (correction.change === undefined || Number.isFinite(correction.change)) &&
    (correction.additions ?? []).every(line => Number.isFinite(line.amount)) &&
    (correction.replacements ?? []).every(line => Number.isFinite(line.amount));
}

export function reviewCosts(state, scope, { reprice = false, spread = false, dynamicEstimate = false, manualPrice = null } = {}) {
  const { carrier, start, end, dates, row } = scope;
  const lines = calculate(state, { carrier, start, end, spread, dynamicEstimate, manualPrice }).lines
    .filter(line => !dates || dates.includes(line.date))
    .map(line => ({ ...line, replacement: appliedPrice(state, carrier, line.date) }));
  const available = row && dates ? lines.flatMap(line => {
    const quote = bookedAtTariff(line, row);
    const previous = line.replacement?.amount ?? line.booked;
    if (!quote || (quote.amount === previous && (!line.replacement || quote.price === line.replacement.price))) return [];
    return [{ ...quote, date: line.date, volume: line.priced, original: line.booked, previous }];
  }) : [];
  const replacements = reprice ? available : [];
  const additions = lines.filter(line => !line.automatic && line.amount !== undefined);
  const automatic = lines.reduce((total, line) => total + (line.automatic ? line.amount : 0), 0);
  const booked = lines.reduce((total, line) => total + (line.replacement?.amount ?? line.booked) + (line.prior?.amount ?? 0), 0);
  const extra = additions.reduce((total, line) => total + line.amount, 0);
  const change = replacements.reduce((total, line) => total + line.amount - line.previous, extra);
  return { carrier, start, end, lines, available, replacements, additions, booked, automatic, extra, change,
    remaining: lines.reduce((total, line) => total + (line.amount === undefined ? line.open ?? 0 : 0), 0),
    total: booked + automatic + change };
}

// Present the same demo bookings and corrections in the normal euro view.
export function previewEnergyDay(state, date) {
  const values = {};
  for (const carrier of carriers) {
    const row = archive[carrier].find(item => item[0] === date);
    if (!row) continue;
    const [, volume, priced, original, split] = row;
    const prior = adjustments(state, carrier).flatMap(item => item.additions ?? []).find(line => line.date === date);
    const replacement = appliedPrice(state, carrier, date);
    const booked = priced > 0 || volume === 0 || priced === null;
    const missing = volume === null || priced === null ? null : volume - priced - (prior?.open ?? 0);
    const rate = missing > 0 && (!split?.imported || date <= yesterday) ? automaticRate(onDay(state, carrier, date), split) : null;
    values[carrier] = { volume, missing: rate === null ? missing : 0,
      amount: booked || prior || rate !== null
        ? (replacement?.amount ?? original) + (prior?.amount ?? 0) + (rate !== null ? cost(missing, rate) : 0) : null,
      estimate: Boolean(prior?.estimate || replacement?.estimate || (carrier === "gas" && rate !== null)),
      ...(rate !== null ? { automaticRate: rate } : {}),
      ...(split?.imported && (prior || replacement || rate !== null) ? { adjusted: true } : {}) };
  }
  return values;
}
