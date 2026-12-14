import { hasEntity } from "../core/app-shared.js";
import { FIRMWARE_MODAL_KEYS, FIRMWARE_OTA_START_QUIET_MS, FIRMWARE_RELEASE_URLS } from "../core/config.js";
import { getEntityValue } from "../core/entity-store.js";
import { isKnownOptionalMissingEntity, refreshEntities } from "../core/entity-sync.js";
import { awaitOtaEvidence, beginDeviceReconnect, clearOtaRefresh, getDeviceReconnectCopy, getDeviceReconnectStatusCopy, getDeviceReconnectStatusLabel, getDeviceReconnectTitle, scheduleOtaRefresh } from "../core/device-reconnect.js";
import { startEntityPolling, stopEntityPolling } from "../core/entity-polling-controls.js";
import { updateFirmwareState } from "../core/feature-state.js";
import { renderModalShell } from "../core/modal-shell.js";
import { clearQuickStartSetupInstall, getStoredQuickStartSetupInstall, state, storeQuickStartSetupInstall } from "../core/state.js";
import { getDeviceMeta, getFirmwareNetworkMode, getFirmwareOptions, getFirmwareAlternateConnection, getFirmwareAlternateTopology, getFirmwareBuildConnection, getFirmwareBuildLabelFor, getFirmwareConnectionLabel, getFirmwareDeviceLabel, getFirmwareHardwareProfile, getFirmwareTopologyLabel, getInstallationTopology, normalizeFirmwareConnection, normalizeInstallationTopologyLabel } from "./device-context.js";
import { closeWebServerLogStream } from "./webserver-logs.js";
import { escapeHtml } from "../core/html.js";
import { render } from "../core/render-scheduler.js";
import { t } from "../i18n/index.js";

  export function getFirmwareConnectionSwitchModel() {
    const model = getFirmwareBuildSwitchModel(getInstallationTopology(), getFirmwareAlternateConnection());
    if (!model.available) return null;
    return {
      ...model,
      currentLabel: getFirmwareConnectionLabel(model.currentConnection),
      targetLabel: getFirmwareConnectionLabel(model.targetConnection),
    };
  }

  export function getFirmwareTopologySwitchModel() {
    const model = getFirmwareBuildSwitchModel(getFirmwareAlternateTopology(), getFirmwareBuildConnection());
    if (!model.available) return null;
    return {
      ...model,
      currentLabel: getFirmwareTopologyLabel(model.currentTopology),
      targetLabel: getFirmwareTopologyLabel(model.targetTopology),
    };
  }

  export function getFirmwareBuildSwitchModel(targetTopology, targetConnection) {
    const hardware = getFirmwareHardwareProfile();
    const currentTopology = getInstallationTopology();
    const currentConnection = getFirmwareBuildConnection();
    const topology = normalizeInstallationTopologyLabel(targetTopology);
    const connection = normalizeFirmwareConnection(targetConnection);
    const topologyChanges = topology && topology !== currentTopology;
    const connectionChanges = connection && connection !== currentConnection;
    const networkMode = getFirmwareNetworkMode();
    const targetOption = topologyChanges && connectionChanges
      ? "alternate topology and connection"
      : topologyChanges
        ? "alternate topology"
        : connectionChanges
          ? "alternate connection"
          : "current build";
    const valid = hardware === "heatpump_controller_q"
      && networkMode !== "unknown"
      && (!connectionChanges || networkMode === "legacy")
      && ["single", "duo"].includes(currentTopology)
      && ["single", "duo"].includes(topology)
      && ["wifi", "eth"].includes(currentConnection)
      && ["wifi", "eth"].includes(connection);
    const targetOptionAvailable = getFirmwareOptions("firmwareUpdateTarget").includes(targetOption);
    const installActionAvailable = hasEntity("installFirmwareUpdateTarget");
    const mainChannelAvailable = getFirmwareOptions("firmwareUpdateChannel").includes("main");
    const downgradeAvailable = isFirmwareDowngradeAvailable();

    return {
      available: valid,
      networkMode,
      canInstall: valid
        && targetOptionAvailable
        && installActionAvailable
        && mainChannelAvailable,
      canSwitch: valid
        && targetOption !== "current build"
        && targetOptionAvailable
        && installActionAvailable,
      targetEntityAvailable: hasEntity("firmwareUpdateTarget"),
      targetOptionAvailable,
      installActionAvailable,
      mainChannelAvailable,
      downgradeAvailable,
      currentTopology,
      currentConnection,
      targetTopology: topology,
      targetConnection: connection,
      targetOption,
      currentBuildLabel: getFirmwareBuildLabelFor(currentTopology, currentConnection),
      targetBuildLabel: getFirmwareBuildLabelFor(topology, connection),
    };
  }

  export function getQuickStartSetupModel() {
    // A late preference can remove the draft's network from the visible choices.
    const connectionKey = getFirmwareBuildConnection();
    const currentKey = `${getInstallationTopology()}:${connectionKey}`;
    if (state.updateInstallMode !== "quickstart-setup" && state.quickStartSetupDraft
        && connectionKey && getFirmwareNetworkMode() === "unified"
        && !state.quickStartSetupDraft.endsWith(`:${connectionKey}`)) {
      state.quickStartSetupDraft = "";
      state.quickStartSetupConfirmation = "";
    }
    const selectedKey = state.quickStartSetupDraft || currentKey;
    const [topology, connection] = selectedKey.split(":");
    const model = getFirmwareBuildSwitchModel(topology, connection);
    // A confirmation belongs to the displayed source and destination, even if a
    // delayed preference changes the meaning of the same topology selection.
    const firmwareCurrent = isQuickStartSetupFirmwareCurrent(model);
    const selection = model.available && (currentKey === selectedKey || model.targetOptionAvailable)
      && selectedKey === `${model.targetTopology}:${model.targetConnection}`
      ? `${model.networkMode}:${currentKey}:${selectedKey}` : "";
    const confirmation = selection && `${selection}:${firmwareCurrent}`;
    const confirmed = Boolean(confirmation) && state.quickStartSetupConfirmation === confirmation;
    if (!confirmed && !state.updateInstallBusy) state.quickStartSetupConfirmation = "";
    return { ...model, currentKey, selectedKey, selection, confirmation, confirmed, firmwareCurrent };
  }

  export function isQuickStartSetupFirmwareCurrent(model) {
    const entity = getFirmwareUpdateEntity() || {};
    const currentVersion = getFirmwareCurrentVersion(entity);
    const targetVersion = getFirmwareLatestVersion(entity);
    return Boolean(model?.available)
      && model.currentTopology === model.targetTopology
      && model.currentConnection === model.targetConnection
      && getFirmwareRunningChannelLabel().toLowerCase() === "main"
      && getFirmwareChannelLabel().toLowerCase() === "main"
      && isFirmwareEntityAlignedWithChannel(entity, "main")
      && isFirmwareUpdateEntityForBuild(model.targetBuildLabel, entity)
      && parseFirmwareVersion(currentVersion)
      && parseFirmwareVersion(targetVersion)
      && compareFirmwareVersions(currentVersion, targetVersion) === 0;
  }

  export function getFirmwareTestPrNumber(value = state.updateTestFirmwarePr) {
    const normalized = String(value || "").trim().replace(/^#?pr[-\s]*/i, "").replace(/^#/, "");
    return /^\d{1,6}$/.test(normalized) ? normalized : "";
  }

  export function getFirmwareTestTargetModel() {
    const hardware = getFirmwareHardwareProfile();
    const topology = getInstallationTopology();
    if (topology !== "single" && topology !== "duo") {
      return {
        available: false,
        label: t("firmwareUpdate.testTargetUnknown"),
        error: t("firmwareUpdate.testTargetNoProfile"),
      };
    }
    const mode = getFirmwareNetworkMode();
    const connection = getFirmwareBuildConnection();
    const legacy = mode === "legacy" || (mode === "unknown" && !getFirmwareOptions("firmwareUpdateTarget").length && hasFirmwareTestLegacyCapability());
    if (hardware === "heatpump_controller_q" && (mode === "unified" || (legacy && connection))) {
      const suffix = legacy ? `-${connection}` : "";
      const artifactName = `openquatt-heatpump-controller-q-${topology}${suffix}`;
      return {
        available: true,
        artifactName,
        otaFileName: `${artifactName}.firmware.ota.bin`,
        manifestFileName: `${artifactName}-ota.manifest.json`,
        label: getFirmwareBuildLabelFor(topology, connection),
      };
    }
    return {
      available: false,
      label: t("firmwareUpdate.testTargetUnknown"),
      error: t("firmwareUpdate.testTargetNoFullProfile"),
    };
  }

  export function getFirmwareTestAssetUrls(prNumber = getFirmwareTestPrNumber(), target = getFirmwareTestTargetModel()) {
    const normalizedPrNumber = getFirmwareTestPrNumber(prNumber);
    if (!normalizedPrNumber || !target.available) {
      return null;
    }
    const baseUrl = `https://github.com/OpenQuatt/OpenQuatt/releases/download/pr-${normalizedPrNumber}`;
    const manifestFileName = target.manifestFileName || `${target.artifactName}-ota.manifest.json`;
    const manifestUrl = `${baseUrl}/${manifestFileName}`;
    const otaUrl = `${baseUrl}/${target.otaFileName}`;
    return {
      otaUrl,
      md5Url: `${otaUrl}.md5`,
      manifestUrl,
      manifestFileName,
      label: `PR ${normalizedPrNumber} · ${target.label}`,
    };
  }

  export function hasFirmwareTestManifestCapability() {
    return Boolean(hasEntity("firmwareTestManifestUrl") && hasEntity("installFirmwareTestManifest"));
  }

  export function hasFirmwareTestLegacyCapability() {
    return Boolean(hasEntity("firmwareTestOtaUrl") && hasEntity("firmwareTestOtaMd5Url") && hasEntity("installFirmwareTestOta"));
  }

  export function getUpdateStatus() {
    if (isFirmwareUpdateChecking()) {
      return t("firmwareUpdate.statusChecking");
    }
    const progress = getFirmwareProgressModel();
    if (progress) {
      return progress.phaseLabel;
    }
    if (isFirmwareUpdateJustCompleted()) {
      return t("firmwareUpdate.statusUpdated");
    }
    if (isFirmwareUpdateInstalling()) {
      return t("firmwareUpdate.statusBusy");
    }
    if (isFirmwareDowngradeAvailable()) {
      return t("firmwareUpdate.statusDowngrade");
    }
    if (isFirmwareUpdateAvailable()) {
      return t("firmwareUpdate.statusAvailable");
    }
    const relation = getFirmwareVersionRelation();
    if (relation !== null && relation <= 0) {
      return t("firmwareUpdate.statusCurrent");
    }
    const meta = getDeviceMeta();
    if (typeof meta.updateLabel === "string" && meta.updateLabel.trim()) {
      return meta.updateLabel.trim();
    }
    if (meta.updateAvailable === true) {
      return t("firmwareUpdate.statusAvailable");
    }
    if (meta.updateAvailable === false) {
      return t("firmwareUpdate.statusCurrent");
    }
    if (isFirmwareEffectivelyCurrent()) {
      return t("firmwareUpdate.statusCurrent");
    }
    if (getFirmwareUpdateEntity()) {
      return t("firmwareUpdate.statusNotChecked");
    }
    return "—";
  }

  export function getFirmwareUpdateEntity() {
    return state.entities.firmwareUpdate || null;
  }

  export function getFirmwareUpdateState() {
    const entity = getFirmwareUpdateEntity();
    if (!entity) {
      return "";
    }
    return String(entity.state ?? entity.value ?? "").trim().toLowerCase();
  }

  export function getFirmwareProgressPhaseRaw() {
    const entity = state.entities.firmwareUpdateStatus;
    if (!entity) {
      return "";
    }
    return String(entity.state ?? entity.value ?? "").trim();
  }

  export function getFirmwareProgressPhase() {
    return getFirmwareProgressPhaseRaw().toLowerCase();
  }

  export function getFirmwareProgressPercent() {
    const entity = state.entities.firmwareUpdateProgress;
    if (!entity) {
      return Number.NaN;
    }
    const numeric = Number(entity.value ?? entity.state);
    if (Number.isNaN(numeric)) {
      return Number.NaN;
    }
    return Math.max(0, Math.min(100, numeric));
  }

  export function hasInstalledFirmwareTargetVersion() {
    const target = String(state.updateInstallTargetVersion || "").trim();
    const current = getFirmwareCurrentVersion();
    if (!target || !current || !parseFirmwareVersion(target) || !parseFirmwareVersion(current)) {
      return false;
    }
    if (state.updateInstallMode === "channel-switch") {
      return getFirmwareRunningChannelLabel().toLowerCase() === "dev"
        && parseFirmwareVersion(current).prereleaseTag.toLowerCase() === "dev"
        && current.replace(/^v/, "") === target.replace(/^v/, "");
    }
    const relation = compareFirmwareVersions(current, target);
    return state.updateInstallMode === "downgrade" || state.updateInstallMode === "quickstart-setup"
      ? relation === 0 : relation >= 0;
  }

  export function hasInstalledFirmwareLatestVersion(entity = getFirmwareUpdateEntity() || {}) {
    const latest = getFirmwareLatestVersion(entity);
    const current = getFirmwareCurrentVersion(entity);
    if (!latest || !current) {
      return false;
    }
    if (state.updateInstallMode === "channel-switch") {
      return hasInstalledFirmwareTargetVersion();
    }
    if (isFirmwareDowngradeAvailable(entity) || isFirmwareChannelTransition(entity)) {
      return false;
    }
    return compareFirmwareVersions(current, latest) >= 0;
  }

  export function isFirmwareInstallSettled() {
    return (hasInstalledFirmwareTargetVersion() || hasInstalledFirmwareLatestVersion())
      && !isFirmwareUpdateChecking()
      && !isFirmwareProgressActive()
      && !isFirmwareUpdateAvailable();
  }

  export function isFirmwareInstallCompletionConfirmed() {
    if (state.updateInstallMode === "" || state.updateInstallMode === "test-firmware") {
      return Boolean(state.ota.id && !state.ota.wait);
    }
    if (state.updateInstallMode === "quickstart-setup") {
      return isQuickStartSetupInstallCompletionConfirmed();
    }
    return !isFirmwareProgressActive()
      && !isFirmwareUpdateInstalling()
      && hasInstalledFirmwareTargetVersion();
  }

  export function isQuickStartSetupInstallCompletionConfirmed() {
    if (state.updateInstallMode !== "quickstart-setup") {
      return false;
    }
    const expectedTopology = normalizeInstallationTopologyLabel(state.updateInstallTargetTopology);
    const expectedConnection = normalizeFirmwareConnection(state.updateInstallTargetConnection);
    const rebootConfirmed = Boolean(state.ota.id && !state.ota.wait)
      || (state.updateInstallResumedAfterReload && !isFirmwareProgressActive());
    const record = getStoredQuickStartSetupInstall();
    const currentVersion = getFirmwareCurrentVersion();
    const durableTargetTransition = !["complete", "skipped"].includes(record?.status)
      && ["single", "duo"].includes(record?.sourceTopology)
      && ["wifi", "eth"].includes(record?.sourceConnection)
      && ["main", "dev"].includes(record?.sourceChannel)
      && Boolean(parseFirmwareVersion(record?.sourceVersion))
      && Boolean(parseFirmwareVersion(currentVersion))
      && (record.sourceTopology !== getInstallationTopology()
        || (getFirmwareNetworkMode() === "legacy" && record.sourceConnection !== getFirmwareBuildConnection())
        || record.sourceChannel !== getFirmwareRunningChannelLabel().toLowerCase()
        || compareFirmwareVersions(record.sourceVersion, currentVersion) !== 0);
    return expectedTopology
      && expectedConnection
      && rebootConfirmed
      && (state.updateInstallSuccessfulPhaseObserved || durableTargetTransition)
      && getFirmwareRunningChannelLabel().toLowerCase() === "main"
      && getInstallationTopology() === expectedTopology
      && (getFirmwareBuildConnection() === expectedConnection || getFirmwareNetworkMode() === "unified")
      && hasInstalledFirmwareTargetVersion()
      && !isFirmwareProgressActive()
      && !isFirmwareUpdateInstalling();
  }

  export function markQuickStartSetupInstallSuccessfulPhase() {
    if (state.updateInstallMode !== "quickstart-setup") {
      return;
    }
    state.updateInstallSuccessfulPhaseObserved = true;
    const record = getStoredQuickStartSetupInstall();
    if (record && !["complete", "skipped"].includes(record.status)) {
      storeQuickStartSetupInstall({ ...record, status: "successful-phase" });
    }
  }

  export function reconcileStoredQuickStartSetupInstall() {
    if (state.updateInstallMode !== "quickstart-setup" || state.updateInstallBusy) {
      return false;
    }
    const record = getStoredQuickStartSetupInstall();
    if (record?.status === "complete" || record?.status === "skipped") {
      return false;
    }
    const failureMessage = getFirmwareInstallFailureMessage();
    if (failureMessage || !record) {
      clearQuickStartSetupInstall();
      state.quickStartSetupConfirmation = "";
      resetFirmwareInstallUiState();
      state.controlError = failureMessage || t("firmwareUpdate.confirmStaleUpdate");
      return false;
    }
    if (getFirmwareProgressPhase() === "rebooting") {
      markQuickStartSetupInstallSuccessfulPhase();
    }
    if (isQuickStartSetupInstallCompletionConfirmed()) {
      storeQuickStartSetupInstall({ ...record, status: "complete" });
      state.quickStartSetupUpdateComplete = true;
      state.currentStep = "generation";
      state.updateInstallCompleted = true;
      state.updateInstallCompletedVersion = getFirmwareCurrentVersion() || state.updateInstallTargetVersion || "";
      state.controlError = "";
      state.controlNotice = "";
      resetFirmwareInstallUiState();
      return true;
    }
    if (!record.startedAt || Date.now() - record.startedAt > 600000) {
      clearQuickStartSetupInstall();
      state.quickStartSetupConfirmation = "";
      resetFirmwareInstallUiState();
      state.controlError = t("firmwareUpdate.confirmStaleUpdate");
    }
    return false;
  }

  export function isFirmwareUpdateJustCompleted() {
    return state.updateInstallCompleted
      && !isFirmwareUpdateChecking()
      && !getFirmwareProgressModel()
      && !isFirmwareUpdateAvailable();
  }

  export function resetFirmwareInstallUiState() {
    updateFirmwareState({
      updateInstallBusy: false,
      updateInstallTargetVersion: "",
      updateInstallPhaseHint: "",
      updateInstallProgressHint: Number.NaN,
      updateInstallStatusPollObserved: false,
      updateInstallSuccessfulPhaseObserved: false,
      updateInstallResumedAfterReload: false,
      updateInstallMode: "",
      updateInstallTargetConnection: "",
      updateInstallTargetTopology: "",
      firmwareDowngradeConfirmedVersion: "",
    });
    clearFirmwareOtaQuietWindow();
  }

  export function primeFirmwareInstallProgressHints() {
    state.updateInstallPhaseHint = "starting";
    state.updateInstallProgressHint = 0;
    state.updateInstallStatusPollObserved = false;
    state.updateInstallSuccessfulPhaseObserved = false;
    state.updateInstallResumedAfterReload = false;
  }

  export function resetFirmwareManualUploadSelection() {
    updateFirmwareState({
      updateManualUploadFile: null,
      updateManualUploadFileName: "",
      updateManualUploadError: "",
    });
  }

  export function resetFirmwareTestSelection(options = {}) {
    updateFirmwareState({
      ...(options.clearPr ? { updateTestFirmwarePr: "" } : {}),
      updateTestFirmwareConfirmed: false,
      updateTestFirmwareError: "",
      updateTestFirmwareBuild: null,
    });
  }

  export function syncFirmwareInstallHints() {
    const phase = getFirmwareProgressPhase();
    const percent = getFirmwareProgressPercent();

    const freshRebootPhase = phase !== "rebooting"
      || !state.updateInstallBusy
      || state.updateInstallStatusPollObserved;
    if ((phase === "starting" || phase === "retrying" || phase === "uploading" || phase === "rebooting") && freshRebootPhase) {
      state.updateInstallPhaseHint = phase;
      if (!Number.isNaN(percent)) {
        state.updateInstallProgressHint = phase === "rebooting"
          ? Math.max(percent, 100)
          : percent;
      }
      return;
    }

    if (!state.updateInstallBusy) {
      return;
    }

    // Setup switches commonly keep the same semantic version across builds.
    // Only a normal version update may infer rebooting from the version alone;
    // build switches must wait for the live OTA phase from the device.
    if (state.updateInstallMode === "normal" && hasInstalledFirmwareTargetVersion()) {
      state.updateInstallPhaseHint = "rebooting";
      state.updateInstallProgressHint = 100;
      return;
    }

    if (state.controlNotice.includes(t("firmwareUpdate.waitRebootMatch"))) {
      state.updateInstallPhaseHint = "rebooting";
      state.updateInstallProgressHint = 100;
    }
  }

  export function isFirmwareProgressActive() {
    const phase = getFirmwareProgressPhase();
    return phase === "starting" || phase === "retrying" || phase === "uploading" || phase === "rebooting";
  }

  export function getFirmwareInstallFailureMessage() {
    const phase = getFirmwareProgressPhase();
    if (phase === "error") {
      return t("firmwareUpdate.installFailed");
    }
    if (phase === "aborted") {
      return t("firmwareUpdate.installAborted");
    }
    return "";
  }

  export function getFirmwareProgressModel() {
    syncFirmwareInstallHints();

    const livePhase = getFirmwareProgressPhase();
    const hasLivePhase = livePhase === "starting"
      || livePhase === "retrying"
      || livePhase === "uploading"
      || (livePhase === "rebooting" && (!state.updateInstallBusy || state.updateInstallStatusPollObserved));
    const phase = hasLivePhase ? livePhase : state.updateInstallPhaseHint;
    const rawPercent = getFirmwareProgressPercent();
    const hintedPercent = Number.isNaN(state.updateInstallProgressHint) ? 0 : Math.round(state.updateInstallProgressHint);
    const basePercent = hasLivePhase && !Number.isNaN(rawPercent) ? Math.round(rawPercent) : hintedPercent;
    const quickStartSetup = state.updateInstallMode === "quickstart-setup";
    const quickStartSetupRecord = quickStartSetup ? getStoredQuickStartSetupInstall() : null;
    const quickStartSetupPending = quickStartSetup
      && quickStartSetupRecord?.status !== "complete";
    const switchesBuild = state.updateInstallMode === "topology-switch"
      || state.updateInstallMode === "build-switch";
    const quickStartTargetBuildLabel = getFirmwareBuildLabelFor(
      state.updateInstallTargetTopology,
      state.updateInstallTargetConnection,
    );

    if (!isFirmwareProgressActive() && !state.updateInstallBusy && !quickStartSetupPending) {
      return null;
    }

    if (phase === "rebooting") {
      return {
        phaseLabel: t("firmwareUpdate.phaseRebooting"),
        percent: Math.max(basePercent, 100),
        copy: state.updateInstallMode === "test-firmware"
          ? t("firmwareUpdate.rebootTestCopy")
          : state.updateInstallMode === "downgrade"
          ? t("firmwareUpdate.rebootMainCopy")
          : state.updateInstallMode === "connection-switch"
          ? t("firmwareUpdate.rebootConnectionCopy")
          : quickStartSetup
          ? t("firmwareUpdate.rebootQsCopy", { build: quickStartTargetBuildLabel })
          : switchesBuild
          ? t("firmwareUpdate.rebootBuildCopy")
          : t("firmwareUpdate.rebootGenericCopy"),
      };
    }

    if (phase === "retrying") {
      return {
        phaseLabel: t("firmwareUpdate.phaseRetrying"),
        percent: 0,
        copy: state.updateInstallMode === "downgrade"
          ? t("firmwareUpdate.retryMainCopy")
          : t("firmwareUpdate.retryGenericCopy"),
      };
    }

    if (phase === "uploading") {
      return {
        phaseLabel: t("firmwareUpdate.phaseUploading"),
        percent: basePercent,
        copy: state.updateInstallMode === "test-firmware"
          ? t("firmwareUpdate.uploadTestCopy", { device: getFirmwareDeviceLabel() })
          : state.updateInstallMode === "downgrade"
          ? t("firmwareUpdate.uploadMainCopy", { device: getFirmwareDeviceLabel() })
          : state.updateInstallMode === "connection-switch"
          ? t("firmwareUpdate.uploadConnectionCopy", { connection: getFirmwareConnectionLabel(state.updateInstallTargetConnection), device: getFirmwareDeviceLabel() })
          : quickStartSetup
          ? t("firmwareUpdate.uploadQsCopy", { build: quickStartTargetBuildLabel, device: getFirmwareDeviceLabel() })
          : switchesBuild
          ? t("firmwareUpdate.uploadBuildCopy", { build: getFirmwareBuildLabelFor(state.updateInstallTargetTopology, state.updateInstallTargetConnection), device: getFirmwareDeviceLabel() })
          : t("firmwareUpdate.uploadGenericCopy", { device: getFirmwareDeviceLabel() }),
      };
    }

    const quickStartSetupChecking = quickStartSetup && !quickStartSetupRecord;
    return {
      phaseLabel: quickStartSetupChecking ? t("firmwareUpdate.phaseChecking") : t("firmwareUpdate.phaseInstalling"),
      percent: basePercent,
      copy: state.updateInstallMode === "test-firmware"
        ? t("firmwareUpdate.installTestCopy", { device: getFirmwareDeviceLabel() })
        : state.updateInstallMode === "downgrade"
        ? t("firmwareUpdate.installDowngradeCopy", { device: getFirmwareDeviceLabel() })
        : state.updateInstallMode === "connection-switch"
        ? t("firmwareUpdate.installConnectionCopy", { connection: getFirmwareConnectionLabel(state.updateInstallTargetConnection) })
        : quickStartSetup
        ? quickStartSetupChecking
          ? t("firmwareUpdate.installQsCheckCopy", { build: quickStartTargetBuildLabel })
          : t("firmwareUpdate.installQsCopy", { build: quickStartTargetBuildLabel })
        : switchesBuild
        ? t("firmwareUpdate.installTopologyCopy", { topology: getFirmwareTopologyLabel(state.updateInstallTargetTopology) })
        : t("firmwareUpdate.installOtaCopy", { device: getFirmwareDeviceLabel() }),
    };
  }

  export function getFirmwareLatestVersion(entity = getFirmwareUpdateEntity() || {}) {
    const latest = String(entity.latest_version || "").trim();
    if (latest) {
      return latest;
    }
    const value = String(entity.value || "").trim();
    if (value && /^v/i.test(value)) {
      return value;
    }
    return "";
  }

  export function getFirmwareCurrentVersion(entity = getFirmwareUpdateEntity() || {}) {
    const runningVersion = String(
      state.entities.projectVersionText?.state
      || state.entities.projectVersionText?.value
      || ""
    ).trim();
    if (runningVersion) {
      return runningVersion;
    }
    return String(entity.current_version || "").trim();
  }

  export function hasFirmwareBootedIntoNewerVersion(entity = getFirmwareUpdateEntity() || {}) {
    const runningVersion = getFirmwareCurrentVersion(entity);
    const recordedVersion = String(entity.current_version || "").trim();
    if (!runningVersion || !recordedVersion || runningVersion === recordedVersion) {
      return false;
    }
    return compareFirmwareVersions(runningVersion, recordedVersion) > 0;
  }

  export function isFirmwareEntityAlignedWithChannel(entity = getFirmwareUpdateEntity() || {}, channel = getFirmwareChannelLabel()) {
    const normalizedChannel = String(channel || "").trim().toLowerCase();
    const releaseUrl = String(entity.release_url || "").trim().toLowerCase();
    const latest = getFirmwareLatestVersion(entity).toLowerCase();

    if (!normalizedChannel || normalizedChannel === "—") {
      return true;
    }

    if (normalizedChannel === "dev") {
      if (releaseUrl) {
        if (releaseUrl.includes("/dev-latest")) {
          return true;
        }
        if (latest) {
          return latest.includes("-dev");
        }
      }
      return latest ? latest.includes("-dev") : false;
    }

    if (normalizedChannel === "main") {
      if (releaseUrl) {
        if (releaseUrl.includes("/dev-latest")) {
          return false;
        }
        if (latest) {
          return !latest.includes("-dev");
        }
        // release_url is set and is not a dev release; sufficient proof for main channel
        // even when latest_version is absent (e.g. state="no_update" on topology/connection switch)
        return true;
      }
      return latest ? !latest.includes("-dev") : false;
    }

    return true;
  }

  export function parseFirmwareVersion(version) {
    const raw = String(version || "").trim();
    const match = raw.match(/^v?(\d+)\.(\d+)\.(\d+)(?:-([A-Za-z]+)(?:\.(\d+))?)?/);
    if (!match) {
      return null;
    }
    return {
      major: Number(match[1]),
      minor: Number(match[2]),
      patch: Number(match[3]),
      prereleaseTag: match[4] || "",
      prereleaseNumber: match[5] ? Number(match[5]) : null,
    };
  }

  export function compareFirmwareVersions(left, right) {
    const a = parseFirmwareVersion(left);
    const b = parseFirmwareVersion(right);
    if (!a || !b) {
      return 0;
    }
    if (a.major !== b.major) {
      return a.major > b.major ? 1 : -1;
    }
    if (a.minor !== b.minor) {
      return a.minor > b.minor ? 1 : -1;
    }
    if (a.patch !== b.patch) {
      return a.patch > b.patch ? 1 : -1;
    }
    const aStable = !a.prereleaseTag;
    const bStable = !b.prereleaseTag;
    if (aStable !== bStable) {
      return aStable ? 1 : -1;
    }
    if (a.prereleaseTag !== b.prereleaseTag) {
      return a.prereleaseTag > b.prereleaseTag ? 1 : -1;
    }
    if (a.prereleaseNumber !== b.prereleaseNumber) {
      return (a.prereleaseNumber || 0) > (b.prereleaseNumber || 0) ? 1 : -1;
    }
    return 0;
  }

  export function isFirmwareUpdateInstalling() {
    if (isFirmwareInstallSettled()) {
      return false;
    }
    const raw = getFirmwareUpdateState();
    return state.updateInstallBusy
      || raw === "installing"
      || raw === "in_progress"
      || raw === "updating"
      || raw.includes("install");
  }

  export function isFirmwareUpdateChecking() {
    const raw = getFirmwareUpdateState();
    return state.updateCheckBusy
      || raw === "checking"
      || raw === "check"
      || raw === "checking_for_update"
      || raw.includes("checking");
  }

  export function isFirmwareUpdateAvailable() {
    const raw = getFirmwareUpdateState();
    if (!isFirmwareEntityAlignedWithChannel()) {
      return false;
    }
    if (isFirmwareChannelTransition()) {
      return true;
    }
    const relation = getFirmwareVersionRelation();
    if (relation !== null) {
      return relation > 0;
    }
    if (
      raw === "installed"
      || raw === "current"
      || raw === "up_to_date"
      || raw === "none"
      || raw.includes("up to date")
      || raw.includes("no update")
    ) {
      return false;
    }
    if (raw === "available" || raw === "pending" || raw.includes("available")) {
      return true;
    }
    return getDeviceMeta().updateAvailable === true;
  }

  export function isFirmwareEffectivelyCurrent() {
    const raw = getFirmwareUpdateState();
    return raw === "installed"
      || raw === "current"
      || raw === "up_to_date"
      || raw === "none"
      || raw.includes("up to date")
      || raw.includes("no update")
      || hasFirmwareBootedIntoNewerVersion();
  }

  export function getFirmwareUpdateVersions() {
    const entity = getFirmwareUpdateEntity() || {};
    const current = getFirmwareCurrentVersion(entity) || "—";
    let latest = isFirmwareEntityAlignedWithChannel(entity) ? getFirmwareLatestVersion(entity) : "";
    const relation = getFirmwareVersionRelation(entity);
    if (
      !isFirmwareUpdateChecking()
      && relation !== null
      && relation <= 0
      && !isFirmwareDowngradeAvailable(entity)
      && !isFirmwareChannelTransition(entity)
    ) {
      latest = "";
    }
    return {
      current,
      latest: latest || "—",
    };
  }

  export function getFirmwareVersionRelation(entity = getFirmwareUpdateEntity() || {}) {
    const current = getFirmwareCurrentVersion(entity);
    const latest = isFirmwareEntityAlignedWithChannel(entity) ? getFirmwareLatestVersion(entity) : "";
    if (!current || !latest || !parseFirmwareVersion(current) || !parseFirmwareVersion(latest)) {
      return null;
    }
    return compareFirmwareVersions(latest, current);
  }

  export function isFirmwareChannelTransition(entity = getFirmwareUpdateEntity() || {}) {
    const current = parseFirmwareVersion(getFirmwareCurrentVersion(entity));
    const latest = parseFirmwareVersion(getFirmwareLatestVersion(entity));
    return getFirmwareChannelLabel().toLowerCase() === "dev"
      && isFirmwareEntityAlignedWithChannel(entity, "dev")
      && (current?.prereleaseTag.toLowerCase() === "pr"
        || (current?.prereleaseTag === "" && getFirmwareRunningChannelLabel().toLowerCase() === "main"))
      && latest?.prereleaseTag.toLowerCase() === "dev";
  }

  export function getFirmwareReleaseUrlFallback(channel = getFirmwareChannelLabel()) {
    const normalizedChannel = String(channel || "")
      .trim()
      .toLowerCase();
    return FIRMWARE_RELEASE_URLS[normalizedChannel] || FIRMWARE_RELEASE_URLS.main;
  }

  export function getFirmwareReleaseUrl() {
    const entityUrl = String((getFirmwareUpdateEntity() || {}).release_url || "").trim();
    const fallbackUrl = getFirmwareReleaseUrlFallback();
    if (!entityUrl) {
      return fallbackUrl;
    }
    if (fallbackUrl.includes("/dev-latest") && !entityUrl.includes("/dev-latest")) {
      return fallbackUrl;
    }
    if (!fallbackUrl.includes("/dev-latest") && entityUrl.includes("/dev-latest")) {
      return fallbackUrl;
    }
    return entityUrl;
  }

  export function getFirmwareTitle() {
    return getFirmwareDeviceLabel();
  }

  export function getFirmwareChannelLabel() {
    return String(
      getEntityValue("firmwareUpdateChannel")
      || state.entities.releaseChannelText?.state
      || state.entities.releaseChannelText?.value
      || "—"
    ).trim() || "—";
  }

  export function getFirmwareRunningChannelLabel() {
    return String(
      state.entities.releaseChannelText?.state
      || state.entities.releaseChannelText?.value
      || "—"
    ).trim() || "—";
  }

  export function isFirmwareDowngradeAvailable(entity = getFirmwareUpdateEntity() || {}) {
    const selectedChannel = getFirmwareChannelLabel().toLowerCase();
    const runningChannel = getFirmwareRunningChannelLabel().toLowerCase();
    if (
      selectedChannel !== "main"
      || runningChannel !== "dev"
      || !hasEntity("installFirmwareUpdateTarget")
      || !isFirmwareEntityAlignedWithChannel(entity, selectedChannel)
    ) {
      return false;
    }
    const relation = getFirmwareVersionRelation(entity);
    return relation !== null && relation < 0;
  }

  export function hasKnownFirmwareTargetVersion() {
    const entity = getFirmwareUpdateEntity() || {};
    return isFirmwareEntityAlignedWithChannel(entity) && Boolean(getFirmwareLatestVersion(entity));
  }

  export function getFirmwareBuildSignature(label) {
    return String(label || "")
      .toLowerCase()
      .replace(/wi[\s-]?fi/g, "wifi")
      .replace(/[^a-z0-9]+/g, "");
  }

  export function isFirmwareUpdateEntityForBuild(buildLabel, entity = getFirmwareUpdateEntity() || {}) {
    const expected = getFirmwareBuildSignature(buildLabel);
    if (!expected) {
      return true;
    }
    const text = getFirmwareBuildSignature(`${entity.title || ""} ${entity.summary || ""}`);
    return text.includes(expected);
  }

  export function wait(ms, signal) {
    if (!signal) return new Promise((resolve) => window.setTimeout(resolve, ms));
    return new Promise((resolve, reject) => {
      if (signal.aborted) return reject(signal.reason);
      const abort = () => {
        window.clearTimeout(timer);
        reject(signal.reason);
      };
      const timer = window.setTimeout(() => {
        signal.removeEventListener("abort", abort);
        resolve();
      }, ms);
      signal.addEventListener("abort", abort, { once: true });
    });
  }

  export function getFirmwareManifestRevision(entity = getFirmwareUpdateEntity()) {
    const revision = entity?.manifest_revision;
    return Number.isInteger(revision) && revision >= 0 && revision <= 0xffffffff ? String(revision) : "";
  }

  export function beginFirmwareOtaQuietWindow(durationMs = FIRMWARE_OTA_START_QUIET_MS) {
    const now = Date.now();
    const until = now + durationMs;
    state.firmwareOtaQuietUntil = Math.max(Number(state.firmwareOtaQuietUntil || 0), until);
    state.pendingEntitySyncOptions = null;
    stopEntityPolling();
    if (typeof closeWebServerLogStream === "function") {
      closeWebServerLogStream();
    }
    if (state.firmwareOtaQuietTimer) {
      window.clearTimeout(state.firmwareOtaQuietTimer);
    }
    state.firmwareOtaQuietTimer = window.setTimeout(() => {
      state.firmwareOtaQuietTimer = null;
      state.firmwareOtaQuietUntil = 0;
      if (!state.updateInstallBusy && !state.nativeOpen) {
        startEntityPolling();
      }
    }, durationMs);
  }

  export function clearFirmwareOtaQuietWindow() {
    if (state.firmwareOtaQuietTimer) {
      window.clearTimeout(state.firmwareOtaQuietTimer);
      state.firmwareOtaQuietTimer = null;
    }
    state.firmwareOtaQuietUntil = 0;
    if (!state.nativeOpen) {
      startEntityPolling();
    }
  }

  export function renderDeviceReconnectModal() {
    if (!state.deviceReconnectMode) {
      return "";
    }
    return renderModalShell({
      modalId: "reconnect",
      titleId: "oq-reconnect-modal-title",
      kicker: t("settingsGroups.system"),
      title: getDeviceReconnectTitle(),
      modalClass: "oq-helper-modal--reconnect",
      role: "status",
      ariaLive: "polite",
      bodyMarkup: `
        <p class="oq-helper-modal-copy">${escapeHtml(getDeviceReconnectCopy())}</p>
        <div class="oq-helper-reconnect-status">
          <span class="oq-helper-reconnect-spinner" aria-hidden="true"></span>
          <div>
            <strong>${escapeHtml(getDeviceReconnectStatusLabel())}</strong>
            <span>${escapeHtml(getDeviceReconnectStatusCopy())}</span>
          </div>
        </div>
      `,
    });
  }

  export function primeFirmwareUpdateState(channel = getFirmwareChannelLabel()) {
    const entity = getFirmwareUpdateEntity() || {};
    const current = getFirmwareCurrentVersion(entity);
    state.entities.firmwareUpdate = {
      ...entity,
      state: "CHECKING",
      value: "",
      latest_version: "",
      latestVersion: "",
      summary: "",
      release_url: getFirmwareReleaseUrlFallback(channel),
      current_version: current,
    };
  }

  export async function pollFirmwareUpdateState(options = {}) {
    const expectedBuildLabel = String(options.expectedBuildLabel || "").trim();
    const afterCheckRevision = String(options.afterCheckRevision || "");
    let attempts = afterCheckRevision ? 25 : 6;
    for (let attempt = 0; attempt < attempts; attempt += 1) {
      options.signal?.throwIfAborted();
      await wait(attempt === 0 ? 900 : 1200, options.signal);
      options.signal?.throwIfAborted();
      const keys = attempt === 0 ? [...FIRMWARE_MODAL_KEYS, "weatherEnabled"] : FIRMWARE_MODAL_KEYS;
      // Cached selects may still reflect the optimistic write after an incomplete poll.
      const readback = options.expectedTarget ? {} : null;
      await refreshEntities(keys, "all", { forceMissing: true, readback });
      options.signal?.throwIfAborted();
      if (attempt === 0) {
        const weather = state.entities.weatherEnabled;
        if (weather ? (weather.value ?? weather.state) === true : !isKnownOptionalMissingEntity("weatherEnabled")) {
          // 25 manifest polls plus 18 for the weather deadline and retry interval.
          attempts = 43;
        }
      }
      if (readback) {
        const { firmwareUpdateTarget: target, firmwareUpdateChannel: channel } = readback;
        if ((target && target !== options.expectedTarget) || (channel && channel !== "main")) return false;
        if (!target || !channel || !readback.firmwareUpdate) continue;
      }
      // Reading the status also synchronizes any live OTA progress hints.
      const checked = !isFirmwareUpdateChecking() && getUpdateStatus() !== t("firmwareUpdate.statusNotChecked");
      const revision = getFirmwareManifestRevision();
      if ((!afterCheckRevision || (revision && revision !== afterCheckRevision))
          && isFirmwareEntityAlignedWithChannel()
          && (!expectedBuildLabel || isFirmwareUpdateEntityForBuild(expectedBuildLabel))
          && (hasKnownFirmwareTargetVersion() || checked)) {
        return true;
      }
    }
    return false;
  }

  export async function pollFirmwareInstallState(options = {}) {
    let waitingForReconnect = false;
    const initialDelayMs = Number.isFinite(Number(options.initialDelayMs))
      ? Math.max(0, Number(options.initialDelayMs))
      : 700;
    const pollDelayMs = Number.isFinite(Number(options.pollDelayMs))
      ? Math.max(250, Number(options.pollDelayMs))
      : 1000;

    for (let attempt = 0; attempt < 45; attempt += 1) {
      await wait(attempt === 0 ? initialDelayMs : pollDelayMs);
      try {
        const statusEntityBeforePoll = state.entities.firmwareUpdateStatus;
        const installPollKeys = state.ota.wait
          ? [...FIRMWARE_MODAL_KEYS, "uptime"]
          : FIRMWARE_MODAL_KEYS;
        await refreshEntities(installPollKeys, "all", { forceMissing: true });
        const livePhase = getFirmwareProgressPhase();
        if (state.entities.firmwareUpdateStatus !== statusEntityBeforePoll) {
          state.updateInstallStatusPollObserved = true;
        }
        const failureMessage = getFirmwareInstallFailureMessage();
        if (failureMessage) {
          const failure = new Error(failureMessage);
          failure.firmwareInstallTerminal = true;
          throw failure;
        }
        if (livePhase === "rebooting" && state.updateInstallStatusPollObserved) {
          markQuickStartSetupInstallSuccessfulPhase();
          beginDeviceReconnect("ota");
        }
        render();

        if (state.updateInstallMode === "connection-switch") {
          const expectedConnection = normalizeFirmwareConnection(state.updateInstallTargetConnection);
          if (
            expectedConnection
            && getFirmwareBuildConnection() === expectedConnection
            && !isFirmwareProgressActive()
            && !isFirmwareUpdateInstalling()
          ) {
            scheduleOtaRefresh();
            return true;
          }
        } else if (state.updateInstallMode === "topology-switch") {
          const expectedTopology = normalizeInstallationTopologyLabel(state.updateInstallTargetTopology);
          if (
            expectedTopology
            && getInstallationTopology() === expectedTopology
            && !isFirmwareProgressActive()
            && !isFirmwareUpdateInstalling()
          ) {
            scheduleOtaRefresh();
            return true;
          }
        } else if (state.updateInstallMode === "build-switch") {
          const expectedTopology = normalizeInstallationTopologyLabel(state.updateInstallTargetTopology);
          const expectedConnection = normalizeFirmwareConnection(state.updateInstallTargetConnection);
          if (
            expectedTopology
            && expectedConnection
            && getInstallationTopology() === expectedTopology
            && getFirmwareBuildConnection() === expectedConnection
            && !isFirmwareProgressActive()
            && !isFirmwareUpdateInstalling()
          ) {
            scheduleOtaRefresh();
            return true;
          }
        } else if (isQuickStartSetupInstallCompletionConfirmed()) {
          scheduleOtaRefresh();
          return true;
        } else if (isFirmwareInstallCompletionConfirmed()) {
          scheduleOtaRefresh();
          return true;
        }
      } catch (error) {
        if (error?.firmwareInstallTerminal) {
          clearOtaRefresh();
          throw error;
        }
        if (!waitingForReconnect) {
          state.controlNotice = t("firmwareUpdate.waitReboot");
          render();
          waitingForReconnect = true;
        }
      }
    }

    awaitOtaEvidence();
    return false;
  }

  export function getFirmwareModalCopy() {
    const channel = getFirmwareChannelLabel();
    const progress = getFirmwareProgressModel();

    if (progress) {
      return progress.copy;
    }
    if (isFirmwareUpdateJustCompleted()) {
      const version = state.updateInstallCompletedVersion || getFirmwareCurrentVersion() || getFirmwareChannelLabel();
      return t("firmwareUpdate.modalNowOn", { device: getFirmwareDeviceLabel(), version });
    }
    if (isFirmwareUpdateInstalling()) {
      return t("firmwareUpdate.modalPreparing", { device: getFirmwareDeviceLabel() });
    }
    if (isFirmwareUpdateChecking()) {
      return t("firmwareUpdate.modalChecking", { channel });
    }
    if (isFirmwareDowngradeAvailable()) {
      const { current, latest } = getFirmwareUpdateVersions();
      return t("firmwareUpdate.modalDowngrade", { latest, current });
    }
    if (isFirmwareChannelTransition()) {
      return parseFirmwareVersion(getFirmwareCurrentVersion())?.prereleaseTag.toLowerCase() === "pr"
        ? t("firmwareUpdate.modalToPr")
        : t("firmwareUpdate.modalToDev");
    }
    if (isFirmwareUpdateAvailable()) {
      return t("firmwareUpdate.modalAvailable");
    }
    if (isFirmwareEffectivelyCurrent()) {
      return t("firmwareUpdate.modalCurrent", { channel });
    }
    return t("firmwareUpdate.modalChooseChannel");
  }

  export function isFirmwareAdvancedOpen() {
    return Boolean(
      state.firmwareAdvancedOpen
      || state.firmwareConnectionSwitchOpen
      || state.firmwareTopologySwitchOpen
      || state.updateManualUploadOpen
      || state.updateTestFirmwareOpen
    );
  }

  export function renderFirmwareAdvancedOption(action, title, detail, active, disabled = false) {
    return `
      <button
        class="oq-firmware-advanced-option${active ? " is-active" : ""}"
        type="button"
        data-oq-action="${escapeHtml(action)}"
        aria-pressed="${active ? "true" : "false"}"
        ${disabled ? "disabled" : ""}
      >
        <strong>${escapeHtml(title)}</strong>
        <span>${escapeHtml(detail)}</span>
      </button>
    `;
  }

  export function renderFirmwareAdvancedSection(showConnectionSwitchAction, connectionSwitchModel, showTopologySwitchAction, topologySwitchModel) {
    if (!isFirmwareAdvancedOpen()) {
      return "";
    }

    const progress = getFirmwareProgressModel();
    const busy = Boolean(progress || state.updateInstallBusy || isFirmwareUpdateChecking());

    return `
      <div class="oq-helper-modal-callout oq-helper-modal-callout--subtle oq-firmware-advanced-panel">
        <div class="oq-firmware-advanced-head">
          <div>
            <strong>${escapeHtml(t("firmwareUpdate.advancedTitle"))}</strong>
            <span>${escapeHtml(t("firmwareUpdate.advancedCopy"))}</span>
          </div>
          <button class="oq-helper-button oq-helper-button--ghost oq-firmware-advanced-hide" type="button" data-oq-action="toggle-firmware-advanced" ${busy ? "disabled" : ""}>${escapeHtml(t("firmwareUpdate.advancedHide"))}</button>
        </div>
        <div class="oq-firmware-advanced-options">
          ${showConnectionSwitchAction
            ? renderFirmwareAdvancedOption(
              "toggle-firmware-connection-switch",
              t("firmwareUpdate.advancedConnection"),
              t("firmwareUpdate.advancedConnectionTo", { target: connectionSwitchModel.targetLabel }),
              state.firmwareConnectionSwitchOpen,
              busy,
            )
            : ""}
          ${showTopologySwitchAction
            ? renderFirmwareAdvancedOption(
              "toggle-firmware-topology-switch",
              t("firmwareUpdate.advancedTopology"),
              t("firmwareUpdate.advancedTopologyTo", { target: topologySwitchModel.targetLabel }),
              state.firmwareTopologySwitchOpen,
              busy,
            )
            : ""}
          ${renderFirmwareAdvancedOption("toggle-firmware-upload", t("firmwareUpdate.advancedUpload"), t("firmwareUpdate.advancedUploadCopy"), state.updateManualUploadOpen, busy)}
          ${renderFirmwareAdvancedOption("toggle-firmware-test", t("firmwareUpdate.advancedTest"), t("firmwareUpdate.advancedTestCopy"), state.updateTestFirmwareOpen, busy)}
        </div>
        ${state.firmwareConnectionSwitchOpen ? renderFirmwareSwitchSection(connectionSwitchModel, busy, true) : ""}
        ${state.firmwareTopologySwitchOpen ? renderFirmwareSwitchSection(topologySwitchModel, busy, false) : ""}
        ${renderFirmwareManualUploadSection()}
        ${renderFirmwareTestSection()}
      </div>
    `;
  }

  function renderFirmwareSwitchSection(model, busy, connection) {
    if (!model) return "";
    const kind = connection ? "connection" : "topology";
    const channel = getFirmwareChannelLabel();
    const target = model.targetLabel;
    const confirmed = connection ? state.firmwareConnectionSwitchConfirmed : state.firmwareTopologySwitchConfirmed;
    const unavailable = !model.canSwitch;
    const ethernet = model.targetConnection === "eth";
    const duo = model.targetTopology === "duo";
    const warning = connection
      ? ethernet ? t("firmwareUpdate.connWarnEth") : t("firmwareUpdate.connWarnWifi")
      : duo ? t("firmwareUpdate.topoWarnDuo") : t("firmwareUpdate.topoWarnSingle");
    const confirmation = connection
      ? ethernet ? t("firmwareUpdate.connConfirmEth") : t("firmwareUpdate.connConfirmWifi")
      : duo ? t("firmwareUpdate.topoConfirmDuo") : t("firmwareUpdate.topoConfirmSingle");
    const statusNote = unavailable
      ? `<p class="oq-helper-modal-note oq-helper-modal-note--muted">${escapeHtml(connection ? t("firmwareUpdate.connLoading") : t("firmwareUpdate.topoLoading"))}</p>`
      : "";

    return `
      <div class="oq-firmware-advanced-detail">
        <div class="oq-firmware-advanced-detail-head">
          <strong>${escapeHtml(connection ? t("firmwareUpdate.advancedConnection") : t("firmwareUpdate.advancedTopology"))}</strong>
          <span>${escapeHtml(connection ? t("firmwareUpdate.connCopy", { channel }) : t("firmwareUpdate.topoCopy", { channel }))}</span>
        </div>
        <div class="oq-helper-modal-grid">
          <div class="oq-helper-modal-row">
            <span class="oq-helper-modal-label">${escapeHtml(connection ? t("firmwareUpdate.connCurrent") : t("firmwareUpdate.topoCurrent"))}</span>
            <strong class="oq-helper-modal-value">${escapeHtml(model.currentBuildLabel)}</strong>
          </div>
          <div class="oq-helper-modal-row">
            <span class="oq-helper-modal-label">${escapeHtml(connection ? t("firmwareUpdate.connAlt") : t("firmwareUpdate.topoAlt"))}</span>
            <strong class="oq-helper-modal-value">${escapeHtml(model.targetBuildLabel)}</strong>
          </div>
        </div>
        <p class="oq-helper-modal-note">${escapeHtml(warning)}</p>
        ${statusNote}
        <label class="oq-helper-modal-check">
          <input type="checkbox" data-oq-firmware-${kind}-confirm="true" ${confirmed ? "checked" : ""} ${busy || unavailable ? "disabled" : ""}>
          <span>${escapeHtml(confirmation)}</span>
        </label>
        <div class="oq-firmware-advanced-footer">
          <button
            class="oq-helper-button oq-helper-button--ghost"
            type="button"
            data-oq-action="install-firmware-${kind}-switch"
            ${busy || unavailable || !confirmed ? "disabled" : ""}
          >
            ${escapeHtml(connection ? t("firmwareUpdate.connSwitchTo", { target }) : t("firmwareUpdate.topoSwitchTo", { target }))}
          </button>
        </div>
      </div>
    `;
  }

  export function renderFirmwareTestSection() {
    if (!state.updateTestFirmwareOpen) {
      return "";
    }

    const progress = getFirmwareProgressModel();
    const busy = Boolean(progress || state.updateInstallBusy || isFirmwareUpdateChecking());
    const prNumber = getFirmwareTestPrNumber();
    const target = getFirmwareTestTargetModel();
    const urls = getFirmwareTestAssetUrls(prNumber, target);
    const controlsAvailable = Boolean(target.available && (hasFirmwareTestManifestCapability() || hasFirmwareTestLegacyCapability()));
    const ready = Boolean(prNumber && controlsAvailable);
    const build = state.updateTestFirmwareBuild || null;
    const targetLabel = target.available ? target.label : target.error;
    const assetNote = urls
      ? target.otaFileName
      : t("firmware.testPrPrompt");

    return `
      <div class="oq-firmware-advanced-detail">
        <div class="oq-firmware-advanced-detail-head">
          <strong>${escapeHtml(t("firmwareUpdate.testTitle"))}</strong>
          <span>${escapeHtml(t("firmwareUpdate.testCopy"))}</span>
        </div>
        <div class="oq-firmware-test-grid">
          <label class="oq-firmware-advanced-card">
            <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.testPrLabel"))}</span>
            <input
              class="oq-helper-input oq-helper-input--compact-number oq-firmware-test-pr-input"
              type="text"
              inputmode="numeric"
              autocomplete="off"
              placeholder="244"
              value="${escapeHtml(state.updateTestFirmwarePr || "")}"
              data-oq-firmware-test-pr="true"
              ${busy ? "disabled" : ""}
            >
          </label>
          <div class="oq-firmware-advanced-card">
            <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.testTargetLabel"))}</span>
            <strong class="oq-helper-modal-value">${escapeHtml(targetLabel)}</strong>
          </div>
          <div class="oq-firmware-advanced-card oq-firmware-test-card--asset">
            <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.testAssetLabel"))}</span>
            <strong class="oq-helper-modal-value" data-oq-firmware-test-asset-note="true">${escapeHtml(assetNote)}</strong>
          </div>
          ${build ? `
            <div class="oq-firmware-advanced-card oq-firmware-test-card--build" data-oq-firmware-test-build-row="true">
              <span class="oq-helper-modal-label">Build</span>
              <strong class="oq-helper-modal-value">${escapeHtml(build)}</strong>
            </div>
          ` : ""}
        </div>
        <p class="oq-helper-modal-note oq-firmware-test-note">${escapeHtml(t("firmwareUpdate.testNote"))}</p>
        ${!controlsAvailable ? `<p class="oq-helper-modal-note oq-helper-modal-note--error">${escapeHtml(target.available ? t("firmwareUpdate.testNoControls") : target.error)}</p>` : ""}
        ${state.updateTestFirmwareError ? `<p class="oq-helper-modal-note oq-helper-modal-note--error" data-oq-firmware-test-runtime-error="true">${escapeHtml(state.updateTestFirmwareError)}</p>` : ""}
        <div class="oq-firmware-advanced-footer">
          <label class="oq-helper-modal-check oq-firmware-advanced-check">
            <input type="checkbox" data-oq-firmware-test-confirm="true" ${state.updateTestFirmwareConfirmed ? "checked" : ""} ${busy || !controlsAvailable ? "disabled" : ""}>
            <span>${escapeHtml(t("firmwareUpdate.testConfirmCopy"))}</span>
          </label>
          <button class="oq-helper-button" type="button" data-oq-action="install-firmware-test" ${busy || !ready || !state.updateTestFirmwareConfirmed ? "disabled" : ""}>${escapeHtml(t("firmwareUpdate.testInstall"))}</button>
        </div>
      </div>
    `;
  }

  export function renderFirmwareManualUploadSection() {
    if (!state.updateManualUploadOpen) {
      return "";
    }

    const progress = getFirmwareProgressModel();
    const busy = Boolean(progress || state.updateInstallBusy || isFirmwareUpdateChecking());
    const selectedFileName = String(state.updateManualUploadFileName || state.updateManualUploadFile?.name || "").trim();

    return `
      <div class="oq-firmware-advanced-detail">
        <div class="oq-firmware-advanced-detail-head">
          <strong>${escapeHtml(t("firmwareUpdate.uploadTitle"))}</strong>
          <span>${escapeHtml(t("firmwareUpdate.uploadCopy"))}</span>
        </div>
        <div class="oq-firmware-advanced-card">
          <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.uploadFileLabel"))}</span>
          <input
            class="oq-settings-backup-input oq-settings-backup-import-input"
            type="file"
            accept=".bin,application/octet-stream"
            data-oq-firmware-upload-file-input="true"
            ${busy ? "disabled" : ""}
          >
          <span class="oq-helper-modal-subvalue">${escapeHtml(selectedFileName ? t("firmwareUpdate.uploadChosen", { file: selectedFileName }) : t("firmwareUpdate.uploadNoFile"))}</span>
        </div>
        <p class="oq-helper-modal-note">${escapeHtml(t("firmwareUpdate.uploadNote"))}</p>
        ${state.updateManualUploadError ? `<p class="oq-helper-modal-note oq-helper-modal-note--error">${escapeHtml(state.updateManualUploadError)}</p>` : ""}
        <div class="oq-firmware-advanced-footer">
          <button class="oq-helper-button" type="button" data-oq-action="upload-firmware-file" ${busy || !state.updateManualUploadFile ? "disabled" : ""}>${escapeHtml(t("firmwareUpdate.uploadAction"))}</button>
        </div>
      </div>
    `;
  }

  export function renderUpdateModal() {
    if (!state.updateModalOpen) {
      return "";
    }

    const entity = getFirmwareUpdateEntity();
    const { current, latest } = getFirmwareUpdateVersions();
    const checking = isFirmwareUpdateChecking();
    const installing = isFirmwareUpdateInstalling();
    const available = isFirmwareUpdateAvailable();
    const downgradeAvailable = isFirmwareDowngradeAvailable(entity);
    const downgradeConfirmed = downgradeAvailable
      && state.firmwareDowngradeConfirmedVersion === latest;
    const summary = getFirmwareModalCopy();
    const progress = getFirmwareProgressModel();
    const justCompleted = isFirmwareUpdateJustCompleted();
    const releaseUrl = getFirmwareReleaseUrl();
    const title = justCompleted
      ? t("firmwareUpdate.modalDoneTitle")
      : progress
      ? t("firmwareUpdate.modalBusyTitle")
      : installing
      ? t("firmwareUpdate.modalBusyTitle")
      : checking
        ? t("firmwareUpdate.modalCheckTitle")
        : downgradeAvailable
          ? t("firmwareUpdate.modalDowngradeTitle")
        : getFirmwareTitle();
    const channelOptions = getFirmwareOptions("firmwareUpdateChannel");
    const connectionSwitchModel = getFirmwareConnectionSwitchModel();
    const topologySwitchModel = getFirmwareTopologySwitchModel();
    const showConnectionSwitchAction = Boolean(connectionSwitchModel && !justCompleted);
    const showTopologySwitchAction = Boolean(topologySwitchModel && !justCompleted);

    return renderModalShell({
      id: "firmware-update",
      titleId: "oq-update-modal-title",
      kicker: t("firmwareUpdate.modalKicker"),
      title,
      copy: summary,
      backdropClass: checking || installing || progress ? "is-busy" : "",
      className: "oq-helper-modal--firmware oq-helper-modal--scrollable",
      closeAction: "close-update-modal",
      closeLabel: t("firmwareUpdate.modalClose"),
      body: `
          ${justCompleted ? `
            <div class="oq-helper-modal-success" aria-live="polite">
              <strong>${escapeHtml(t("firmwareUpdate.modalUpdated"))}</strong>
              <span>${escapeHtml(t("firmwareUpdate.modalUpdatedCopy"))}</span>
            </div>
          ` : ""}
          ${progress ? `
            <div class="oq-helper-modal-progress" aria-live="polite">
              <div class="oq-helper-modal-progress-head">
                <strong>${escapeHtml(progress.phaseLabel)}</strong>
                <span>${escapeHtml(`${progress.percent}%`)}</span>
              </div>
              <div class="oq-helper-modal-progress-track" aria-hidden="true">
                <span class="oq-helper-modal-progress-fill" style="width:${Math.max(0, Math.min(100, progress.percent))}%"></span>
              </div>
            </div>
          ` : ""}
          <div class="oq-helper-modal-grid">
            <div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.modalStatus"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(getUpdateStatus())}</strong>
            </div>
            <div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.modalCurrent"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(current)}</strong>
            </div>
            <div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.modalLatest"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(latest)}</strong>
            </div>
            <div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.modalChannel"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(getFirmwareChannelLabel())}</strong>
            </div>
          </div>
          ${channelOptions.length ? `
            <label class="oq-helper-modal-channel">
              <span class="oq-helper-modal-label">${escapeHtml(t("firmwareUpdate.modalReleaseChannel"))}</span>
              <select data-oq-field="firmwareUpdateChannel">
                ${channelOptions.map((option) => `
                  <option value="${escapeHtml(option)}" ${String(getEntityValue("firmwareUpdateChannel") || "") === option ? "selected" : ""}>${escapeHtml(option)}</option>
                `).join("")}
              </select>
            </label>
          ` : ""}
          ${downgradeAvailable && !installing && !progress ? `
            <div class="oq-helper-modal-callout oq-firmware-downgrade-callout">
              <strong>${escapeHtml(t("firmwareUpdate.downgradeTitle"))}</strong>
              <span>${escapeHtml(t("firmwareUpdate.downgradeCopy", { latest, current }))}</span>
              <label class="oq-helper-modal-check">
                <input type="checkbox" data-oq-firmware-downgrade-confirm="true" ${downgradeConfirmed ? "checked" : ""} ${checking ? "disabled" : ""}>
                <span>${escapeHtml(t("firmwareUpdate.downgradeConfirm"))}</span>
              </label>
            </div>
          ` : ""}
          <p class="oq-helper-modal-note">${downgradeAvailable
            ? escapeHtml(t("firmwareUpdate.downgradeNote"))
            : escapeHtml(t("firmwareUpdate.otaNote"))}</p>
          <div class="oq-helper-modal-actions oq-firmware-modal-actions">
            <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="run-firmware-check" ${checking || installing || progress ? "disabled" : ""}>
              ${checking ? escapeHtml(t("firmwareUpdate.checkBusy")) : escapeHtml(t("firmwareUpdate.checkAgain"))}
            </button>
            ${justCompleted
              ? `<button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="close-update-modal">${escapeHtml(t("header.done"))}</button>`
              : `<button class="oq-helper-button${downgradeAvailable ? " oq-helper-button--warning" : ""}" type="button" data-oq-action="install-firmware-update" ${(!available && !downgradeAvailable) || (downgradeAvailable && !downgradeConfirmed) || installing || checking || progress || !entity ? "disabled" : ""}>
              ${installing ? (state.updateInstallMode === "downgrade" ? escapeHtml(t("firmwareUpdate.installBusyDowngrade")) : escapeHtml(t("firmwareUpdate.installBusyUpdate"))) : downgradeAvailable ? escapeHtml(t("firmwareUpdate.installBackToMain", { latest })) : escapeHtml(t("firmwareUpdate.installNow"))}
            </button>`}
            ${releaseUrl ? `<a class="oq-helper-button oq-helper-button--ghost oq-helper-modal-link" href="${escapeHtml(releaseUrl)}" target="_blank" rel="noreferrer">Release notes</a>` : ""}
            ${isFirmwareAdvancedOpen() ? "" : `
              <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="toggle-firmware-advanced" ${checking || installing || progress ? "disabled" : ""}>
                ${escapeHtml(t("firmwareUpdate.advancedShow"))}
              </button>
            `}
          </div>
          ${renderFirmwareAdvancedSection(showConnectionSwitchAction, connectionSwitchModel, showTopologySwitchAction, topologySwitchModel)}`,
    });
  }
