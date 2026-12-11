import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { localStorage: { getItem: () => null } };

const { commitMqttConfig, commitMqttInputEnabled, commitMqttInputAcceptRetained } = await import("../js/src/features/mqtt-actions.js");
const { state } = await import("../js/src/core/state.js");
const { t: translate } = await import("../js/src/i18n/index.js");

test("MQTT-ingang behoudt aparte POST-routes en bezetstatussen en leest beide wijzigingen terug", async (t) => {
  const topic = "room_setpoint";
  const token = "mqtt+/token";
  const refreshedToken = "mqtt+/new";
  state.mqttStatus = { csrf_token: token };
  const request = t.mock.method(globalThis, "fetch", async (url, options) => {
    if (options.method === "POST") return Response.json({ ok: true });
    return Response.json({
      csrf_token: refreshedToken, input_enabled: { [topic]: false }, input_accept_retained: { [topic]: true },
    });
  });

  const enabled = commitMqttInputEnabled(topic, false);
  assert.equal(state.mqttInputToggleBusyKey, topic);
  assert.equal(state.mqttRetainedToggleBusyKey, "");
  await enabled;
  const retained = commitMqttInputAcceptRetained(topic, true);
  assert.equal(state.mqttInputToggleBusyKey, "");
  assert.equal(state.mqttRetainedToggleBusyKey, topic);
  await retained;

  const calls = request.mock.calls.map((call) => call.arguments);
  const posts = calls.filter(([, options]) => options.method === "POST");
  assert.deepEqual(posts.map(([url, options]) => [
    url, options.headers["Content-Type"], Object.fromEntries(new URLSearchParams(options.body)),
  ]), [
    ["/mqtt/input/save", "application/x-www-form-urlencoded", { input: topic, enabled: "false", csrf_token: token }],
    ["/mqtt/input/retained/save", "application/x-www-form-urlencoded", { input: topic, accept_retained: "true", csrf_token: refreshedToken }],
  ]);
  assert.equal(calls.filter(([url]) => url === "/mqtt/status").length, 2);
  assert.equal(state.mqttStatus.input_enabled[topic], false);
  assert.equal(state.mqttStatus.input_accept_retained[topic], true);
  assert.equal(state.mqttInputToggleBusyKey, "");
  assert.equal(state.mqttRetainedToggleBusyKey, "");
});

test("MQTT-ingang schrijft pas met een token en herhaalt een geweigerde POST niet", async (t) => {
  const request = t.mock.method(globalThis, "fetch", async () =>
    Response.json({ ok: false, error: "forbidden" }, { status: 403 }));
  state.mqttStatus = {};
  await commitMqttInputEnabled("outside_temperature", false);
  assert.equal(request.mock.callCount(), 0);
  assert.equal(state.mqttError, translate("mqtt.statusStillLoading"));

  state.mqttStatus = { csrf_token: "unit-test" };
  await commitMqttInputAcceptRetained("room_setpoint", true);
  assert.equal(request.mock.callCount(), 1);
  assert.equal(state.mqttRetainedToggleBusyKey, "");
  assert.equal(state.mqttError, translate("mqtt.retainedSaveFailed", { error: "forbidden" }));
});

test("MQTT-brokerformulier behoudt zijn eigen velden en verversing", async (t) => {
  const token = "broker+/token";
  Object.assign(state, {
    mqttStatus: { csrf_token: token },
    mqttDraftEnabled: true,
    mqttDraftBroker: "broker.invalid",
    mqttDraftPort: "1884",
    mqttDraftUsername: "test+user",
    mqttDraftPassword: "synthetisch+&=",
    mqttDraftClearPassword: false,
  });
  const request = t.mock.method(globalThis, "fetch", async (url) =>
    Response.json(url === "/mqtt/save" ? { ok: true } : { broker: "broker.invalid", enabled: true }));
  await commitMqttConfig();

  const [[postUrl, post], [statusUrl]] = request.mock.calls.map((call) => call.arguments);
  assert.equal(request.mock.callCount(), 2);
  assert.equal(postUrl, "/mqtt/save");
  assert.equal(post.method, "POST");
  assert.equal(post.headers["Content-Type"], "application/x-www-form-urlencoded;charset=UTF-8");
  assert.deepEqual(Object.fromEntries(new URLSearchParams(post.body)), {
    enabled: "true", broker: "broker.invalid", port: "1884", username: "test+user",
    password: "synthetisch+&=", clear_password: "false", csrf_token: token,
  });
  assert.equal(statusUrl, "/mqtt/status");
  assert.equal(state.mqttStatus.broker, "broker.invalid");
  assert.equal(state.mqttDraftPassword, "");
  assert.equal(state.mqttError, "");
});
