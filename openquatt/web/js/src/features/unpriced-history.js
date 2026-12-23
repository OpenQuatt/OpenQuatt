import { loadContractPlan, tariffWorkspace } from "../core/tariff-contracts.js";
import { getTariffCosts } from "../core/tariff-corrections.js";
import { unpricedPeriods } from "../views/energy-costs.js";

// Keep the ranges, not a second copy of the archive. Switching the chart
// between day, month and year must not trigger another full history request.
let index = { revision: 0, periods: [] };

function stamp(raw) {
  return ["csrf", "day_retention", "pricing"].map(key =>
    raw.match(new RegExp("^@" + key + "\\|(.+)$", "m"))?.[1]).join("|");
}

export function invalidateUnpricedHistory() {
  index = { revision: index.revision + 1, periods: [] };
}

export function getUnpricedHistory() {
  return index;
}

export async function refreshUnpricedHistory(raw, read, render, catalog = loadContractPlan) {
  const costs = getTariffCosts();
  if (costs.pending || costs.unavailable) return;
  const key = stamp(raw);
  const workspace = tariffWorkspace.plan?.revision;
  if (index.key === key && index.costs === costs.revision && index.workspace === workspace && !index.failed) return;
  const current = index = { key, costs: costs.revision, workspace, revision: index.revision + 1, periods: [] };
  const isCurrent = () => index === current && costs === getTariffCosts() && workspace === tariffWorkspace.plan?.revision;
  if (!/^@schema\|3$/m.test(raw) || !/^@day_retention\|1\|/m.test(raw) || !/^@bounds\|[1-9]/m.test(raw)) return;
  try {
    const full = /^@range\|0\|0\|/m.test(raw) ? raw : await read("/energy/history?hours=0");
    if (!isCurrent()) return;
    if (stamp(full) !== key || !/^@range\|0\|0\|/m.test(full)) throw Error("history-changed");
    const plan = await catalog("electricity");
    if (!isCurrent()) return;
    if (!plan.available || !plan.today || plan.revision < (workspace ?? 0)) throw Error("no-calendar");
    const archiveToken = /^@csrf\|([^\r\n]+)/m.exec(full)?.[1]?.replace(/\.\d+$/, "");
    current.includesFixedCosts = Boolean(archiveToken && archiveToken === plan.csrfToken);
    current.periods = unpricedPeriods(full, plan, costs.days);
    current.catalogRevision = plan.revision;
  } catch {
    current.failed = true;
  }
  if (isCurrent()) {
    current.revision++;
    render();
  }
}
