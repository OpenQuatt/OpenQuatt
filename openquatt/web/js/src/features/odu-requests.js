import { fetchWithTimeout } from "../core/browser-utils.js";
import { getBasePath } from "../core/url-path.js";
import { getInstallationTopology } from "./device-context.js";

const NO_CACHE_HEADERS = { "Cache-Control": "no-store" };

export function getOduEndpoint(route, hp, action) {
  return `${getBasePath()}/openquatt/${route}/hp${Number(hp) === 2 ? 2 : 1}/${action}`;
}

export function getOduHpIndexes() {
  return getInstallationTopology() === "duo" ? [1, 2] : [1];
}

function requestOdu(endpoint, options, { timeoutMessage, timeoutMs = 8000, consumeBodyWithinTimeout }, readResponse) {
  if (consumeBodyWithinTimeout) return fetchWithTimeout(endpoint, options, timeoutMs, timeoutMessage, readResponse);
  return fetchWithTimeout(endpoint, options, timeoutMs, timeoutMessage).then(readResponse);
}

export function fetchOduStatus(endpoint, hp, options) {
  const { signal, allowUnsupported = true, httpError = (status) => `HP${hp} status HTTP ${status}` } = options;
  return requestOdu(endpoint, { cache: "no-store", headers: NO_CACHE_HEADERS, signal }, options, (response) => {
    if (allowUnsupported && response.status === 404) return { available: false, unsupported: true, hp };
    if (!response.ok) throw new Error(httpError(response.status));
    return response.json();
  });
}

export function postOduAction(endpoint, csrfToken, values, options) {
  const body = new URLSearchParams({ csrf_token: csrfToken });
  Object.entries(values).forEach(([key, value]) => body.set(key, String(value)));
  const request = {
    method: "POST",
    cache: "no-store",
    headers: { ...NO_CACHE_HEADERS, "Content-Type": "application/x-www-form-urlencoded;charset=UTF-8" },
    body: body.toString(),
  };
  return requestOdu(endpoint, request, options, async (response) => {
    const payload = await response.json().catch(() => null);
    if (!response.ok) throw new Error(options.httpError(payload?.error || `HTTP ${response.status}`));
    if (!payload || typeof payload !== "object" || Array.isArray(payload)) throw new Error(options.invalidResponse());
    return payload;
  });
}

export async function waitForOduOperation(poll, timeoutMs, timeoutMessage) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    await new Promise((resolve) => window.setTimeout(resolve, 500));
    const status = await poll();
    if (!status.busy) return status;
  }
  throw new Error(timeoutMessage());
}
