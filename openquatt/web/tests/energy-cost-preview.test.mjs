import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.localStorage = { getItem: () => null };
globalThis.window = { location: { pathname: "/proxy/device/" }, setTimeout, clearTimeout };
const { setLocale } = await import("../js/src/i18n/index.js");
const { cancelFixedCostPreview, renderFixedCostPreview, previewFixedCost } = await import("../js/src/views/energy-cost-preview.js");

test("preview renders only for a closed retained day", () => {
  setLocale("nl");
  const record = { source: "flash", dateKey: 20261113, sequence: 1 };
  const day = "1|20261113|0|20000|20000|0|29000|0|1200|30200";
  const cost = "@cost|1|20261113|3600000000000|0|8000000|0|0|0|5";
  const markup = now => renderFixedCostPreview(record, `@now|${now}\n${day}\n${cost}\n2|20261114|0|1|2`);
  assert.match(markup(1800000000), /Stroomkosten ramen/);
  assert.match(markup(1800000000), new RegExp(`data-preview-archive="${(day + "|" + cost).replaceAll("|", "\\|")}"`));
  assert.equal(markup(1800000000), markup(1800000060));
  assert.notEqual(markup(1800000000), renderFixedCostPreview(record, `${day}\n${cost.replace("8000000", "8000001")}`));
  assert.equal(renderFixedCostPreview({ source: "flash", dateKey: 20261113, partial: true }), "");
  assert.equal(renderFixedCostPreview({ source: "sensors", dateKey: 20261113 }), "");
});

test("NL comma input posts no data and keeps the calculation separate from measured costs", async () => {
  setLocale("nl");
  const input = { value: "0,25", disabled: false };
  const output = {};
  const button = { closest: () => ({
    isConnected: true,
    dataset: { costPreview: "20261113" },
    querySelector: (selector) => selector === "input" ? input : output,
  }) };
  let requests = 0;
  let fixture = { status: "estimate", booked: "3600000000000", extra: "2000000000000", quantity: 8000000, gap: true };
  globalThis.fetch = async (url, opts) => {
    requests += 1;
    const parsed = new URL(url, "http://localhost");
    assert.equal(parsed.pathname, "/proxy/device/energy/history");
    assert.deepEqual(Object.fromEntries(parsed.searchParams), {
      preview: "1", from: "20261113", preview_rate: "250000",
    });
    assert.equal(opts.method, undefined);
    assert.equal(opts.body, undefined);
    return new Response(JSON.stringify(fixture), { headers: { "content-type": "application/json" } });
  };
  await previewFixedCost(button);
  assert.match(output.textContent, /Geboekt:.*3,60.*Raming voor 8 kWh:.*2,00.*Samen:.*5,60.*dekking/);
  assert.equal(input.disabled, false);
  assert.equal(button.disabled, false);
  input.oninput();
  assert.equal(output.textContent, "");

  fixture = { ...fixture, booked: null };
  setLocale("en");
  await previewFixedCost(button);
  assert.match(output.textContent, /No booked amount known.*Estimate for 8 kWh:.*2\.00/);
  assert.doesNotMatch(output.textContent, /Combined/);
  fixture = { ...fixture, booked: "3604000000000", extra: "2000000000", gap: false };
  await previewFixedCost(button);
  assert.match(output.textContent, /Booked:.*3\.60.*Estimate for 8 kWh:.*0\.00.*Combined:.*3\.61/);
  assert.doesNotMatch(output.textContent, /[=+]/);
  fixture = { status: "unavailable" };
  await previewFixedCost(button);
  assert.equal(output.textContent, "No verifiable estimate for this day.");
  input.value = "25,01";
  await previewFixedCost(button);
  assert.match(output.textContent, /Choose a rate/);
  assert.equal(requests, 4);
});


test("switching dates cancels a preview and discards a late result", async () => {
  const input = { value: "0.25" };
  const output = {};
  const pane = { isConnected: true, dataset: { costPreview: "20261113" },
    querySelector: (selector) => selector === "input" ? input : output };
  let reply;
  let signal;
  globalThis.fetch = (_, opts) => new Promise(resolve => {
    reply = resolve;
    signal = opts.signal;
  });
  const result = previewFixedCost({ closest: () => pane });
  cancelFixedCostPreview();
  assert.equal(signal.aborted, true);
  reply(new Response(JSON.stringify({ status: "estimate", booked: "3600000000000", extra: "2000000000000",
    quantity: 8000000, gap: true })));
  await result;
  assert.equal(output.textContent, "");
});
