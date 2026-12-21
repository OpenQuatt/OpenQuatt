import assert from "node:assert/strict";
import test from "node:test";

const { setLocale } = await import("../js/src/i18n/index.js");
const { formatNumericState, formatWireReading } = await import("../js/src/core/formatting.js");

test("Readouts localize once without touching text, unsupported values, or controller precision", () => {
  for (const [locale, surface, flow, negative, zero] of [
    ["nl", "1.234,50 kWh", "1.234 L/h", "-3,25 K", "0,00 °C"],
    ["en", "1,234.50 kWh", "1,234 L/h", "-3.25 K", "0.00 °C"],
  ]) {
    setLocale(locale);
    assert.equal(formatWireReading("1234.50 kWh"), surface);
    assert.equal(formatNumericState(1234.5, 2, "kWh"), surface);
    assert.equal(formatWireReading("1234 L/h"), flow);
    assert.equal(formatNumericState(-3.25, 2, "K"), negative);
    assert.equal(formatNumericState(0, 2, "°C"), zero);
    for (const missing of ["", null, undefined, NaN, Infinity]) assert.equal(formatNumericState(missing, 1, "W"), "—");
    for (const text of ["onbekend", "Sensor fout 2.5", "v0.66.0", "12:15", "192.168.2.86"]) {
      assert.equal(formatWireReading(text), text);
    }
    assert.equal(formatNumericState(12, 1, "A", true), "12 A");
  }
  setLocale("nl");
});
