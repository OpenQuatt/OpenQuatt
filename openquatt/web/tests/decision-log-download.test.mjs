import assert from "node:assert/strict";
import test from "node:test";

import { downloadDecisionLog } from "../js/src/core/decision-log-download.js";

const endpoint = "/openquatt/decision-log";
const cursor = "4.64.65.1.1";
const json = (body, status = 200) => Response.json(body, { status });
const part = (next, fields = {}) => ({ ok: true, events: [], buckets: [], page: { next, gap: false }, ...fields });
const useFetch = (fetch, signal) => downloadDecisionLog(endpoint, { signal, fetchPage: fetch });

test("assembles all events and buckets without changing the existing payload", async () => {
  const calls = [];
  const first = Array.from({ length: 64 }, (_, seq) => ({ seq }));
  const payload = await useFetch(async (url) => {
    calls.push(url);
    return calls.length === 1
      ? json(part(cursor, { storage: { events: "psram" }, meta: { event_count: 0, uptime_s: 30 }, events: first }))
      : json(part(null, { meta: { uptime_s: 31 }, events: [{ seq: 64 }], buckets: [{ starts_hp1: 2 }] }));
  });
  assert.deepEqual(calls, [`${endpoint}?page=start`, `${endpoint}?page=${cursor}`]);
  assert.deepEqual(payload, { ok: true, storage: { events: "psram" }, meta: { event_count: 65, uptime_s: 30 },
    events: [...first, { seq: 64 }], buckets: [{ starts_hp1: 2 }] });
});

test("older firmware's full response is passed through", async () => {
  const legacy = { ok: true, events: [{ seq: 9 }], buckets: [], meta: { event_count: 1 } };
  assert.deepEqual(await useFetch(async () => json(legacy)), legacy);
});

test("an overwritten page reports a snapshot change, never a partial success", async () => {
  let requests = 0;
  await assert.rejects(useFetch(async () => ++requests === 1
    ? json(part(cursor))
    : json(part(null, { page: { gap: true, next: null } }))), /snapshot changed/);
  assert.equal(requests, 2);
  await assert.rejects(useFetch(async () => json({ error: "decision_log_snapshot_changed" }, 409)), /snapshot changed/);
});

test("a repeated cursor stops, rather than requesting it again", async () => {
  let requests = 0;
  await assert.rejects(useFetch(async () => {
    requests++;
    return json(part(cursor));
  }), /decision log invalid cursor/);
  assert.equal(requests, 2);
});

test("a restart or page abort stops paging immediately", async () => {
  const controller = new AbortController();
  const reason = new Error("cancelled");
  let requests = 0;
  const pending = useFetch(async (_url, { signal }) => {
    requests++;
    return new Promise((resolve, reject) => {
      signal.addEventListener("abort", () => reject(signal.reason), { once: true });
    });
  }, controller.signal);
  controller.abort(reason);
  await assert.rejects(pending, reason);
  assert.equal(requests, 1);
});

test("rejects a page with too many records and a too-large response", async () => {
  const pages = Array.from({ length: 65 }, (_, seq) => ({ seq }));
  await assert.rejects(useFetch(async () => json(part(null, { events: pages }))), /decision log invalid page/);
  await assert.rejects(useFetch(async () => new Response(" ".repeat(9 * 1024 * 1024))), /decision log too large/);
});

test("leaving the control view stops after the current page", async () => {
  let onControlView = true;
  let requests = 0;
  const fetch = async () => {
    requests++;
    onControlView = false;
    return json(part(cursor));
  };
  await assert.rejects(downloadDecisionLog(endpoint, {
    fetchPage: fetch,
    shouldContinue: () => onControlView,
  }), { name: "AbortError" });
  assert.equal(requests, 1);
});

test("unique continuation cursors cannot exceed the request budget", async () => {
  let requests = 0;
  await assert.rejects(useFetch(async () => json(part(`4.${++requests}.8000.1.1`))), /too many pages/);
  assert.equal(requests, 128);
});

test("can load the Beslislog without the newer AbortSignal.timeout API", async (t) => {
  t.mock.method(AbortSignal, "timeout", () => assert.fail("newer browser-only API used"));
  const payload = await useFetch(async () => json(part(null, { meta: {} })));
  assert.equal(payload.meta.event_count, 0);
});

test("the download deadline is shared across all pages", async (t) => {
  let now = 0;
  let requests = 0;
  t.mock.method(performance, "now", () => now);
  await assert.rejects(useFetch(async () => {
    requests++;
    now = 60_001;
    return json(part(cursor, { meta: {} }));
  }), /decision log request timed out/);
  assert.equal(requests, 1);
});

test("a stalled continuation page keeps the existing request timeout", async (t) => {
  const timers = [];
  t.mock.method(globalThis, "setTimeout", (callback, delay) => {
    timers.push({ callback, delay });
    return timers.length;
  });
  t.mock.method(globalThis, "clearTimeout", () => {});
  let markSecondRequest;
  const secondRequest = new Promise((resolve) => { markSecondRequest = resolve; });
  let requests = 0;
  const pending = downloadDecisionLog(endpoint, {
    requestTimeoutMs: 3_000,
    fetchPage: async (_url, { signal }) => {
      if (++requests === 1) return json(part(cursor, { meta: {} }));
      return new Promise((_resolve, reject) => {
        signal.addEventListener("abort", () => reject(signal.reason), { once: true });
        markSecondRequest();
      });
    },
  });
  await secondRequest;
  assert.deepEqual(timers.map(({ delay }) => delay), [3_000, 3_000]);
  timers[1].callback();
  await assert.rejects(pending, /decision log request timed out/);
  assert.equal(requests, 2);
});
