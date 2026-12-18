import { validHourCosts } from "../../js/src/core/energy-history-domain.js";
import { contractDateKey } from "../../js/src/core/tariff-contracts.js";

const unknownQuantity = 0xffffffff;
const energyKeys = {
  electricalInputWh: "energy_hp_electric",
  heatingInputWh: "heating_input_wh",
  coolingInputWh: "cooling_input_wh",
  heatpumpHeatOutputWh: "energy_hp_heat",
  heatpumpCoolingOutputWh: "energy_hp_cooling",
  boilerHeatOutputWh: "energy_boiler_heat",
  systemHeatOutputWh: "system_heat_output_wh",
};

function readRows(rows, hourly) {
  const seen = new Set();
  return rows.map(row => {
    const dateKey = contractDateKey(row?.date ?? "");
    const hour = row?.hour;
    const key = hourly ? dateKey * 100 + hour : dateKey;
    const energy = Object.fromEntries(Object.entries(energyKeys).map(([field, source]) => [field, row?.[source] ?? 0]));
    const costFields = row?.cost_v1;
    const hourCost = row?.hour_cost_v1;
    const validDailyCost = costFields === undefined || (Array.isArray(costFields) && costFields.length === 7 &&
      costFields.every((value, index) => index < 2
        ? typeof value === "string" && /^-?\d{1,19}$/.test(value)
        : Number.isInteger(value) && value >= 0 && value <= (index === 6 ? 127 : unknownQuantity)));
    if (!dateKey || seen.has(key) || !Number.isInteger(row?.energy_hp_electric) ||
        !Object.values(energy).every(value => Number.isInteger(value) && value >= 0 && value < unknownQuantity) ||
        !validDailyCost || (hourly && (!Number.isInteger(hour) || hour < 0 || hour > 23 ||
          (hourCost !== undefined && !validHourCosts(hourCost))))) {
      throw new Error("De back-up bevat ongeldige of dubbele meetregels.");
    }
    seen.add(key);
    return { dateKey, ...energy, ...(hourly ? { hour, hourCost } : { costFields }) };
  }).sort((a, b) => a.dateKey - b.dateKey || (hourly ? a.hour - b.hour : 0));
}

export function readDemoBackup(text) {
  const raw = JSON.parse(text);
  const energy = raw?.energy;
  if (raw?.format !== "openquatt.installation_backup" || !Array.isArray(energy?.days) || !Array.isArray(energy?.hourly)) {
    throw new Error("Dit bestand bevat geen OpenQuatt-energieback-up.");
  }
  const date = new Date(energy.exported_at);
  if (!Number.isFinite(date.getTime())) throw new Error("De datum van de back-up ontbreekt.");
  const records = readRows(energy.days, false);
  const hourRecords = readRows(energy.hourly, true);
  if (!records.length) throw new Error("De back-up bevat geen dagregels.");
  const today = Number(new Intl.DateTimeFormat("sv-SE", { timeZone: "Europe/Amsterdam" }).format(date).replaceAll("-", ""));
  return { now: date.toISOString(), today, records, hourRecords };
}

export function backupTariffArchive(records, hourRecords = []) {
  const electricityByDay = new Map();
  for (const { dateKey, hour, electricalInputWh } of hourRecords) {
    const readings = electricityByDay.get(dateKey) ?? [];
    readings.push({ hour, wh: electricalInputWh });
    electricityByDay.set(dateKey, readings);
  }
  const archive = { electricity: [], gas: [] };
  for (const day of records) {
    const [power, gas, missingPower, missingGas, auxiliary, gasQuantity, flags] = day.costFields ?? [];
    const measuredPower = day.electricalInputWh + (flags & 16 && auxiliary !== unknownQuantity ? auxiliary / 1000 : 0);
    const powerPriced = !day.costFields ? 0 : (
      flags & 4 || !(flags & 1) && Math.abs(measuredPower - missingPower / 1000) > .5 ||
      missingPower === unknownQuantity || missingPower / 1000 > measuredPower + .5
    ) ? null : flags & 1 ? Math.max(0, measuredPower - missingPower / 1000) : 0;
    const hours = measuredPower === day.electricalInputWh ? electricityByDay.get(day.dateKey) : undefined;
    archive.electricity.push([day.dateKey, measuredPower, powerPriced, flags & 1 ? Number(power) / 1e6 : 0,
      { imported: true, hours }]);
    if (flags & 32 && gasQuantity !== unknownQuantity) {
      const priced = flags & 8 || missingGas > gasQuantity || !(flags & 2) && missingGas !== gasQuantity
        ? null : flags & 2 ? (gasQuantity - missingGas) / 1000 : 0;
      archive.gas.push([day.dateKey, gasQuantity / 1000, priced, flags & 2 ? Number(gas) / 1e6 : 0,
        { imported: true }]);
    }
  }
  return archive;
}

export function previewBackupDays(backup, readDay) {
  return backup.records.map((day, index) => {
    const sequence = index + 1;
    const fields = day.costFields?.slice() ?? ["0", "0", 0, 0, 0, unknownQuantity, 0];
    let hasCost = Boolean(day.costFields);
    const values = readDay(day.dateKey);
    for (const [index, carrier] of ["electricity", "gas"].entries()) {
      const value = values[carrier];
      if (!value?.adjusted) continue;
      const seen = 1 << index, gap = 4 << index;
      fields[index] = String(Math.round(value.amount * 1e6));
      fields[index + 2] = Math.round(value.missing * 1000);
      fields[6] = (fields[6] | seen) & ~gap;
      if (value.estimate) fields[6] |= 64;
      if (index && value.volume !== null) {
        fields[5] = Math.round(value.volume * 1000);
        fields[6] |= 32;
      }
      hasCost = true;
    }
    return { ...day, sequence, flags: day.dateKey === backup.today ? 1 : 2,
      costs: hasCost ? ["@cost", sequence, day.dateKey, ...fields].join("|") : null };
  });
}

const backupKey = "oq-tariffs-preview-energy-v1";

export function loadLocalDemoBackup() {
  try { return JSON.parse(localStorage.getItem(backupKey)); } catch { return null; }
}

export function renderDemoBackupPicker(backup, hasStoredBackup) {
  const section = document.createElement("section");
  section.className = "oq-demo-backup";
  section.innerHTML = `<details><summary>${backup ? "Andere back-up openen" : "Energieback-up openen"}</summary>
    <label>OpenQuatt-back-up <input type="file" accept=".json,application/json"></label></details>
    <span role="status"></span>`;
  const status = section.querySelector("[role=status]");
  if (backup) status.textContent = `${backup.records.length} dagregels · ${backup.hourRecords.length} uurregels uit je back-up`;
  if (hasStoredBackup) {
    const url = new URL(location.href);
    if (backup) url.searchParams.set("historie", "voorbeeld");
    else url.searchParams.delete("historie");
    const link = document.createElement("a");
    link.href = url.href;
    link.textContent = backup ? "Voorbeeldgegevens tonen" : "Mijn back-up tonen";
    section.append(link);
  }
  section.addEventListener("change", async (event) => {
    const file = event.target.files[0];
    if (!file) return;
    try {
      const next = readDemoBackup(await file.text());
      localStorage.setItem(backupKey, JSON.stringify(next));
      const url = new URL(location.href);
      if (url.searchParams.get("historie") === "voorbeeld") {
        url.searchParams.delete("historie");
        location.replace(url.href);
      } else {
        location.reload();
      }
    } catch (error) {
      status.textContent = error.message || "De energieback-up kon niet worden geopend.";
    }
  });
  document.querySelector(".oq-dev-page").prepend(section);
}
