import { createCancellationController, fetchWithTimeout } from "../core/browser-utils.js";
import { escapeHtml } from "../core/html.js";
import { getBasePath } from "../core/url-path.js";
import { formatNumber, t } from "../i18n/index.js";

let pendingPreview;

export function cancelFixedCostPreview() {
  pendingPreview?.abort();
  pendingPreview = null;
}

export function renderFixedCostPreview(record, raw) {
  if (record?.source !== "flash" || record.partial) return "";
  const row = `${record.sequence}\\|${record.dateKey}\\|`;
  const anchor = raw.match(new RegExp(`^(?:@cost\\|)?${row}.*$`, "gm"))?.join("|") || "";
  return `<details data-cost-preview="${record.dateKey}" data-preview-archive="${escapeHtml(anchor)}">
    <summary>${escapeHtml(t("costs.previewTitle"))}</summary>
    <p>${escapeHtml(t("costs.previewCopy"))}</p>
    <label>${escapeHtml(t("costs.previewRate"))} <input class="oq-energy-history-period-input" inputmode="decimal" maxlength="10"></label>
    <button class="oq-energy-history-period-button" type="button" data-oq-action="preview-fixed-cost">${escapeHtml(t("costs.previewCalculate"))}</button>
    <p role="status"></p>
  </details>`;
}

function euro(pico) {
  const num = BigInt(pico);
  const cents = (num + (num < 0n ? -5000000000n : 5000000000n)) / 10000000000n;
  return formatNumber(Number(cents) / 100, { style: "currency", currency: "EUR" });
}

export async function previewFixedCost(button) {
  const pane = button.closest("[data-cost-preview]");
  const input = pane.querySelector("input");
  const output = pane.querySelector("[role=status]");
  input.oninput = () => { output.textContent = ""; };
  const rate = input.value.trim().replace(",", ".");
  if (!/^-?\d{1,2}(\.\d{1,6})?$/.test(rate) || Math.abs(Number(rate)) > 25) {
    output.textContent = t("costs.previewInvalid");
    return;
  }
  const query = new URLSearchParams({ preview: "1", from: pane.dataset.costPreview,
    preview_rate: String(Math.round(Number(rate) * 1e6)) });
  cancelFixedCostPreview();
  const controller = createCancellationController();
  pendingPreview = controller;
  button.disabled = true;
  input.disabled = true;
  output.textContent = "";
  const unavailable = t("costs.previewUnavailable");
  try {
    const data = await fetchWithTimeout(`${getBasePath()}/energy/history?${query}`, { cache: "no-store", signal: controller.signal }, 5000,
      unavailable, (response) => {
        if (!response.ok) throw new Error(unavailable);
        return response.json();
      });
    if (controller.signal.aborted || !pane.isConnected) return;
    if (data.status === "estimate" && Number.isInteger(data.quantity) && data.quantity > 0) {
      const amount = { extra: euro(data.extra), quantity: formatNumber(data.quantity / 1e6, { maximumFractionDigits: 3 }) };
      output.textContent = (data.booked === null ? t("costs.previewUnknown", amount)
        : t("costs.previewResult", { ...amount, booked: euro(data.booked), total: euro(BigInt(data.booked) + BigInt(data.extra)) })) +
        (data.gap ? ` ${t("costs.previewGap")}` : "");
    } else {
      output.textContent = data.status === "none" ? t("costs.previewNone") : unavailable;
    }
  } catch {
    if (!controller.signal.aborted && pane.isConnected) output.textContent = unavailable;
  } finally {
    if (pendingPreview === controller) pendingPreview = null;
    button.disabled = false;
    input.disabled = false;
  }
}
