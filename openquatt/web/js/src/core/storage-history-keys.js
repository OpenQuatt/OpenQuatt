export const SETTINGS_STORAGE_KEYS = [
  "trendHistoryEnabled",
  "trendHistoryFlashEnabled",
  "trendHistoryFlush",
  "decisionLogHistoryEnabled",
  "decisionLogHistoryFlush",
  "decisionLogHistoryClear",
  "lifetimeEnergyHistoryEnabled",
  "lifetimeEnergyHourRetention",
  "lifetimeEnergyHistoryCapture",
  "lifetimeEnergyHistoryClear",
];

export const LEARNING_STORAGE_KEYS = [
  "houseLearningEnabled",
  "houseLearningReset",
  "measurementArchiveEnabled",
  "measurementArchiveStatus",
  "measurementArchiveClear",
];

export const TREND_HISTORY_VIEW_KEYS = [
  "trendHistoryEnabled",
  "trendHistoryFlashEnabled",
];

export const DECISION_LOG_HISTORY_VIEW_KEYS = [
  "decisionLogHistoryEnabled",
  "decisionLogHistoryFlush",
  "decisionLogHistoryClear",
];

export const ENERGY_HISTORY_VIEW_KEYS = [
  "lifetimeEnergyHistoryEnabled",
  "auxHeatSourcePresent",
  "boilerCvAssistEnabled",
  // The graph uses the daily counters if the history has no total for today.
  "electricalEnergyDaily",
  "heatingElectricalEnergyDaily",
  "coolingElectricalEnergyDaily",
  "heatpumpThermalEnergyDaily",
  "heatpumpCoolingEnergyDaily",
  "boilerThermalEnergyDaily",
  "systemThermalEnergyDaily",
];

export function getSettingsStorageRefreshKeys() {
  return [...new Set(SETTINGS_STORAGE_KEYS)];
}
