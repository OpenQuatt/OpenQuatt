import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.document = { hidden: false };
globalThis.window = {
  location: { pathname: "/" },
  setTimeout: globalThis.setTimeout,
  clearTimeout: globalThis.clearTimeout,
  localStorage: { getItem: () => null },
};

const originalFetch = globalThis.fetch;
const { getOverviewMetadataHydrationKeys, syncEntities } = await import("../js/src/core/entity-sync.js");
const { setRenderCallback } = await import("../js/src/core/render-scheduler.js");
const { setViewPatchControls } = await import("../js/src/core/view-patch-controls.js");
const { state } = await import("../js/src/core/state.js");
const { getOduGenerationDetectionModel } = await import("../js/src/features/odu-generation-ui.js");

function textEntity(value) {
  return { state: value, value };
}

test.afterEach(() => {
  setRenderCallback(null);
  globalThis.fetch = originalFetch;
});

test("Overzicht vraagt elk metadata-veld eenmaal op", () => {
  state.entities = {};
  const keys = getOverviewMetadataHydrationKeys();
  assert.ok(keys.includes("roomSetpoint"));
  assert.equal(keys.length, new Set(keys).size);
});

for (const [complete, expectedDetail] of [[true, "state"], [false, "all"]]) {
  test(`de setup-stap bij setupComplete=${complete} leest met detail=${expectedDetail}`, async () => {
    const now = Date.now();
    Object.assign(state, {
      appView: "energy", nativeOpen: false, loadingEntities: false, busyAction: "",
      entitySyncInFlight: false, pendingEntitySyncOptions: null, deviceReconnectMode: "",
      overviewMetadataHydrated: true, lastEntityResponseAt: now, lastBulkEntitySyncAt: now,
      lastStaticEntitySyncAt: now, lastConnectivityProbeAt: now, complete,
      quickStartModalOpen: true, quickStartModalMode: "wizard", currentStep: "setup",
      entities: { setupComplete: textEntity(complete) },
    });
    const requested = [];
    globalThis.fetch = async (url, options = {}) => {
      assert.equal(String(url), "/openquatt/entities");
      const params = new URLSearchParams(options.body);
      assert.equal(params.get("detail"), expectedDetail);
      const keys = params.get("entities").split("\n").map(line => line.split("\t")[0]);
      requested.push(...keys);
      return new Response(JSON.stringify({
        entities: Object.fromEntries(keys.map(key => [key, state.entities[key] || textEntity(1)])),
        missing: [],
      }));
    };

    await syncEntities({ forceFast: true });

    assert.ok(requested.includes("setupComplete"));
    assert.equal(requested.includes("firmwareTestManifestUrl"), !complete);
  });
}

test("late ODU-generatie- en firmwarewaarden hertekenen onboarding alleen bij een wijziging", async () => {
  const now = Date.now();
  state.appView = "energy";
  state.nativeOpen = false;
  state.loadingEntities = false;
  state.draggingCurveKey = "";
  state.busyAction = "";
  state.settingsInteractionLock = false;
  state.updateInstallBusy = false;
  state.updateInstallPhaseHint = "";
  state.focusedField = "";
  state.entitySyncInFlight = false;
  state.pendingEntitySyncOptions = null;
  state.deviceReconnectMode = "";
  state.entitySyncFailureCount = 0;
  state.lastEntitySyncSuccessAt = now;
  state.lastEntityResponseAt = now;
  state.lastBulkEntitySyncAt = now;
  state.lastStaticEntitySyncAt = now;
  state.quickStartModalOpen = true;
  state.currentStep = "generation";
  state.complete = false;
  state.systemModal = "";
  state.updateModalOpen = false;
  state.interfacePanelOpen = false;
  state.headerRenderSignature = "";
  state.optionalMissingEntities = {};
  state.entities = {
    setupComplete: textEntity(false),
    installationTopology: textEntity("duo"),
    hpGeneration: textEntity("V1.5"),
    hp1Generation: textEntity("Unknown"),
    hp2Generation: textEntity("Unknown"),
  };

  let firmware = "";
  let renderCount = 0;
  let energyPatchCount = 0;
  setRenderCallback(() => {
    renderCount += 1;
  });
  setViewPatchControls({
    patchEnergyDom: () => {
      energyPatchCount += 1;
      return true;
    },
  });

  globalThis.fetch = async (url, options = {}) => {
    assert.equal(String(url), "/openquatt/entities");
    const params = new URLSearchParams(String(options.body || ""));
    const keys = String(params.get("entities") || "")
      .split("\n")
      .filter(Boolean)
      .map((line) => line.split("\t")[0]);
    const entities = Object.fromEntries(keys.map((key) => {
      if (key === "hp1Generation") return [key, textEntity("V1")];
      if (key === "hp2Generation") return [key, textEntity("V1.5")];
      if (key === "hp2OduFirmware") return [key, textEntity(firmware)];
      return [key, state.entities[key] || textEntity("")];
    }));
    return {
      ok: true,
      status: 200,
      json: async () => ({ entities, missing: [] }),
    };
  };

  await syncEntities();

  assert.equal(renderCount, 1);
  assert.equal(energyPatchCount, 0);
  assert.deepEqual(
    getOduGenerationDetectionModel().heatPumps.map(({ generation }) => generation),
    ["V1", "V1.5"],
  );
  assert.equal(getOduGenerationDetectionModel().recommendation, "V1");

  await syncEntities();

  assert.equal(renderCount, 1);
  assert.equal(energyPatchCount, 1);

  firmware = "1.34";
  await syncEntities();

  assert.equal(renderCount, 2);
  const model = getOduGenerationDetectionModel();
  assert.equal(model.heatPumps[1].firmwareVersion, "1.34");
  assert.equal(model.recommendation, "V1");
});
