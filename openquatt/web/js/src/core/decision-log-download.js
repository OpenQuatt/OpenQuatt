function fail(reason) {
  throw new Error(`decision log ${reason}`);
}

export async function downloadDecisionLog(endpoint, { signal, fetchPage = fetch, shouldContinue } = {}) {
  const options = { cache: "no-store", signal: signal ?? AbortSignal.timeout(60_000) };
  const seen = new Set();
  let bytes = 0;
  let cursor = "start";
  let result;
  while (seen.size < 128) {
    if (shouldContinue?.() === false) throw new DOMException("", "AbortError");
    const response = await fetchPage(`${endpoint}?page=${cursor}`, options);
    if (!response.ok) fail(response.status === 409 ? "snapshot changed" : `HTTP ${response.status}`);
    const body = await response.blob();
    if ((bytes += body.size) > 8 * 1024 * 1024) fail("too large");
    const payload = JSON.parse(await body.text());
    const page = payload.page;
    if (!result && !page) return payload; // Legacy firmware ignores the page parameter.
    if (page?.gap) fail("snapshot changed");
    if (!page || !Array.isArray(payload.events) || !Array.isArray(payload.buckets) ||
        payload.events.length + payload.buckets.length > 64) fail("invalid page");
    if (result) {
      result.events.push(...payload.events);
      result.buckets.push(...payload.buckets);
    } else {
      result = payload;
      delete result.page;
    }
    cursor = page.next;
    if (cursor === null) {
      result.meta.event_count = result.events.length;
      return result;
    }
    if (!/^\d{1,20}(\.\d{1,20}){4}$/.test(cursor) || seen.has(cursor)) fail("invalid cursor");
    seen.add(cursor);
  }
  fail("has too many pages");
}
