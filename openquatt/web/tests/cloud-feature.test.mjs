import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import test, { beforeEach } from "node:test";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  location: { pathname: "/", search: "", hash: "" },
  history: { replaceState() {}, pushState() {} },
  setTimeout, clearTimeout, setInterval, clearInterval, localStorage: { getItem: () => null, setItem() {} },
};
globalThis.document = { activeElement: null };

const loadBundle = async (preview) => {
  const bundle = await build({
    bundle: true, write: false, format: "esm", platform: "node", define: { __OQ_PREVIEW__: String(preview) },
    stdin: {
      resolveDir: fileURLToPath(new URL(".", import.meta.url)),
      contents: `
        export { state } from "../js/src/core/state.js";
        export { setLocale } from "../js/src/i18n/index.js";
        export { encodeQrCode, renderQrCodeSvg } from "../js/src/features/qr-code.js";
        export {
          cloudPairLink, formatCloudCountdown, getCloudErrorText, getCloudStateLabel, isCloudStatusSettling, normalizeCloudStatus,
        } from "../js/src/features/cloud.js";
        export { renderSettingsCloudSection } from "../js/src/settings/cloud.js";
      `,
    },
    plugins: [{ name: "test-assets", setup(plugin) {
      plugin.onResolve({ filter: /^virtual:embedded-assets$/ }, () => ({ path: "assets", namespace: "test-assets" }));
      plugin.onLoad({ filter: /.*/, namespace: "test-assets" }, () => ({
        contents: 'export const HP_GENERATION_IMAGE_V1 = "", HP_GENERATION_IMAGE_V2 = "", LOGO_MARKUP = "";',
      }));
    } }],
  });
  return import(`data:text/javascript;base64,${Buffer.from(bundle.outputFiles[0].text).toString("base64")}`);
};
const {
  state, setLocale, encodeQrCode, renderQrCodeSvg,
  cloudPairLink, formatCloudCountdown, getCloudErrorText, getCloudStateLabel, isCloudStatusSettling, normalizeCloudStatus,
  renderSettingsCloudSection,
} = await loadBundle(false);

const status = (overrides = {}) => normalizeCloudStatus({
  enabled: false, state: "off", error: "none", switching: false, pair_pending: false,
  auth_enabled: true, host_allowed: true, host: "cloud.openquatt.nl", csrf_token: "token", ...overrides,
});

beforeEach(() => {
  setLocale("nl");
  Object.assign(state, {
    cloudStatus: null, cloudLoadError: "", cloudBusy: false, cloudError: "", cloudConfirmOff: false,
    cloudRemoteBusy: false, cloudRemoteError: "", entities: {},
    cloudPairCode: "", cloudPairExpiresAt: 0, cloudPairBusy: false, cloudPairError: "",
  });
});

test("the QR encoder produces the decoder-verified matrix for a pairing link", () => {
  // Verified once against an independent decoder (zxing-cpp); this pins the exact output.
  const code = encodeQrCode("openquatt://pair?code=AB23-CD45");
  assert.equal(code.version, 3);
  assert.equal(code.size, 29);
  assert.equal(code.mask, 3);
  const flat = code.modules.map((row) => row.map((dark) => (dark ? 1 : 0)).join("")).join("\n");
  assert.equal(createHash("sha256").update(flat).digest("hex"), "57628388aeb44bdb0b3d6afed40fd5f5fee09a545165520a15df3bf37ba9dbd2");
  // Finder patterns in three corners, light separator inside.
  for (const [x, y] of [[0, 0], [code.size - 7, 0], [0, code.size - 7]]) {
    assert.equal(code.modules[y][x], true);
    assert.equal(code.modules[y + 1][x + 1], false);
    assert.equal(code.modules[y + 3][x + 3], true);
  }
});

test("the QR encoder picks the smallest version and refuses oversized input", () => {
  assert.equal(encodeQrCode("A").version, 1);
  assert.equal(encodeQrCode("x".repeat(150)).version, 8);
  assert.equal(encodeQrCode("x".repeat(400)), null);
  const svg = renderQrCodeSvg("openquatt://pair?code=AB23-CD45", 'Code "AB23-CD45"');
  assert.match(svg, /^<svg class="oq-cloud-qr" viewBox="0 0 37 37"/);
  assert.match(svg, /aria-label="Code &quot;AB23-CD45&quot;"/);
  assert.match(svg, /<rect width="37" height="37" fill="#fff"\/><path d="M4 4h7v1h-7z/);
});

test("cloud status, errors and countdown are presented safely", () => {
  assert.equal(normalizeCloudStatus({ state: "bogus" }).state, "off");
  assert.equal(normalizeCloudStatus({}).hostAllowed, true);
  assert.equal(getCloudErrorText("none"), "");
  assert.match(getCloudErrorText("tls_connect_failed"), /niet bereikbaar/);
  assert.match(getCloudErrorText("something_new"), /something_new/);
  assert.equal(formatCloudCountdown(570000), "9:30");
  assert.equal(formatCloudCountdown(999), "0:01");
  assert.equal(formatCloudCountdown(-5), "0:00");
  assert.equal(cloudPairLink("AB23-CD45"), "openquatt://pair?code=AB23-CD45");
  assert.equal(getCloudStateLabel(status({ state: "registered", enabled: true })), "Aan");
  assert.equal(getCloudStateLabel(status({ state: "registered", enabled: true, connected: true })), "Verbonden");
  assert.match(getCloudErrorText("connection_closed"), /niet bereikbaar/);
  assert.equal(isCloudStatusSettling(status({ state: "registering" })), true);
  assert.equal(isCloudStatusSettling(status({ state: "registered" })), false);
});

test("the section is hidden on firmware without the cloud and offers switching on when off", () => {
  state.cloudStatus = { supported: false };
  assert.equal(renderSettingsCloudSection(), "");

  state.cloudStatus = status();
  const html = renderSettingsCloudSection();
  assert.match(html, /OpenQuatt Cloud/);
  assert.match(html, /data-oq-action="cloud-enable"/);
  assert.doesNotMatch(html, /cloud-pair-show/);
  assert.doesNotMatch(html, /oq-cloud-qr/);
});

test("the web panel and both app stores are linked, also while the cloud is off", () => {
  state.cloudStatus = status();
  const html = renderSettingsCloudSection();
  for (const href of [
    "https://cloud.openquatt.nl/paneel",
    "https://play.google.com/store/apps/details?id=nl.openquatt.app",
    "https://apps.apple.com/nl/app/openquatt/id6845551711",
  ]) {
    assert.match(html, new RegExp(`<a [^>]*href="${href.replace(/[.?]/g, "\\$&")}" target="_blank" rel="noopener noreferrer"`));
  }
});

test("a registered controller offers a pairing code and shows it with a QR code", () => {
  state.cloudStatus = status({ enabled: true, state: "registered" });
  let html = renderSettingsCloudSection();
  assert.match(html, /data-oq-action="cloud-disable"/);
  assert.match(html, /data-oq-action="cloud-pair-show"/);

  state.cloudPairCode = "AB23-CD45";
  state.cloudPairExpiresAt = Date.now() + 570000;
  html = renderSettingsCloudSection();
  assert.match(html, /oq-settings-cloud-code[^>]*>AB23-CD45</);
  assert.match(html, /<svg class="oq-cloud-qr"/);
  assert.match(html, /data-oq-cloud-countdown/);
  assert.match(html, /Nog 9:(29|30) geldig/);
});

test("control from the app is a local switch, off by default and only with a Chill", () => {
  const registered = { enabled: true, state: "registered" };
  const withChills = (count) => ({
    chillSupportEnabled: { state: "ON", value: true }, chillFleetConfigured: { state: String(count), value: count },
  });
  // Firmware without commands, and a house without a Chill: no switch.
  state.entities = withChills(1);
  state.cloudStatus = status(registered);
  assert.equal(state.cloudStatus.remoteControl, null);
  assert.doesNotMatch(renderSettingsCloudSection(), /cloud-remote/);
  state.entities = withChills(0);
  state.cloudStatus = status({ ...registered, remote_control: false });
  assert.doesNotMatch(renderSettingsCloudSection(), /cloud-remote/);
  // Switched on before, so it can still be switched off.
  state.cloudStatus = status({ ...registered, remote_control: true });
  assert.match(renderSettingsCloudSection(), /data-oq-action="cloud-remote-off"/);

  state.entities = withChills(1);
  state.cloudStatus = status({ ...registered, remote_control: false });
  assert.match(renderSettingsCloudSection(), /data-oq-action="cloud-remote-on">\s*Toestaan/);
  state.cloudStatus = status({ ...registered, remote_control: true, remote_switching: true });
  assert.match(renderSettingsCloudSection(), /data-oq-action="cloud-remote-off" disabled/);
  assert.equal(isCloudStatusSettling(state.cloudStatus), true);
  state.cloudStatus = status({ ...registered, remote_control: false, host_allowed: false });
  assert.match(renderSettingsCloudSection(), /data-oq-action="cloud-remote-on" disabled/);
  // Off with the cloud itself.
  state.cloudStatus = status({ remote_control: false });
  assert.doesNotMatch(renderSettingsCloudSection(), /cloud-remote/);
});

test("switching off asks for confirmation first", () => {
  state.cloudStatus = status({ enabled: true, state: "registered" });
  state.cloudConfirmOff = true;
  const html = renderSettingsCloudSection();
  assert.match(html, /data-oq-action="cloud-disable-confirm"/);
  assert.match(html, /data-oq-action="cloud-disable-cancel"/);
});

test("a foreign host name and open web access are pointed out", () => {
  state.cloudStatus = status({ host_allowed: false, auth_enabled: false });
  const html = renderSettingsCloudSection();
  assert.match(html, /IP-adres of openquatt\.local/);
  assert.match(html, /wachtwoord op de web-app/);
  assert.match(html, /data-oq-action="cloud-enable"\s+disabled/);
});

test("only the public demo blocks switching the cloud on", async (t) => {
  t.after(() => { delete window.__OQ_PUBLIC_DEMO__; });
  const preview = await loadBundle(true);
  preview.setLocale("nl");
  preview.state.cloudStatus = status();
  assert.doesNotMatch(preview.renderSettingsCloudSection(), /data-oq-action="cloud-enable"\s+disabled/);

  window.__OQ_PUBLIC_DEMO__ = true;
  const html = preview.renderSettingsCloudSection();
  assert.match(html, /data-oq-action="cloud-enable"\s+disabled/);
  assert.match(html, /Niet beschikbaar in de demo/);

  // The firmware bundle ignores the flag.
  state.cloudStatus = status();
  const firmware = renderSettingsCloudSection();
  assert.doesNotMatch(firmware, /data-oq-action="cloud-enable"\s+disabled/);
  assert.doesNotMatch(firmware, /Niet beschikbaar in de demo/);
});
