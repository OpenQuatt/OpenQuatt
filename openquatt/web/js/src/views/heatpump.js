import { getEntityDisplayUnit, getEntityNumericValue, getEntityStateText, getLiveHeatingCopValue, hasEntity, isChillConfigured, isEntityActive, isHeatPumpDefrosting } from "../core/app-shared.js";
import { CHILL_HELP_CHILL_ONLY, HP_PANEL_CONFIGS } from "../core/config.js";
import { getEntityValue, parseLooseNumber } from "../core/entity-store.js";
import { formatFailures, formatWarningFailures } from "../core/failure-format.js";
import { getOverviewControlsRenderSignature, getRenderSignature } from "../core/render-signatures.js";
import { state } from "../core/state.js";
import { syncMotionAnimations } from "../core/motion.js";
import { getInstallationMonitoringModel } from "../core/installation-monitoring.js";
import { getHeatPumpStatusPresentation } from "../core/incident-monitoring.js";
import { getWarmupProgressText } from "../features/warmup-progress.js";
import { setViewPatchControls } from "../core/view-patch-controls.js";
import { getInstallationTopology } from "../features/device-context.js";
import { formatNumericState } from "../core/formatting.js";
import { formatEstimatedCurrent, formatOverviewReading, getHeatPumpPanelStatusLabel, getOverviewStatusModel, getOverviewStrategyLabel, getOverviewStrategySectionModel, getOverviewTempsModel, getOverviewTempsRenderSignature, getOverviewTopCards, getOverviewTrendRenderSignature, patchHpPanelStatusRow, patchOverviewTrendCurrentValues, renderHpPanelStatusRow, renderOverviewControlPanels, renderOverviewInstallationMonitoringNotice, renderOverviewNarrativePanel, renderOverviewStatCards, renderOverviewStatusPanel, renderOverviewSummaryShell, renderOverviewTempsPanel, renderOverviewTrendsPanel, renderTempRow, syncOverviewTrendInteractions } from "./overview.js";
import { escapeHtml } from "../core/html.js";
import { render } from "../core/render-scheduler.js";
import { formatNumber, t, translateFirmwareText } from "../i18n/index.js";
import { replaceOuterHtmlIfSignatureChanged, setInnerHtmlIfChanged } from "./view-utils.js";
import { renderStatCard } from "./stat-card.js";

  export function getHeatPumpRuntimeModel(title, keys, accent) {
    const defrostActive = isHeatPumpDefrosting(keys);
    const mode = defrostActive ? t("heatpump.modeDefrost") : formatWorkingMode(getEntityStateText(keys.mode, "Unknown"));
    const failures = formatFailures(getEntityStateText(keys.failures, "None"));
    const warningFailures = formatWarningFailures(failures);
    const running = mode === t("heatpump.modeHeating") || mode === t("heatpump.modeCooling") || defrostActive;
    return {
      mode,
      defrostActive,
      failures,
      warningFailures,
      running,
      thermalKey: mode === t("heatpump.modeCooling") ? keys.cooling : keys.heat,
      schematic: buildHeatPumpSchematicModel(title, keys, accent, mode, defrostActive, warningFailures, running),
    };
  }

  export function renderHeatPumpPanelTitle(title, layoutAction = null) {
    return `<h3>${escapeHtml(title)}</h3>${layoutAction ? `<button class="oq-overview-hp-card-action" type="button" data-oq-action="select-hp-layout" data-hp-layout="${escapeHtml(layoutAction.layout)}">${renderMagnifyActionIcon(layoutAction.layout === "equal" ? "minus" : "plus")}<span>${escapeHtml(layoutAction.label)}</span></button>` : ""}`;
  }

  export function renderHeatPumpPanelStatus(mode, running, warningActive, failureText) {
    return `<div class="oq-overview-hp-status">${renderHpPanelStatusRow(mode, running, warningActive, failureText)}</div>`;
  }

  export function formatHeatPumpSummaryMode(mode, defrostActive) {
    if (defrostActive) {
      return t("heatpump.summaryDefrost");
    }
    if (mode === t("heatpump.modeDefrostTransition")) {
      return t("heatpump.summaryDefrostTransition");
    }
    if (mode === t("heatpump.modeHeating")) {
      return t("heatpump.summaryHeating");
    }
    if (mode === t("heatpump.modeCooling")) {
      return t("heatpump.summaryCooling");
    }
    if (mode === t("heatpump.modeStandby")) {
      return t("heatpump.summaryStandby");
    }
    return t("heatpump.summaryUnknown");
  }

  export function renderHeatPumpSummary(heatPumpPanels) {
    if (!Array.isArray(heatPumpPanels) || heatPumpPanels.length === 0) {
      return "";
    }
    // While the heat pumps run for the Chills alone, a heating or cooling heat pump says so. Only
    // with a configured Chill: the status stops being polled once the last one is gone.
    const forChill = isChillConfigured() && getEntityStateText("chillHeatPumpHelp", "") === CHILL_HELP_CHILL_ONLY;
    return `<p class="oq-overview-hp-summary">${escapeHtml(heatPumpPanels.map((panel) => {
      const mode = formatWorkingMode(getEntityStateText(panel.keys.mode, "Unknown"));
      const defrosting = isHeatPumpDefrosting(panel.keys);
      const summary = formatHeatPumpSummaryMode(mode, defrosting);
      const running = !defrosting && (mode === t("heatpump.modeHeating") || mode === t("heatpump.modeCooling"));
      return `${panel.title} ${forChill && running ? t("heatpump.summaryForChill", { mode: summary }) : summary}`;
    }).join(", "))}</p>`;
  }

  export function formatComponentPositionLabel(key) {
    const entity = state.entities[key];
    if (!entity) {
      return t("heatpump.position", { value: "—" });
    }
    const numeric = getEntityNumericValue(key);
    if (!Number.isNaN(numeric)) {
      return t("heatpump.position", { value: formatNumericState(numeric, 0, entity.uom || "") });
    }
    return t("heatpump.position", { value: getEntityStateText(key) });
  }

  export function formatFourWayPositionLabel(key) {
    if (!hasEntity(key)) {
      return t("heatpump.position", { value: "—" });
    }
    return t("heatpump.position", { value: isEntityActive(key) ? t("heatpump.positionCooling") : t("heatpump.positionHeating") });
  }

  export function formatWorkingMode(value) {
    const raw = String(value || "").trim();
    if (!raw || raw === "Unknown") {
      return t("overview.statusUnknown");
    }
    if (raw === "Standby") {
      return t("heatpump.modeStandby");
    }
    if (raw === "Heating") {
      return t("heatpump.modeHeating");
    }
    if (raw === "Cooling") {
      return t("heatpump.modeCooling");
    }
    if (raw === "Defrost") {
      return t("heatpump.modeDefrostTransition");
    }
    return raw;
  }

  export function renderTechPipeLayer(id, tone, d, animated = true, flowVariant = "default") {
    return `
      <g class="oq-hp-tech-pipe oq-hp-tech-pipe--${escapeHtml(tone)}" data-oq-pipe="${escapeHtml(id)}">
        <path class="oq-hp-tech-pipe-base" d="${escapeHtml(d)}" />
        <path class="oq-hp-tech-pipe-core" d="${escapeHtml(d)}" />
        ${animated ? `<path class="oq-hp-tech-pipe-flow" data-oq-flow-variant="${escapeHtml(flowVariant)}" d="${escapeHtml(d)}" />` : ""}
      </g>
    `;
  }

  export function renderTechTooltipIcon(icon, centerX, centerY) {
    if (icon === "temperature") {
      return `
        <svg
          class="oq-hp-tech-tooltip-icon-svg oq-hp-tech-tooltip-icon-svg--temperature"
          x="${centerX - 10}"
          y="${centerY - 10}"
          width="20"
          height="20"
          viewBox="0 0 24 24"
          aria-hidden="true"
        >
          <path class="oq-hp-tech-tooltip-icon-mdi" d="M15 13V5A3 3 0 0 0 9 5V13A5 5 0 1 0 15 13M12 4A1 1 0 0 1 13 5V12H11V5A1 1 0 0 1 12 4Z" />
        </svg>
      `;
    }
    if (icon === "pressure") {
      return `
        <svg
          class="oq-hp-tech-tooltip-icon-svg oq-hp-tech-tooltip-icon-svg--component"
          x="${centerX - 10}"
          y="${centerY - 10}"
          width="20"
          height="20"
          viewBox="0 0 24 24"
          aria-hidden="true"
        >
          <path
            class="oq-hp-tech-tooltip-icon-mdi"
            d="M12,2A10,10 0 0,0 2,12A10,10 0 0,0 12,22A10,10 0 0,0 22,12A10,10 0 0,0 12,2M12,4A8,8 0 0,1 20,12C20,14.4 19,16.5 17.3,18C15.9,16.7 14,16 12,16C10,16 8.2,16.7 6.7,18C5,16.5 4,14.4 4,12A8,8 0 0,1 12,4M14,5.89C13.62,5.9 13.26,6.15 13.1,6.54L11.81,9.77L11.71,10C11,10.13 10.41,10.6 10.14,11.26C9.73,12.29 10.23,13.45 11.26,13.86C12.29,14.27 13.45,13.77 13.86,12.74C14.12,12.08 14,11.32 13.57,10.76L13.67,10.5L14.96,7.29L14.97,7.26C15.17,6.75 14.92,6.17 14.41,5.96C14.28,5.91 14.15,5.89 14,5.89M10,6A1,1 0 0,0 9,7A1,1 0 0,0 10,8A1,1 0 0,0 11,7A1,1 0 0,0 10,6M7,9A1,1 0 0,0 6,10A1,1 0 0,0 7,11A1,1 0 0,0 8,10A1,1 0 0,0 7,9M17,9A1,1 0 0,0 16,10A1,1 0 0,0 17,11A1,1 0 0,0 18,10A1,1 0 0,0 17,9Z"
          />
        </svg>
      `;
    }
    if (icon === "defrost") {
      return `
        <svg
          class="oq-hp-tech-tooltip-icon-svg oq-hp-tech-tooltip-icon-svg--component"
          x="${centerX - 10}"
          y="${centerY - 10}"
          width="20"
          height="20"
          viewBox="0 0 24 24"
          aria-hidden="true"
        >
          <path
            class="oq-hp-tech-tooltip-icon-mdi"
            d="M8 17.85C8 19.04 7.11 20 6 20S4 19.04 4 17.85C4 16.42 6 14 6 14S8 16.42 8 17.85M16.46 12V10.56L18.46 9.43L20.79 10.05L21.31 8.12L19.54 7.65L20 5.88L18.07 5.36L17.45 7.69L15.45 8.82L13 7.38V5.12L14.71 3.41L13.29 2L12 3.29L10.71 2L9.29 3.41L11 5.12V7.38L8.5 8.82L6.5 7.69L5.92 5.36L4 5.88L4.47 7.65L2.7 8.12L3.22 10.05L5.55 9.43L7.55 10.56V12H2V13H22V12H16.46M9.5 12V10.56L12 9.11L14.5 10.56V12H9.5M20 17.85C20 19.04 19.11 20 18 20S16 19.04 16 17.85C16 16.42 18 14 18 14S20 16.42 20 17.85M14 20.85C14 22.04 13.11 23 12 23S10 22.04 10 20.85C10 19.42 12 17 12 17S14 19.42 14 20.85Z"
          />
        </svg>
      `;
    }
    if (icon === "flow") {
      return `
        <svg
          class="oq-hp-tech-tooltip-icon-svg oq-hp-tech-tooltip-icon-svg--component"
          x="${centerX - 10}"
          y="${centerY - 10}"
          width="20"
          height="20"
          viewBox="0 0 20 20"
          aria-hidden="true"
        >
          <path class="oq-hp-tech-tooltip-icon-stroke" d="M3.5 8.2 C5.1 6.8 6.8 6.8 8.4 8.2 C10 9.6 11.7 9.6 13.3 8.2 C14.4 7.2 15.6 7 16.5 7.1" />
          <path class="oq-hp-tech-tooltip-icon-stroke" d="M3.5 12.1 C5.1 10.7 6.8 10.7 8.4 12.1 C10 13.5 11.7 13.5 13.3 12.1 C14.4 11.1 15.6 10.9 16.5 11" />
        </svg>
      `;
    }
    if (icon === "fan") {
      return `
        <svg
          class="oq-hp-tech-tooltip-icon-svg oq-hp-tech-tooltip-icon-svg--component"
          x="${centerX - 10}"
          y="${centerY - 10}"
          width="20"
          height="20"
          viewBox="0 0 20 20"
          aria-hidden="true"
        >
          <circle class="oq-hp-tech-tooltip-icon-fill" cx="10" cy="10" r="1.7" />
          <path class="oq-hp-tech-tooltip-icon-fill" d="M10 3.1 C12.1 5 12.4 6.7 10.9 9.1 C9 8.9 8.1 7.7 8.2 6.1 C8.3 4.7 8.9 3.7 10 3.1 Z" />
          <path class="oq-hp-tech-tooltip-icon-fill" d="M16.9 10 C15 12.1 13.3 12.4 10.9 10.9 C11.1 9 12.3 8.1 13.9 8.2 C15.3 8.3 16.3 8.9 16.9 10 Z" />
          <path class="oq-hp-tech-tooltip-icon-fill" d="M10 16.9 C7.9 15 7.6 13.3 9.1 10.9 C11 11.1 11.9 12.3 11.8 13.9 C11.7 15.3 11.1 16.3 10 16.9 Z" />
          <path class="oq-hp-tech-tooltip-icon-fill" d="M3.1 10 C5 7.9 6.7 7.6 9.1 9.1 C8.9 11 7.7 11.9 6.1 11.8 C4.7 11.7 3.7 11.1 3.1 10 Z" />
        </svg>
      `;
    }
    if (icon === "eev") {
      return `
        <svg
          class="oq-hp-tech-tooltip-icon-svg oq-hp-tech-tooltip-icon-svg--component"
          x="${centerX - 10}"
          y="${centerY - 10}"
          width="20"
          height="20"
          viewBox="0 0 20 20"
          aria-hidden="true"
        >
          <polygon class="oq-hp-tech-tooltip-icon-fill" points="4.5,5.1 10,10 4.5,14.9" />
          <polygon class="oq-hp-tech-tooltip-icon-fill" points="15.5,5.1 10,10 15.5,14.9" />
        </svg>
      `;
    }
    if (icon === "fourway") {
      return `
        <svg
          class="oq-hp-tech-tooltip-icon-svg oq-hp-tech-tooltip-icon-svg--component"
          x="${centerX - 10}"
          y="${centerY - 10}"
          width="20"
          height="20"
          viewBox="0 0 20 20"
          aria-hidden="true"
        >
          <rect class="oq-hp-tech-tooltip-icon-stroke" x="7" y="7" width="6" height="6" rx="1.8" />
          <path class="oq-hp-tech-tooltip-icon-stroke" d="M10 3.5 V7 M10 13 V16.5 M3.5 10 H7 M13 10 H16.5" />
          <circle class="oq-hp-tech-tooltip-icon-fill" cx="10" cy="10" r="1.5" />
        </svg>
      `;
    }
    return `
      <g class="oq-hp-tech-tooltip-icon-wrap" transform="translate(${centerX - 10} ${centerY - 10})">
        <path class="oq-hp-tech-tooltip-icon-wave" d="M2 15 L7 9 L12 15 L17 9" />
      </g>
    `;
  }

  export function renderTechTooltip({ bind, modifier, x, y, width, kicker, detail, detailBind = "", icon = "heater", direction = "down" }) {
    const height = 44;
    const badgeCx = x + 26;
    const badgeCy = y + 22;
    const detailBindAttr = detailBind ? ` data-oq-bind="${escapeHtml(detailBind)}"` : "";
    let pointerPath = "";
    if (direction === "up") {
      const pointerMid = x + Math.round(width * 0.52);
      pointerPath = `M${pointerMid - 6} ${y} L${pointerMid} ${y - 8} L${pointerMid + 6} ${y} Z`;
    } else if (direction === "left") {
      const pointerMid = y + Math.round(height * 0.5);
      pointerPath = `M${x} ${pointerMid - 6} L${x - 8} ${pointerMid} L${x} ${pointerMid + 6} Z`;
    } else if (direction === "right") {
      const pointerMid = y + Math.round(height * 0.5);
      pointerPath = `M${x + width} ${pointerMid - 6} L${x + width + 8} ${pointerMid} L${x + width} ${pointerMid + 6} Z`;
    } else {
      const pointerMid = x + Math.round(width * 0.52);
      pointerPath = `M${pointerMid - 6} ${y + height} L${pointerMid} ${y + height + 8} L${pointerMid + 6} ${y + height} Z`;
    }
    return `
      <g
        class="oq-hp-tech-tooltip oq-hp-tech-tooltip--${escapeHtml(modifier)}"
        data-oq-bind="${escapeHtml(bind)}-tooltip"
        data-oq-tooltip-width="${width}"
        data-oq-tooltip-direction="${escapeHtml(direction)}"
        aria-hidden="true"
      >
        <g class="oq-hp-tech-tooltip-body">
          <rect class="oq-hp-tech-tooltip-panel" x="${x}" y="${y}" width="${width}" height="${height}" rx="12" />
          <circle class="oq-hp-tech-tooltip-accent" cx="${badgeCx}" cy="${badgeCy}" r="11.5" />
          ${renderTechTooltipIcon(icon, badgeCx, badgeCy)}
          <text class="oq-hp-tech-tooltip-kicker" x="${x + TECH_TOOLTIP_TEXT_X}" y="${y + 16}">${escapeHtml(kicker)}</text>
          <text class="oq-hp-tech-tooltip-detail" x="${x + TECH_TOOLTIP_TEXT_X}" y="${y + 32}"${detailBindAttr}>${escapeHtml(detail)}</text>
        </g>
        <path class="oq-hp-tech-tooltip-pointer" d="${pointerPath}" />
      </g>
    `;
  }

  // Texts in a tooltip start this far in and keep this much room on the right.
  const TECH_TOOLTIP_TEXT_X = 48;
  const TECH_TOOLTIP_TEXT_END_PAD = 14;
  // Share of the extra width that goes to the left, so the pointer stays on its reading.
  const TECH_TOOLTIP_GROW_LEFT = { right: 1, left: 0, up: 0.52, down: 0.52 };

  // Widens a tooltip whose texts outgrow its drawn width (longer translations, Chill
  // labels, live values). Called when the tooltip is shown, so the texts are laid out.
  export function fitTechTooltip(tooltip) {
    const panel = tooltip?.querySelector(".oq-hp-tech-tooltip-panel");
    const body = tooltip?.querySelector(".oq-hp-tech-tooltip-body");
    const baseWidth = Number(tooltip?.dataset.oqTooltipWidth);
    if (!panel || !body || !Number.isFinite(baseWidth)) {
      return;
    }
    let textWidth = 0;
    tooltip.querySelectorAll(".oq-hp-tech-tooltip-kicker, .oq-hp-tech-tooltip-detail").forEach((text) => {
      if (typeof text.getComputedTextLength === "function") {
        textWidth = Math.max(textWidth, text.getComputedTextLength());
      }
    });
    const extra = Math.max(0, Math.ceil(TECH_TOOLTIP_TEXT_X + textWidth + TECH_TOOLTIP_TEXT_END_PAD - baseWidth));
    const growLeft = TECH_TOOLTIP_GROW_LEFT[tooltip.dataset.oqTooltipDirection] ?? TECH_TOOLTIP_GROW_LEFT.down;
    const shift = Math.round(extra * growLeft);
    panel.setAttribute("width", String(baseWidth + extra));
    if (shift > 0) {
      body.setAttribute("transform", `translate(${-shift} 0)`);
    } else {
      body.removeAttribute("transform");
    }
  }

  export function renderTechWaterReading({ bind, x, y, width, value, label, ariaLabel = "", align = "start", caption = "" }) {
    const resolvedAriaLabel = ariaLabel || t("heatpump.temperatureAria", { label, value });
    const isEndAligned = align === "end";
    const isCenterAligned = align === "center";
    const textAnchor = isCenterAligned ? "middle" : isEndAligned ? "end" : "start";
    const textX = isCenterAligned ? x + (width / 2) : isEndAligned ? x + width - 2 : x + 2;
    return `
      <g
        class="oq-hp-tech-water-reading"
        data-oq-bind="${escapeHtml(bind)}-reading"
        data-oq-tooltip-target="${escapeHtml(bind)}"
        tabindex="0"
        aria-label="${escapeHtml(resolvedAriaLabel)}"
      >
        <rect class="oq-hp-tech-water-reading-hit" x="${x}" y="${y}" width="${width}" height="18" rx="9" fill="rgba(255,255,255,0.001)" stroke="none" />
        ${caption ? `<text class="oq-hp-tech-water-reading-caption" x="${textX}" y="${y - 1}" text-anchor="${textAnchor}">${escapeHtml(caption)}</text>` : ""}
        <text class="oq-hp-tech-water-reading-value" x="${textX}" y="${y + 13}" text-anchor="${textAnchor}" data-oq-bind="${escapeHtml(bind)}-value">${escapeHtml(value)}</text>
      </g>
    `;
  }

  export function renderTechReadingWithTooltip({ tooltip, ...reading }) {
    return `${renderTechWaterReading(reading)}${renderTechTooltip({ bind: reading.bind, ...tooltip })}`;
  }

  export function renderTechHotspotWithTooltip({ bind, ariaLabel, x, y, width, height, rx, tooltip }) {
    return `
      <g class="oq-hp-tech-hotspot" data-oq-bind="${escapeHtml(bind)}-trigger" data-oq-tooltip-target="${escapeHtml(bind)}" tabindex="0" aria-label="${escapeHtml(ariaLabel)}">
        <rect class="oq-hp-tech-hotspot-hit" x="${x}" y="${y}" width="${width}" height="${height}" rx="${rx}" />
      </g>
      ${renderTechTooltip({ bind, ...tooltip })}
    `;
  }

  export function renderTechTooltipTriggerGroup({ bind, className, active, ariaLabel, attrs = "", activeClass = "is-active", content, tooltip }) {
    const resolvedClassName = [className, active && activeClass ? activeClass : ""].filter(Boolean).join(" ");
    return `
      <g class="${resolvedClassName}" data-oq-bind="${escapeHtml(bind)}" data-oq-tooltip-target="${escapeHtml(bind)}" tabindex="${active ? "0" : "-1"}" aria-label="${escapeHtml(ariaLabel)}" ${attrs}>
        ${content}
      </g>
      ${renderTechTooltip({ bind, ...tooltip })}
    `;
  }

  function renderHeatPumpFooterValue(value, valueSuffix) {
    return `${escapeHtml(value)}${valueSuffix ? ` <small>${escapeHtml(valueSuffix)}</small>` : ""}`;
  }

  export function renderHeatPumpFooterItem({ label, value, valueSuffix, bind, ariaLabel = "", valueBind = "", labelBind = "", labelMarkup = "" }) {
    return `
      <div class="oq-hp-tech-footer-item">
        <span${ariaLabel ? ` aria-label="${escapeHtml(ariaLabel)}"` : ""}${labelBind ? ` data-oq-bind="${escapeHtml(labelBind)}"` : ""}>${labelMarkup || escapeHtml(label)}</span>
        <strong${valueBind ? ` data-oq-bind="${escapeHtml(valueBind)}"` : ""}>${renderHeatPumpFooterValue(value, valueSuffix)}</strong>
      </div>
    `;
  }

  export function formatHeatPumpReading(key, decimals, fallbackUnit = "") {
    const numeric = getEntityNumericValue(key);
    if (Number.isNaN(numeric)) {
      return getEntityStateText(key);
    }
    return formatOverviewReading(formatNumericState(numeric, decimals, getEntityDisplayUnit(key, fallbackUnit)));
  }

  export function getHeatPumpFlowReading(flowKey) {
    const v1 = getEntityValue("hpGeneration") === "V1";
    const sharedDuo = v1 && getInstallationTopology() === "duo";
    const generation = sharedDuo ? getEntityValue(flowKey.slice(0, 3) + "Generation") : "";
    const useShared = sharedDuo && generation !== "V1.5" && generation !== "V2";
    const shared = ["flowSelected", "controllerFlow", "flowLocal"];
    const flowKeys = useShared ? [flowKey, ...shared]
      : v1 && !sharedDuo && flowKey === "hp1Flow" ? [...shared, flowKey] : [flowKey];

    for (const key of flowKeys) {
      const value = parseLooseNumber(getEntityValue(key));
      if (!Number.isFinite(value) || value < 0) continue;
      // V1 has no ODU flow meter. In an undetected unit, a zero alone
      // does not prove a meter exists. Never substitute for a known meter.
      if (useShared && key === flowKey && (generation === "V1" || value === 0)) continue;
      return { value, text: formatNumericState(value, 0, getEntityDisplayUnit(key, "L/h")) };
    }

    return { value: NaN, text: sharedDuo ? "—" : getEntityStateText(flowKeys.find(hasEntity) || flowKey) };
  }

  export function buildHeatPumpSchematicModel(title, keys, accent, mode, defrostActive, failures, running) {
    const freqValue = getEntityNumericValue(keys.freq);
    const freqText = Number.isNaN(freqValue) ? "—" : String(Math.round(freqValue));
    const freqDemand = parseLooseNumber(getEntityValue(keys.freqDemand));
    const compressorFreqDemandText = t("heatpump.frequencyDemand", { value: formatNumericState(freqDemand, 0, "Hz") });
    const powerValue = parseLooseNumber(getEntityValue(keys.power));
    const heatValue = getEntityNumericValue(keys.heat);
    const coolingValue = getEntityNumericValue(keys.cooling);
    const flowReading = getHeatPumpFlowReading(keys.flow);
    const flowValue = flowReading.value;
    const thermalValue = mode === t("heatpump.modeCooling") ? coolingValue : heatValue;
    const animated = running || (!Number.isNaN(freqValue) && freqValue > 0) || (!Number.isNaN(powerValue) && powerValue > 80) || (!Number.isNaN(heatValue) && heatValue > 150);
    const waterFlowActive = !Number.isNaN(flowValue) && flowValue > 0;
    const statusText = getHeatPumpPanelStatusLabel(mode, animated);
    const failureText = failures === t("failures.none") ? t("failures.noneShort") : failures;
    const warningActive = failureText !== t("failures.noneShort");
    const defrostText = defrostActive ? t("heatpump.activeOn") : t("heatpump.activeOff");
    const waterOutText = formatHeatPumpReading(keys.waterOut, 1, "°C");
    const waterInText = formatHeatPumpReading(keys.waterIn, 1, "°C");
    const flowText = flowReading.text;
    const evaporatorCoilTempText = formatHeatPumpReading(keys.evaporatorCoilTemp, 1, "°C");
    const innerCoilTempText = formatHeatPumpReading(keys.innerCoilTemp, 1, "°C");
    const outsideTempText = formatHeatPumpReading(keys.outsideTemp, 1, "°C");
    const dischargePressureText = formatHeatPumpReading(keys.condenserPressure, 1, "bar");
    const dischargeTempText = formatHeatPumpReading(keys.dischargeTemp, 1, "°C");
    const suctionPressureText = formatHeatPumpReading(keys.evaporatorPressure, 1, "bar");
    const suctionTempText = formatHeatPumpReading(keys.returnTemp, 1, "°C");
    const bottomPlateActive = isEntityActive(keys.bottomPlate);
    const crankcaseActive = isEntityActive(keys.crankcase);
    const eevPositionText = formatComponentPositionLabel(keys.eev);
    const fourWayPositionText = formatFourWayPositionLabel(keys.fourWay);
    const powerText = formatOverviewReading(formatNumericState(powerValue, 0, "W"));
    const heatText = formatOverviewReading(formatNumericState(thermalValue, 0, "W"));
    const efficiencyValue = mode === t("heatpump.modeCooling")
      ? parseLooseNumber(getEntityValue(keys.eer))
      : getLiveHeatingCopValue(keys.cop);
    const efficiencyText = defrostActive ? t("heatpump.copNotApplicable") : formatNumericState(efficiencyValue, 1);
    const efficiencyLabel = mode === t("heatpump.modeCooling") ? t("overview.topCopEer") : t("overview.topCop");
    const heatLabel = mode === t("heatpump.modeCooling") ? t("heatpump.heatCoolLabel") : t("heatpump.heatWarmLabel");
    const heatDescription = mode === t("heatpump.modeCooling") ? t("heatpump.heatCoolNote") : t("heatpump.heatWarmNote");
    const fanRpmValue = getEntityNumericValue(keys.fanSpeed);
    const fanRunning = !Number.isNaN(fanRpmValue) && fanRpmValue > 0;
    const fanRpmText = Number.isNaN(fanRpmValue)
      ? "—"
      : `${Math.round(fanRpmValue)} rpm`;
    const reverseCycle = defrostActive || mode === t("heatpump.modeCooling");
    const leftExchangerTitle = reverseCycle ? t("heatpump.exchangerEvaporator") : t("heatpump.exchangerCondenser");
    const rightExchangerTitle = reverseCycle ? t("heatpump.exchangerCondenser") : t("heatpump.exchangerEvaporator");
    const circuit = buildRefrigerantCircuit(reverseCycle);
    const { supplyLineTone, returnLineTone } = circuit;
    const boardClass = [
      "oq-hp-schematic-board",
      `oq-hp-schematic-board--${accent}`,
      animated ? "is-running" : "",
      waterFlowActive ? "is-water-flowing" : "",
      fanRunning ? "is-fan-running" : "",
      reverseCycle ? "is-reversed" : "",
      defrostActive ? "is-defrost" : "",
    ].filter(Boolean).join(" ");

    return {
      title,
      boardClass,
      statusText,
      failureText,
      warningActive,
      waterFlowActive,
      defrostActive,
      defrostText,
      mode,
      reverseCycle,
      compressorFreqText: `${freqText} Hz`,
      compressorFreqDemandText,
      compressorFreqAria: t("heatpump.readingFreq", { value: `${freqText} Hz`, demand: compressorFreqDemandText }),
      leftExchangerTitle,
      rightExchangerTitle,
      supplyLineTone,
      returnLineTone,
      waterOutText,
      waterInText,
      flowText,
      evaporatorCoilTempText,
      innerCoilTempText,
      outsideTempText,
      dischargePressureText,
      dischargeTempText,
      suctionPressureText,
      suctionTempText,
      bottomPlateActive,
      crankcaseActive,
      eevPositionText,
      fourWayPositionText,
      powerText,
      estimatedCurrent: formatEstimatedCurrent(powerValue),
      heatText,
      heatLabel,
      heatDescription,
      efficiencyText,
      efficiencyLabel,
      fanRpmText,
      ...circuit,
    };
  }

  // Refrigerant circuit of the schematic: the water-side exchanger on the left, the air coil on
  // the right, compressor, four-way valve and EEV in between. reverseCycle swaps which side
  // condenses (heat pump cooling or defrost; a Chill heating its room uses the same reversal).
  export function buildRefrigerantCircuit(reverseCycle) {
    const supplyLineTone = reverseCycle ? "return" : "supply";
    const returnLineTone = reverseCycle ? "supply" : "return";
    const lineJumpLeft = 360;
    const lineJumpRight = 384;
    const lineJumpPeakY = 214;
    const hotgasExternal = reverseCycle
      ? `M290 234 H${lineJumpLeft} Q372 ${lineJumpPeakY} ${lineJumpRight} 234 H436 V134 H480`
      : "M266 234 H180 V134 H164";
    const suctionExternal = reverseCycle
      ? "M164 134 H180 V234 H266"
      : `M480 134 H436 V234 H${lineJumpRight} Q372 ${lineJumpPeakY} ${lineJumpLeft} 234 H290`;
    const liquidPath = reverseCycle ? "M480 294 H337" : "M164 294 H315";
    const expansionPath = reverseCycle ? "M315 294 H164" : "M337 294 H480";
    return {
      supplyLineTone,
      returnLineTone,
      hotgasValveHeat: "M278 220 C278 228 273 234 266 234",
      hotgasValveCool: "M278 220 C278 228 283 234 290 234",
      suctionValveHeat: "M290 234 C284 234 279 240 278 248",
      suctionValveCool: "M266 234 C272 234 277 240 278 248",
      leftValveTone: reverseCycle ? "suction" : "hotgas",
      rightValveTone: reverseCycle ? "hotgas" : "suction",
      pipes: {
        supply: { tone: supplyLineTone, d: "M104 134 H18", animated: true, flowVariant: "water" },
        return: { tone: returnLineTone, d: "M18 294 H104", animated: true, flowVariant: "water" },
        compressorDischarge: { tone: "hotgas", d: "M296 150 H278 V220", animated: true, flowVariant: "default" },
        hotgasExternal: { tone: "hotgas", d: hotgasExternal, animated: true, flowVariant: "default" },
        liquid: { tone: "liquid", d: liquidPath, animated: true, flowVariant: "default" },
        expansion: { tone: "expansion", d: expansionPath, animated: true, flowVariant: "default" },
        suctionExternal: { tone: "suction", d: suctionExternal, animated: true, flowVariant: "default" },
        suctionCompressor: { tone: "suction", d: "M278 248 V268 H372 V150 H356", animated: true, flowVariant: "default" },
      },
    };
  }

  export const HEAT_PUMP_READINGS = [
    { bind: "flow", x: 52, y: 308, width: 72, valueKey: "flowText", labelKey: "heatpump.readingFlow", align: "center", tooltip: { modifierKey: "returnLineTone", icon: "flow", x: 110, y: 276, width: 126, kickerKey: "heatpump.readingFlow", detailKey: "heatpump.readingFlowDetail", direction: "left" } },
    { bind: "discharge-pressure", x: 218, y: 138, width: 50, valueKey: "dischargePressureText", labelKey: "heatpump.readingDischargePressure", align: "end", tooltip: { modifier: "warm", icon: "pressure", x: 82, y: 120, width: 118, kickerKey: "heatpump.detailPressure", detailKey: "heatpump.detailDischargeSide", direction: "right" } },
    { bind: "discharge-temp", x: 218, y: 166, width: 50, valueKey: "dischargeTempText", labelKey: "heatpump.readingDischargeTemp", align: "end", tooltip: { modifier: "warm", icon: "temperature", x: 80, y: 174, width: 142, kickerKey: "heatpump.detailTemperature", detailKey: "heatpump.detailDischargeSide", direction: "right" } },
    { bind: "suction-pressure", x: 378, y: 138, width: 50, valueKey: "suctionPressureText", labelKey: "heatpump.readingSuctionPressure", tooltip: { modifier: "component", icon: "pressure", x: 438, y: 120, width: 118, kickerKey: "heatpump.detailPressure", detailKey: "heatpump.detailSuctionSide", direction: "left" } },
    { bind: "suction-temp", x: 378, y: 166, width: 50, valueKey: "suctionTempText", labelKey: "heatpump.readingSuctionTemp", tooltip: { modifier: "component", icon: "temperature", x: 414, y: 174, width: 142, kickerKey: "heatpump.detailTemperature", detailKey: "heatpump.detailSuctionSide", direction: "left" } },
    { bind: "inner-coil-temp", x: 120, y: 166, width: 52, valueKey: "innerCoilTempText", labelKey: "heatpump.readingInnerCoil", align: "center", tooltip: { modifier: "component", icon: "temperature", x: 174, y: 148, width: 132, kickerKey: "heatpump.detailTemperature", detailKey: "heatpump.detailCondenser", direction: "right" } },
    { bind: "evaporator-temp", x: 484, y: 166, width: 52, valueKey: "evaporatorCoilTempText", labelKey: "heatpump.readingEvaporator", align: "center", tooltip: { modifier: "component", icon: "temperature", x: 344, y: 148, width: 132, kickerKey: "heatpump.detailTemperature", detailKey: "heatpump.detailEvaporator", direction: "right" } },
    { bind: "outside-temp", x: 548, y: 110, width: 48, valueKey: "outsideTempText", labelKey: "heatpump.readingOutside", align: "center", tooltip: { modifier: "component", icon: "temperature", x: 424, y: 92, width: 136, kickerKey: "heatpump.detailTemperature", detailKey: "heatpump.detailOutsideAir", direction: "right" } },
    { bind: "fan-speed", x: 520, y: 258, width: 60, valueKey: "fanRpmText", labelKey: "heatpump.readingFan", align: "center", tooltip: { modifier: "component", icon: "fan", x: 410, y: 236, width: 118, kickerKey: "heatpump.detailFan", detailKey: "heatpump.detailFanSpeed", direction: "right" } },
    { bind: "supply", x: 22, y: 114, width: 58, valueKey: "waterOutText", labelKey: "heatpump.readingSupply", ariaKey: "heatpump.readingSupplyAria", tooltip: { modifierKey: "supplyLineTone", icon: "temperature", x: 96, y: 96, width: 124, kickerKey: "heatpump.detailTemperature", detailKey: "heatpump.readingSupply", direction: "left" } },
    { bind: "return", x: 22, y: 274, width: 58, valueKey: "waterInText", labelKey: "heatpump.readingReturn", ariaKey: "heatpump.readingReturnAria", tooltip: { modifierKey: "returnLineTone", icon: "temperature", x: 96, y: 252, width: 124, kickerKey: "heatpump.detailTemperature", detailKey: "heatpump.readingReturn", direction: "left" } },
  ];

  function resolveHeatPumpReading(reading) {
    return {
      ...reading,
      label: t(reading.labelKey),
      caption: reading.captionKey ? t(reading.captionKey) : "",
      ariaLabel: reading.ariaKey ? t(reading.ariaKey) : undefined,
      tooltip: {
        ...reading.tooltip,
        kicker: t(reading.tooltip.kickerKey),
        detail: t(reading.tooltip.detailKey),
      },
    };
  }

  function getHeatPumpReadingAria(reading, model) {
    const resolved = resolveHeatPumpReading(reading);
    return `${resolved.ariaLabel || resolved.label} ${model[reading.valueKey]}`;
  }

  export function renderHeatPumpSchematic(model) {
    const svgIdBase = String(model.title || "hp").toLowerCase().replace(/[^a-z0-9]+/g, "-");
    const condWaterHeatGradientId = `${svgIdBase}-cond-water-heat`;
    const condWaterCoolGradientId = `${svgIdBase}-cond-water-cool`;
    const condRefGradientId = `${svgIdBase}-cond-ref`;
    // Which end of the water side is warm; a model may set it apart from the refrigerant cycle.
    const waterReversed = model.waterReversed ?? model.reverseCycle;
    const activeCondWaterGradientId = waterReversed ? condWaterCoolGradientId : condWaterHeatGradientId;
    // A model may bring its own footer and reading set (the Chill reuses this drawing).
    const footerItems = model.footerItems || [
      { label: t("heatpump.footerMode"), value: model.mode, valueBind: "footer-mode" },
      { label: t("heatpump.compactPower"), ariaLabel: t("heatpump.compactPower"), labelMarkup: t("heatpump.footerPowerShort"), value: model.powerText, valueSuffix: model.estimatedCurrent, valueBind: "footer-power" },
      { label: model.heatLabel, ariaLabel: model.heatLabel, labelBind: "footer-heat-label", labelMarkup: model.heatLabel === t("heatpump.heatCoolLabel") ? t("heatpump.footerHeatCool") : t("heatpump.footerHeatWarm"), value: model.heatText, valueBind: "footer-heat" },
      { label: model.efficiencyLabel, labelBind: "footer-efficiency-label", value: model.efficiencyText, valueBind: "footer-efficiency" },
    ];
    const readings = (model.readings || HEAT_PUMP_READINGS).map((reading) => resolveHeatPumpReading(reading)).map((reading) => ({
      ...reading,
      value: model[reading.valueKey],
      ariaLabel: getHeatPumpReadingAria(reading, model),
      tooltip: {
        ...reading.tooltip,
        modifier: reading.tooltip.modifierKey ? model[reading.tooltip.modifierKey] : reading.tooltip.modifier,
      },
    }));
    const hotspots = [
      { bind: "compressor-freq", ariaLabel: model.compressorFreqAria, x: 300, y: 148, width: 52, height: 26, rx: 12, tooltip: { modifier: "component", icon: "fan", x: 366, y: 130, width: 166, kicker: t("heatpump.detailCompressor"), detail: model.compressorFreqDemandText, detailBind: "compressor-freq-demand", direction: "left" } },
      { bind: "fourway", ariaLabel: t("heatpump.readingFourWay", { value: model.fourWayPositionText }), x: 252, y: 208, width: 52, height: 52, rx: 16, tooltip: { modifier: "component", icon: "fourway", x: 308, y: 198, width: 196, kicker: t("heatpump.detailFourWay"), detail: model.fourWayPositionText, detailBind: "fourway-detail", direction: "left" } },
      { bind: "eev", ariaLabel: t("heatpump.readingEev", { value: model.eevPositionText }), x: 301, y: 275, width: 50, height: 38, rx: 12, tooltip: { modifier: "component", icon: "eev", x: 340, y: 252, width: 202, kicker: t("heatpump.detailEev"), detail: model.eevPositionText, detailBind: "eev-detail", direction: "left" } },
    ];
    return `
      <div class="${escapeHtml(model.boardClass)}" data-oq-hp-board="${escapeHtml(model.title)}">
        <div class="oq-hp-tech-shell">
          <div class="oq-hp-tech-visual">
            <svg class="oq-hp-tech-svg" viewBox="0 0 620 360" role="img" aria-label="${escapeHtml(t("heatpump.schematicAria", { title: model.title }))}">
              <defs>
              <linearGradient id="${escapeHtml(condWaterHeatGradientId)}" x1="0" y1="1" x2="0" y2="0">
                <stop offset="0%" stop-color="#3b82f6" stop-opacity="0.92"></stop>
                <stop offset="18%" stop-color="#60a5fa" stop-opacity="0.82"></stop>
                <stop offset="50%" stop-color="#8b8fdb" stop-opacity="0.38"></stop>
                <stop offset="82%" stop-color="#f87171" stop-opacity="0.82"></stop>
                <stop offset="100%" stop-color="#ef4444" stop-opacity="0.92"></stop>
              </linearGradient>
              <linearGradient id="${escapeHtml(condWaterCoolGradientId)}" x1="0" y1="1" x2="0" y2="0">
                <stop offset="0%" stop-color="#ef4444" stop-opacity="0.92"></stop>
                <stop offset="18%" stop-color="#f87171" stop-opacity="0.82"></stop>
                <stop offset="50%" stop-color="#8b8fdb" stop-opacity="0.38"></stop>
                <stop offset="82%" stop-color="#60a5fa" stop-opacity="0.82"></stop>
                <stop offset="100%" stop-color="#3b82f6" stop-opacity="0.92"></stop>
              </linearGradient>
              <linearGradient id="${escapeHtml(condRefGradientId)}" x1="0" y1="1" x2="0" y2="0">
                <stop offset="0%" stop-color="#16a34a" stop-opacity="0.12"></stop>
                <stop offset="52%" stop-color="#86efac" stop-opacity="0.08"></stop>
                <stop offset="100%" stop-color="#4ade80" stop-opacity="0.22"></stop>
              </linearGradient>
              </defs>
              <rect class="oq-hp-tech-frame" x="18" y="28" width="584" height="314" rx="22" />

            <text class="oq-hp-tech-title" x="134" y="76" data-oq-bind="left-exchanger-title">${escapeHtml(model.leftExchangerTitle)}</text>
            <text class="oq-hp-tech-title" x="326" y="76">${escapeHtml(t("heatpump.exchangerCompressor"))}</text>
            <text class="oq-hp-tech-title" x="510" y="76" data-oq-bind="right-exchanger-title">${escapeHtml(model.rightExchangerTitle)}</text>

            <g class="oq-hp-tech-condensor">
              <rect class="oq-hp-tech-condensor-shell" x="104" y="118" width="60" height="192" rx="18" />
              <rect class="oq-hp-tech-condensor-water" x="112" y="124" width="20" height="180" rx="10" fill="url(#${escapeHtml(activeCondWaterGradientId)})" data-oq-bind="cond-water" />
              <rect class="oq-hp-tech-condensor-ref-column" x="136" y="124" width="20" height="180" rx="10" fill="url(#${escapeHtml(condRefGradientId)})" />
              <path class="oq-hp-tech-condensor-divider" d="M134 128 V300" />
            </g>

            <g class="oq-hp-tech-compressor">
              <rect class="oq-hp-tech-compressor-body" x="306" y="118" width="40" height="70" rx="17" />
              <rect class="oq-hp-tech-compressor-port" x="296" y="140" width="10" height="20" rx="5" />
              <rect class="oq-hp-tech-compressor-port" x="346" y="140" width="10" height="20" rx="5" />
              <path class="oq-hp-tech-compressor-lines" d="M316 134 H336 M316 148 H336 M316 162 H336" />
              <text class="oq-hp-tech-compressor-freq" x="326" y="166" data-oq-bind="compressor-freq">${escapeHtml(model.compressorFreqText)}</text>
            </g>

            <g class="oq-hp-tech-4way">
              <rect class="oq-hp-tech-4way-body" x="264" y="220" width="28" height="28" rx="9" />
              <rect class="oq-hp-tech-4way-actuator" x="259" y="229" width="5" height="10" rx="2.5" />
              <circle class="oq-hp-tech-4way-port oq-hp-tech-4way-port--${model.leftValveTone}" cx="266" cy="234" r="3.2" />
              <circle class="oq-hp-tech-4way-port oq-hp-tech-4way-port--hotgas" cx="278" cy="220" r="3.2" />
              <circle class="oq-hp-tech-4way-port oq-hp-tech-4way-port--${model.rightValveTone}" cx="290" cy="234" r="3.2" />
              <circle class="oq-hp-tech-4way-port oq-hp-tech-4way-port--suction" cx="278" cy="248" r="3.2" />
              <path class="oq-hp-tech-4way-route oq-hp-tech-4way-route--heat oq-hp-tech-4way-route--hotgas" d="${escapeHtml(model.hotgasValveHeat)}" />
              <path class="oq-hp-tech-4way-route oq-hp-tech-4way-route--heat oq-hp-tech-4way-route--suction" d="${escapeHtml(model.suctionValveHeat)}" />
              <path class="oq-hp-tech-4way-route oq-hp-tech-4way-route--cool oq-hp-tech-4way-route--hotgas" d="${escapeHtml(model.hotgasValveCool)}" />
              <path class="oq-hp-tech-4way-route oq-hp-tech-4way-route--cool oq-hp-tech-4way-route--suction" d="${escapeHtml(model.suctionValveCool)}" />
            </g>

            <g class="oq-hp-tech-valve">
              <rect class="oq-hp-tech-eev-mask" x="311" y="283" width="30" height="22" rx="4" />
              <polygon class="oq-hp-tech-eev-shape" points="315,284 326,294 315,304" />
              <polygon class="oq-hp-tech-eev-shape" points="337,284 326,294 337,304" />
            </g>

            <g class="oq-hp-tech-evaporator">
              <rect class="oq-hp-tech-evaporator-shell" x="480" y="118" width="60" height="192" rx="18" />
              <path class="oq-hp-tech-evaporator-lines" d="M492 130 H526 M492 142 H526 M492 154 H526 M492 166 H526 M492 178 H526 M492 190 H526 M492 202 H526 M492 214 H526 M492 226 H526 M492 238 H526 M492 250 H526 M492 262 H526 M492 274 H526 M492 286 H526 M492 298 H526" />
            </g>

            <g class="oq-hp-tech-fan">
              <circle class="oq-hp-tech-fan-ring" cx="550" cy="214" r="34" />
              <circle class="oq-hp-tech-fan-core" cx="550" cy="214" r="8" />
              <g class="oq-hp-tech-fan-blades">
                <path d="M550 180 C561 192 562 203 550 214 C538 203 539 192 550 180 Z" />
                <path d="M584 214 C572 225 561 226 550 214 C561 202 572 203 584 214 Z" />
                <path d="M550 248 C539 236 538 225 550 214 C562 225 561 236 550 248 Z" />
                <path d="M516 214 C528 203 539 202 550 214 C539 226 528 225 516 214 Z" />
              </g>
            </g>

            ${Object.entries(model.pipes).map(([id, pipe]) => renderTechPipeLayer(id.replace(/[A-Z]/g, (match) => `-${match.toLowerCase()}`), pipe.tone, pipe.d, pipe.animated, pipe.flowVariant)).join("")}

            <g class="oq-hp-tech-pump oq-hp-tech-pump--${model.returnLineTone}">
              <circle class="oq-hp-tech-pump-ring" cx="88" cy="294" r="16" />
              <circle class="oq-hp-tech-pump-core" cx="88" cy="294" r="3.5" />
              <path class="oq-hp-tech-pump-blade" d="M81 287 L96 294 L81 301 Z" />
            </g>

            ${readings.map(renderTechReadingWithTooltip).join("")}
            ${renderTechTooltipTriggerGroup({
              bind: "bottom-heater",
              className: "oq-hp-tech-bottom-heater",
              active: model.bottomPlateActive,
              ariaLabel: t("heatpump.bottomHeaterActive"),
              content: `
                <path class="oq-hp-tech-bottom-heater-glow" d="M475 320 L485 314 L495 320 L505 314 L515 320 L525 314 L535 320 L545 314" />
                <path class="oq-hp-tech-bottom-heater-core" d="M475 320 L485 314 L495 320 L505 314 L515 320 L525 314 L535 320 L545 314" />
              `,
              tooltip: { modifier: "warm", x: 372, y: 269, width: 210, kicker: t("heatpump.heatingKicker"), detail: t("heatpump.bottomHeaterDetail") },
            })}
            ${renderTechTooltipTriggerGroup({
              bind: "crankcase-heater",
              className: "oq-hp-tech-crankcase-heater",
              active: model.crankcaseActive,
              ariaLabel: t("heatpump.crankcaseActive"),
              content: `
                <path class="oq-hp-tech-crankcase-heater-glow" d="M302 194 L310 189 L318 194 L326 189 L334 194 L342 189 L350 194" />
                <path class="oq-hp-tech-crankcase-heater-core" d="M302 194 L310 189 L318 194 L326 189 L334 194 L342 189 L350 194" />
              `,
              tooltip: { modifier: "warm", x: 224, y: 142, width: 172, kicker: t("heatpump.heatingKicker"), detail: t("heatpump.crankcaseDetail") },
            })}
            ${renderTechTooltipTriggerGroup({
              bind: "defrost-badge",
              className: "oq-hp-tech-defrost-badge",
              active: model.defrostActive,
              activeClass: "",
              ariaLabel: model.defrostActive ? t("heatpump.defrostOn") : t("heatpump.defrostOff"),
              attrs: 'transform="translate(532 288)"',
              content: `
                <circle class="oq-hp-tech-defrost-hit" cx="0" cy="0" r="12" />
                <g class="oq-hp-tech-defrost-icon">
                  <path class="oq-hp-tech-defrost-glyph" d="M16.46 12V10.56L18.46 9.43L20.79 10.05L21.31 8.12L19.54 7.65L20 5.88L18.07 5.36L17.45 7.69L15.45 8.82L13 7.38V5.12L14.71 3.41L13.29 2L12 3.29L10.71 2L9.29 3.41L11 5.12V7.38L8.5 8.82L6.5 7.69L5.92 5.36L4 5.88L4.47 7.65L2.7 8.12L3.22 10.05L5.55 9.43L7.55 10.56V12H2V13H22V12H16.46M9.5 12V10.56L12 9.11L14.5 10.56V12H9.5" />
                  <g class="oq-hp-tech-defrost-drips">
                    <path class="oq-hp-tech-defrost-drip oq-hp-tech-defrost-drip--left" d="M8 17.85C8 19.04 7.11 20 6 20S4 19.04 4 17.85C4 16.42 6 14 6 14S8 16.42 8 17.85Z" />
                    <path class="oq-hp-tech-defrost-drip oq-hp-tech-defrost-drip--right" d="M20 17.85C20 19.04 19.11 20 18 20S16 19.04 16 17.85C16 16.42 18 14 18 14S20 16.42 20 17.85Z" />
                    <path class="oq-hp-tech-defrost-drip oq-hp-tech-defrost-drip--center" d="M14 20.85C14 22.04 13.11 23 12 23S10 22.04 10 20.85C10 19.42 12 17 12 17S14 19.42 14 20.85Z" />
                  </g>
                  <g class="oq-hp-tech-defrost-mists">
                    <g transform="translate(6 20.45)">
                      <g class="oq-hp-tech-defrost-mist oq-hp-tech-defrost-mist--left">
                        <circle cx="0" cy="0" r="0.92" />
                        <circle cx="-1.18" cy="0.34" r="0.58" />
                        <circle cx="1.16" cy="0.38" r="0.54" />
                      </g>
                    </g>
                    <g transform="translate(12 23.4)">
                      <g class="oq-hp-tech-defrost-mist oq-hp-tech-defrost-mist--center">
                        <circle cx="0" cy="0" r="1.08" />
                        <circle cx="-1.42" cy="0.42" r="0.66" />
                        <circle cx="1.38" cy="0.46" r="0.62" />
                      </g>
                    </g>
                    <g transform="translate(18 20.45)">
                      <g class="oq-hp-tech-defrost-mist oq-hp-tech-defrost-mist--right">
                        <circle cx="0" cy="0" r="0.92" />
                        <circle cx="-1.16" cy="0.38" r="0.54" />
                        <circle cx="1.18" cy="0.34" r="0.58" />
                      </g>
                    </g>
                  </g>
                </g>
              `,
              tooltip: { modifier: "return", icon: "defrost", x: 398, y: 266, width: 118, kicker: t("heatpump.defrostKicker"), detail: t("heatpump.defrostDetail"), direction: "left" },
            })}

            ${hotspots.map(renderTechHotspotWithTooltip).join("")}

            </svg>
          </div>
          <div class="oq-hp-tech-footer">
            ${footerItems.map(renderHeatPumpFooterItem).join("")}
          </div>
        </div>
      </div>
    `;
  }

  // A heat pump is marked when it reports failure codes or when installation monitoring sees a fault for it.
  export function isHeatPumpAlertActive(title, schematicModel) {
    if (schematicModel?.warningActive) return true;
    const snapshot = state.incidentMonitoringError ? null : state.incidentMonitoringSnapshot;
    const subject = title === "HP2" ? "hp2" : "hp1";
    const heatPump = snapshot?.valid && Array.isArray(snapshot.heatPumps)
      ? snapshot.heatPumps.find((item) => item.subject === subject)
      : null;
    return Boolean(heatPump) && getHeatPumpStatusPresentation(heatPump).tone === "fault";
  }

  export function renderHeatPumpPanel(title, keys, accent, emphasis = "normal", layoutAction = null) {
    if (!hasEntity(keys.power)) {
      return "";
    }
    const runtime = getHeatPumpRuntimeModel(title, keys, accent);
    const { mode, defrostActive, running, thermalKey } = runtime;
    const schematicModel = runtime.schematic;
    const alertClass = isHeatPumpAlertActive(title, schematicModel) ? " is-alert" : "";

    if (state.hpVisualMode === "schematic") {
      return `
        <section class="oq-overview-hp oq-overview-hp--${escapeHtml(accent)} oq-overview-hp--${escapeHtml(emphasis)}${alertClass}" data-oq-hp-panel="${escapeHtml(title)}" data-oq-matrix-target="${escapeHtml(title === "HP2" ? "hp2" : "hp1")}">
          <div class="oq-overview-hp-head">
            <div class="oq-overview-hp-head-title">
              ${renderHeatPumpPanelTitle(title, layoutAction)}
            </div>
            <div class="oq-overview-hp-head-side">
              ${renderHeatPumpPanelStatus(mode, running, schematicModel.warningActive, schematicModel.failureText)}
            </div>
          </div>
          ${renderHeatPumpSchematic(schematicModel)}
        </section>
      `;
    }

    return `
      <section class="oq-overview-hp oq-overview-hp--${escapeHtml(accent)} oq-overview-hp--${escapeHtml(emphasis)}${alertClass}" data-oq-hp-panel="${escapeHtml(title)}" data-oq-matrix-target="${escapeHtml(title === "HP2" ? "hp2" : "hp1")}">
        <div class="oq-overview-hp-head">
          <div>
            <h3>${escapeHtml(title)}</h3>
          </div>
          ${renderHeatPumpPanelStatus(mode, running, schematicModel.warningActive, schematicModel.failureText)}
        </div>
        <div class="oq-overview-hp-stats">
          ${renderOverviewStatCards([
            { key: keys.power, label: t("heatpump.compactPower"), tone: "blue", note: t("heatpump.compactPowerNote"), valueSuffix: schematicModel.estimatedCurrent },
            { key: thermalKey, label: schematicModel.heatLabel, tone: "orange", note: schematicModel.heatDescription },
            { label: schematicModel.efficiencyLabel, value: schematicModel.efficiencyText, tone: "green", note: defrostActive ? "" : t("heatpump.compactEfficiencyNote") },
          ])}
        </div>
        <div class="oq-overview-hp-meta">
          <div class="oq-overview-hp-meta-chip">
            <span>${escapeHtml(t("heatpump.footerMode"))}</span>
            <strong>${escapeHtml(mode)}</strong>
          </div>
          <div class="oq-overview-hp-meta-chip">
            <span>${escapeHtml(t("heatpump.compactFreq"))}</span>
            <strong>${escapeHtml(getEntityStateText(keys.freq))}</strong>
            <small>${escapeHtml(schematicModel.compressorFreqDemandText)}</small>
          </div>
          <div class="oq-overview-hp-meta-chip">
            <span>${escapeHtml(t("heatpump.defrostKicker"))}</span>
            <strong>${defrostActive ? escapeHtml(t("heatpump.activeOn")) : escapeHtml(t("heatpump.activeOff"))}</strong>
          </div>
        </div>
        <div class="oq-overview-temps-list">
          ${renderTempRow(t("heatpump.waterIn"), keys.waterIn)}
          ${renderTempRow(t("heatpump.waterOut"), keys.waterOut)}
        </div>
      </section>
    `;
  }

  export function shouldRenderBoilerPanel() {
    const sourcePresent = hasEntity("auxHeatSourcePresent")
      ? isEntityActive("auxHeatSourcePresent")
      : isEntityActive("boilerCvAssistEnabled");
    return sourcePresent && hasEntity("boilerHeatPower");
  }

  export function getBoilerReturnTemperatureKey() {
    const installationTopology = typeof getInstallationTopology === "function" ? getInstallationTopology() : "";
    if (installationTopology !== "single" && hasEntity("hp2WaterOut")) {
      return "hp2WaterOut";
    }
    return "hp1WaterOut";
  }

  export function getBoilerFlowKey() {
    if (hasEntity("flowSelected")) {
      return "flowSelected";
    }
    const installationTopology = typeof getInstallationTopology === "function" ? getInstallationTopology() : "";
    if (installationTopology !== "single" && hasEntity("hp2Flow")) {
      return "hp2Flow";
    }
    return "hp1Flow";
  }

  export function getBoilerStatusModel({
    opentherm,
    linkAvailable,
    fault,
    dhwActive,
    flameOn,
    chActive,
    commandActive,
    commandValid,
    requestedPower,
    blockReason,
  }) {
    if (opentherm && fault) {
      return { code: "fault", text: t("heatpump.boilerFaultText"), copy: t("heatpump.boilerFaultCopy"), tone: "danger" };
    }
    if (opentherm && !linkAvailable) {
      return { code: "offline", text: t("heatpump.boilerOfflineText"), copy: t("heatpump.boilerOfflineCopy"), tone: "offline" };
    }
    if (opentherm && dhwActive) {
      return { code: "dhw", text: t("heatpump.boilerDhwText"), copy: t("heatpump.boilerDhwCopy"), tone: "dhw" };
    }
    if (opentherm && flameOn) {
      return { code: "heating", text: t("heatpump.boilerHeatingText"), copy: t("heatpump.boilerHeatingFlameCopy"), tone: "active" };
    }
    if (chActive) {
      return { code: "heating", text: t("heatpump.boilerHeatingChText"), copy: opentherm ? t("heatpump.boilerHeatingOtCopy") : t("heatpump.boilerHeatingR1Copy"), tone: "active" };
    }
    if (commandActive) {
      return { code: "starting", text: t("heatpump.boilerStartingText"), copy: opentherm ? t("heatpump.boilerStartingOtCopy") : t("heatpump.boilerStartingR1Copy"), tone: "waiting" };
    }

    const normalizedBlockReason = String(blockReason || "").trim().toLowerCase();
    // Reasons that mean "the boiler is simply not needed right now" rather than
    // "the boiler is held back". A satisfied requested target and a relay that
    // is held off inside the target band belong to the first group: the command
    // still asks for heat, the relay is not energised.
    const idleBlockReasons = new Set([
      "no boiler heat request",
      "boiler/cv assist disabled",
      "requested boiler target temperature satisfied",
      "boiler target control holding off inside target band",
    ]);
    const hasBlockedRequest = Number.isFinite(requestedPower) && requestedPower > 0 && (
      !commandValid || (normalizedBlockReason && !idleBlockReasons.has(normalizedBlockReason))
    );
    if (hasBlockedRequest) {
      return { code: "blocked", text: t("heatpump.boilerBlockedText"), copy: t("heatpump.boilerBlockedCopy"), tone: "waiting" };
    }
    return { code: "idle", text: t("heatpump.boilerIdleText"), copy: t("heatpump.boilerIdleCopy"), tone: "neutral" };
  }

  export function getBoilerPanelModel() {
    const opentherm = String(getEntityValue("boilerConnection") || "R1") === "OpenTherm";
    const linkAvailable = !opentherm || isEntityActive("otbLinkAvailable");
    const heatValue = getEntityNumericValue("boilerHeatPower");
    const flowValue = getEntityNumericValue(getBoilerFlowKey());
    const chActive = opentherm
      ? linkAvailable && isEntityActive("otbChActive")
      : (hasEntity("boilerActive")
        ? isEntityActive("boilerActive")
        : (!Number.isNaN(heatValue) && heatValue > 20));
    const flameOn = opentherm && linkAvailable && isEntityActive("otbFlameOn");
    const dhwActive = opentherm && linkAvailable && isEntityActive("otbDhwActive");
    const fault = opentherm && linkAvailable && [
      "otbFaultIndication",
      "otbFlameFault",
      "otbAirPressureFault",
      "otbWaterOverTemp",
      "otbLowWaterPressure",
    ].some((key) => isEntityActive(key));
    const diagnostic = opentherm && linkAvailable && isEntityActive("otbDiagnosticIndication");
    const commandActive = hasEntity("boilerCommandActive") && isEntityActive("boilerCommandActive");
    const commandValid = !hasEntity("boilerCommandValid") || isEntityActive("boilerCommandValid");
    const requestedPower = getEntityNumericValue("boilerCommandRequestedPower");
    const blockReason = getEntityStateText("boilerBlockReason", "");
    const status = getBoilerStatusModel({
      opentherm,
      linkAvailable,
      fault,
      dhwActive,
      flameOn,
      chActive,
      commandActive,
      commandValid,
      requestedPower,
      blockReason,
    });
    const flowActive = !Number.isNaN(flowValue) && flowValue > 0;
    const heatText = formatOverviewReading(formatNumericState(heatValue, 0, "W"));
    const flowText = formatNumericState(flowValue, 0, "L/h");
    const getFreshOtbValue = (key) => linkAvailable ? getEntityNumericValue(key) : Number.NaN;
    const returnTempText = formatNumericState(
      opentherm ? getFreshOtbValue("otbReturnWaterTemp") : getEntityNumericValue(getBoilerReturnTemperatureKey()),
      1,
      "°C",
    );
    const supplyTempText = formatNumericState(
      opentherm ? getFreshOtbValue("otbBoilerWaterTemp") : getEntityNumericValue("supplyTemp"),
      1,
      "°C",
    );
    const pressureText = formatNumericState(getFreshOtbValue("otbChPressure"), 1, "bar");
    const targetText = formatNumericState(
      getFreshOtbValue("boilerCommandTargetTemperature"),
      1,
      "°C",
    );
    const modulationText = formatNumericState(getFreshOtbValue("otbRelativeModulation"), 0, "%");
    const dhwTempText = formatNumericState(getFreshOtbValue("otbDhwTemp"), 1, "°C");
    const diagnosticCopy = diagnostic && !fault ? t("heatpump.boilerDiagnostic") : "";
    const boardClass = [
      "oq-boiler-card",
      chActive ? "is-running" : "is-idle",
      flameOn ? "has-flame" : "",
      `is-${status.code}`,
    ].filter(Boolean).join(" ");

    return {
      active: chActive,
      chActive,
      flameOn,
      dhwActive,
      fault,
      diagnostic,
      opentherm,
      linkAvailable,
      commandActive,
      commandValid,
      blockReason,
      flowActive,
      heatText,
      flowText,
      returnTempText,
      supplyTempText,
      pressureText,
      targetText,
      modulationText,
      dhwTempText,
      returnTempLabel: opentherm ? t("heatpump.boilerReturnOt") : t("heatpump.boilerReturnR1"),
      supplyTempLabel: opentherm ? t("heatpump.boilerSupplyOt") : t("heatpump.boilerSupplyR1"),
      transportText: opentherm ? t("heatpump.boilerTransportOt") : t("heatpump.boilerTransportR1"),
      statusText: status.text,
      statusCopy: status.copy,
      statusCode: status.code,
      statusTone: status.tone,
      statusDetail: diagnosticCopy || (status.code === "blocked" ? translateFirmwareText(blockReason) : ""),
      boardClass,
      flowPathClass: flowActive ? "is-flowing" : "is-static",
    };
  }

  export function getBoilerPanelRenderSignature(model = getBoilerPanelModel()) {
    return getRenderSignature({
      version: "boiler-visual-mode-v1",
      visualMode: state.hpVisualMode,
      transport: model.opentherm ? "opentherm" : "r1",
      dhwActive: model.dhwActive,
    });
  }

  export function patchBoilerPanelRuntime(panel, model = getBoilerPanelModel()) {
    const card = panel.querySelector(".oq-boiler-card");
    if (card) {
      card.className = [
        "oq-boiler-card",
        model.active ? "is-running" : "is-idle",
        model.flameOn ? "has-flame" : "",
        `is-${model.statusCode}`,
        model.flowActive ? "is-flowing" : "is-static",
      ].filter(Boolean).join(" ");
    }
    const chip = panel.querySelector(".oq-overview-chip");
    if (chip) {
      chip.className = `oq-overview-chip oq-overview-chip--${model.statusTone}`;
      if (chip.textContent !== model.statusText) {
        chip.textContent = model.statusText;
      }
    }
    const supportBox = panel.querySelector(".oq-boiler-summary-box--support");
    if (supportBox) {
      supportBox.classList.toggle("is-active", model.active);
      supportBox.classList.toggle("is-idle", !model.active);
      supportBox.dataset.status = model.statusCode;
    }
    const supportValue = panel.querySelector(".oq-boiler-summary-box--support strong");
    if (supportValue && supportValue.textContent !== model.statusCopy) {
      supportValue.textContent = model.statusCopy;
    }
    const heatValue = panel.querySelector("[data-oq-boiler-heat-value]");
    if (heatValue && heatValue.textContent !== model.heatText) {
      heatValue.textContent = model.heatText;
    }
    panel.querySelectorAll("[data-oq-boiler-flow-value]").forEach((flowValue) => {
      if (flowValue.textContent !== model.flowText) {
        flowValue.textContent = model.flowText;
      }
    });
    const statusValue = panel.querySelector("[data-oq-boiler-status-value]");
    if (statusValue && statusValue.textContent !== model.statusCopy) {
      statusValue.textContent = model.statusCopy;
    }
    const returnTemp = panel.querySelector('[data-oq-bind="boiler-return-value"]');
    if (returnTemp && returnTemp.textContent !== model.returnTempText) {
      returnTemp.textContent = model.returnTempText;
    }
    const returnReading = panel.querySelector('[data-oq-bind="boiler-return-reading"]');
    if (returnReading) {
      returnReading.setAttribute("aria-label", t("heatpump.ariaValue", { label: model.returnTempLabel, value: model.returnTempText }));
    }
    const supplyTemp = panel.querySelector('[data-oq-bind="boiler-supply-value"]');
    if (supplyTemp && supplyTemp.textContent !== model.supplyTempText) {
      supplyTemp.textContent = model.supplyTempText;
    }
    const supplyReading = panel.querySelector('[data-oq-bind="boiler-supply-reading"]');
    if (supplyReading) {
      supplyReading.setAttribute("aria-label", t("heatpump.ariaValue", { label: model.supplyTempLabel, value: model.supplyTempText }));
    }
    const schematic = panel.querySelector(".oq-boiler-mini-svg");
    if (schematic) {
      schematic.setAttribute("aria-label", t("heatpump.boilerSchematicAria", { status: model.statusCopy }));
    }
    const statusDetail = panel.querySelector("[data-oq-boiler-status-detail]");
    if (statusDetail) {
      statusDetail.hidden = !model.statusDetail;
      if (statusDetail.textContent !== model.statusDetail) {
        statusDetail.textContent = model.statusDetail;
      }
    }
    const telemetryValues = {
      pressure: model.pressureText,
      target: model.targetText,
      modulation: model.modulationText,
      dhw: model.dhwTempText,
    };
    Object.entries(telemetryValues).forEach(([key, value]) => {
      const element = panel.querySelector(`[data-oq-boiler-${key}-value]`);
      if (element && element.textContent !== value) {
        element.textContent = value;
      }
    });
  }

  export function renderBoilerCompactPanel(model) {
    return `
      <section class="oq-overview-hp oq-overview-boiler oq-overview-boiler--compact" data-oq-boiler-panel data-oq-matrix-target="boiler" data-render-signature="${escapeHtml(getBoilerPanelRenderSignature(model))}">
        <div class="oq-overview-hp-head">
          <div>
            <span class="oq-boiler-eyebrow">${escapeHtml(t("heatpump.boilerEyebrow", { transport: model.transportText }))}</span>
            <h3>${escapeHtml(t("heatpump.boilerTitle"))}</h3>
          </div>
          <span class="oq-overview-chip oq-overview-chip--${model.statusTone}">${escapeHtml(model.statusText)}</span>
        </div>
        <div class="oq-overview-hp-stats">
          ${renderStatCard({ label: t("heatpump.boilerHeatOutput"), value: model.heatText, tone: "orange", note: t("heatpump.boilerHeatNote"), valueData: { "oq-boiler-heat-value": "" } })}
          ${renderStatCard({ label: model.returnTempLabel, value: model.returnTempText, tone: "blue", note: t("heatpump.boilerReturnNote"), valueData: { "oq-bind": "boiler-return-value" } })}
          ${renderStatCard({ label: model.supplyTempLabel, value: model.supplyTempText, tone: "sky", note: model.opentherm ? t("heatpump.boilerSupplyMeasured") : t("heatpump.boilerSupplySystem"), valueData: { "oq-bind": "boiler-supply-value" } })}
        </div>
        ${model.opentherm ? renderBoilerTelemetry(model) : ""}
        <p class="oq-boiler-status-detail" data-oq-boiler-status-detail${model.statusDetail ? "" : " hidden"}>${escapeHtml(model.statusDetail)}</p>
      </section>
    `;
  }

  export function renderBoilerTelemetry(model) {
    return `
      <div class="oq-boiler-telemetry" aria-label="${escapeHtml(t("heatpump.boilerTelemetryLabel"))}">
        <div class="oq-boiler-telemetry-item">
          <span>${escapeHtml(t("heatpump.boilerPressure"))}</span>
          <strong data-oq-boiler-pressure-value>${escapeHtml(model.pressureText)}</strong>
        </div>
        <div class="oq-boiler-telemetry-item">
          <span>${escapeHtml(t("heatpump.boilerTarget"))}</span>
          <strong data-oq-boiler-target-value>${escapeHtml(model.targetText)}</strong>
        </div>
        <div class="oq-boiler-telemetry-item">
          <span>${escapeHtml(t("heatpump.boilerModulation"))}</span>
          <strong data-oq-boiler-modulation-value>${escapeHtml(model.modulationText)}</strong>
        </div>
        ${model.dhwActive ? `
          <div class="oq-boiler-telemetry-item oq-boiler-telemetry-item--dhw">
            <span>${escapeHtml(t("heatpump.boilerDhw"))}</span>
            <strong data-oq-boiler-dhw-value>${escapeHtml(model.dhwTempText)}</strong>
          </div>
        ` : ""}
      </div>
    `;
  }

  export function renderBoilerPanel() {
    if (!shouldRenderBoilerPanel()) {
      return "";
    }

    const model = getBoilerPanelModel();
    if (state.hpVisualMode !== "schematic") {
      return renderBoilerCompactPanel(model);
    }

    return `
      <section class="oq-overview-hp oq-overview-boiler" data-oq-boiler-panel data-oq-matrix-target="boiler" data-render-signature="${escapeHtml(getBoilerPanelRenderSignature(model))}">
        <div class="${escapeHtml([model.boardClass, model.flowPathClass].filter(Boolean).join(" "))}">
          <div class="oq-boiler-card-main">
            <div class="oq-boiler-card-head">
              <div>
                <span class="oq-boiler-eyebrow">${escapeHtml(t("heatpump.boilerEyebrow", { transport: model.transportText }))}</span>
                <h3>${escapeHtml(t("heatpump.boilerTitle"))}</h3>
              </div>
              <span class="oq-overview-chip oq-overview-chip--${model.statusTone}">${escapeHtml(model.statusText)}</span>
            </div>
            <p class="oq-boiler-copy">${escapeHtml(model.opentherm ? t("heatpump.boilerCopyOt") : t("heatpump.boilerCopyR1"))}</p>
            <div class="oq-boiler-mini-schematic">
              <svg class="oq-boiler-mini-svg" viewBox="0 0 420 132" role="img" aria-label="${escapeHtml(t("heatpump.boilerSchematicAria", { status: model.statusCopy }))}">
                <defs>
                  <linearGradient id="oq-boiler-card-body" x1="0" y1="1" x2="0" y2="0">
                    <stop offset="0%" stop-color="#111827"></stop>
                    <stop offset="62%" stop-color="#7f1d1d"></stop>
                    <stop offset="100%" stop-color="#fb923c"></stop>
                  </linearGradient>
                  <linearGradient id="oq-boiler-card-flame" x1="0" y1="1" x2="0" y2="0">
                    <stop offset="0%" stop-color="#f97316"></stop>
                    <stop offset="48%" stop-color="#facc15"></stop>
                    <stop offset="100%" stop-color="#fee2e2"></stop>
                  </linearGradient>
                </defs>
                ${renderTechPipeLayer("boiler-return", "return", "M24 88 H166 C180 88 190 80 196 68", true, "water")}
                ${renderTechPipeLayer("boiler-supply", "supply", "M224 52 C232 40 244 36 258 36 H396", true, "water")}
                <g class="oq-boiler-card-unit">
                  <rect class="oq-boiler-card-unit-shell" x="176" y="26" width="68" height="82" rx="22" />
                  <rect class="oq-boiler-card-unit-core" x="190" y="40" width="40" height="54" rx="14" fill="url(#oq-boiler-card-body)" />
                  <path class="oq-boiler-card-coil" d="M199 54 H221 M199 68 H221 M199 82 H221" />
                  <g class="oq-boiler-card-flame" transform="translate(210 90)" aria-hidden="true">
                    <path class="oq-boiler-card-flame-outer" fill="url(#oq-boiler-card-flame)" d="M0 14 C-12 6 -9 -6 -1 -17 C2 -9 11 -6 9 5 C16 2 18 12 11 17 C7 21 -5 20 0 14 Z" />
                    <path class="oq-boiler-card-flame-inner" d="M0 14 C-5 9 -3 3 2 -4 C2 4 8 6 6 12 C4 16 -2 16 0 14 Z" />
                  </g>
                </g>
                ${renderTechWaterReading({ bind: "boiler-return", x: 22, y: 70, width: 78, value: model.returnTempText, label: model.returnTempLabel, ariaLabel: t("heatpump.ariaValue", { label: model.returnTempLabel, value: model.returnTempText }), align: "start" })}
                ${renderTechTooltip({ bind: "boiler-return", modifier: "return", icon: "temperature", x: 82, y: 70, width: 124, kicker: t("heatpump.detailTemperature"), detail: model.returnTempLabel, direction: "left" })}
                ${renderTechWaterReading({ bind: "boiler-supply", x: 320, y: 16, width: 76, value: model.supplyTempText, label: model.supplyTempLabel, ariaLabel: t("heatpump.ariaValue", { label: model.supplyTempLabel, value: model.supplyTempText }), align: "end" })}
                ${renderTechTooltip({ bind: "boiler-supply", modifier: "supply", icon: "temperature", x: 294, y: 14, width: 124, kicker: t("heatpump.detailTemperature"), detail: model.supplyTempLabel, direction: "right" })}
              </svg>
              <div class="oq-boiler-summary-grid">
                <div class="oq-boiler-summary-box oq-boiler-summary-box--power">
                  <span>${escapeHtml(t("heatpump.boilerPowerDelivered"))}</span>
                  <strong data-oq-boiler-heat-value>${escapeHtml(model.heatText)}</strong>
                </div>
                <div class="oq-boiler-summary-box oq-boiler-summary-box--support ${model.active ? "is-active" : "is-idle"}" data-status="${escapeHtml(model.statusCode)}">
                  <span>${escapeHtml(t("heatpump.boilerSupport"))}</span>
                  <strong data-oq-boiler-status-value>${escapeHtml(model.statusCopy)}</strong>
                  <p class="oq-boiler-status-detail" data-oq-boiler-status-detail${model.statusDetail ? "" : " hidden"}>${escapeHtml(model.statusDetail)}</p>
                </div>
              </div>
              ${model.opentherm ? renderBoilerTelemetry(model) : ""}
            </div>
          </div>
        </div>
      </section>
    `;
  }

  export function getHeatPumpPanels() {
    const installationTopology = typeof getInstallationTopology === "function" ? getInstallationTopology() : "";
    return HP_PANEL_CONFIGS.filter((panel) => {
      if (installationTopology === "single" && panel.title === "HP2") {
        return false;
      }
      return hasEntity(panel.keys.power);
    });
  }

  export function getEffectiveHpLayoutMode(heatPumpPanels) {
    if (!Array.isArray(heatPumpPanels) || heatPumpPanels.length < 2 || state.hpVisualMode !== "schematic") {
      return "equal";
    }
    return state.hpLayoutMode === "focus-hp1" || state.hpLayoutMode === "focus-hp2" ? state.hpLayoutMode : "equal";
  }

  export function getHeatPumpPanelEmphasis(index, heatPumpPanels, layoutMode) {
    if (!Array.isArray(heatPumpPanels) || heatPumpPanels.length < 2) {
      return "normal";
    }
    if (layoutMode === "focus-hp1") {
      return index === 0 ? "focus" : "muted";
    }
    if (layoutMode === "focus-hp2") {
      return index === 1 ? "focus" : "muted";
    }
    return "normal";
  }

  export function getHeatPumpPanelLayoutAction(index, heatPumpPanels, layoutMode) {
    if (!Array.isArray(heatPumpPanels) || heatPumpPanels.length < 2 || state.hpVisualMode !== "schematic") {
      return null;
    }

    const emphasis = getHeatPumpPanelEmphasis(index, heatPumpPanels, layoutMode);
    if (emphasis === "focus") {
      return { layout: "equal", label: t("heatpump.layoutShowBoth") };
    }

    return {
      layout: index === 0 ? "focus-hp1" : "focus-hp2",
      label: t("heatpump.layoutZoom"),
    };
  }

  export function getHeatPumpGridLayoutVariant(heatPumpPanels) {
    if (!Array.isArray(heatPumpPanels) || heatPumpPanels.length !== 1) {
      return getEffectiveHpLayoutMode(heatPumpPanels);
    }
    return shouldRenderBoilerPanel() ? "equal" : "single";
  }

  export function renderMagnifyActionIcon(kind = "plus") {
    const path = kind === "minus"
      ? 'M15.5,14H14.71L14.43,13.73C15.41,12.59 16,11.11 16,9.5A6.5,6.5 0 0,0 9.5,3A6.5,6.5 0 0,0 3,9.5A6.5,6.5 0 0,0 9.5,16C11.11,16 12.59,15.41 13.73,14.43L14,14.71V15.5L19,20.5L20.5,19L15.5,14M9.5,14C7,14 5,12 5,9.5C5,7 7,5 9.5,5C12,5 14,7 14,9.5C14,12 12,14 9.5,14M7,9H12V10H7V9Z'
      : 'M15.5,14L20.5,19L19,20.5L14,15.5V14.71L13.73,14.43C12.59,15.41 11.11,16 9.5,16A6.5,6.5 0 0,1 3,9.5A6.5,6.5 0 0,1 9.5,3A6.5,6.5 0 0,1 16,9.5C16,11.11 15.41,12.59 14.43,13.73L14.71,14H15.5M9.5,14C12,14 14,12 14,9.5C14,7 12,5 9.5,5C7,5 5,7 5,9.5C5,12 7,14 9.5,14M12,10H10V12H9V10H7V9H9V7H10V9H12V10Z';
    return `
      <svg class="oq-overview-hp-card-action-icon" viewBox="0 0 24 24" aria-hidden="true" focusable="false">
        <path d="${path}" fill="currentColor"></path>
      </svg>
    `;
  }

  export function renderHeatPumpControlsInner(heatPumpPanels) {
    if (!Array.isArray(heatPumpPanels) || heatPumpPanels.length === 0) {
      return "";
    }

    return `
      <div class="oq-overview-hp-tools-head">
        <div class="oq-overview-hp-tools-copy">
          <h3>${escapeHtml(t("heatpump.toolsTitle"))}</h3>
          ${renderHeatPumpSummary(heatPumpPanels)}
        </div>
        <div class="oq-overview-hp-tool-switches">
          <button class="oq-overview-hp-tool-chip${state.hpVisualMode === "schematic" ? " is-active" : ""}" type="button" data-oq-action="select-hp-visual" data-hp-visual="schematic">${escapeHtml(t("heatpump.visualSchematic"))}</button>
          <button class="oq-overview-hp-tool-chip${state.hpVisualMode === "compact" ? " is-active" : ""}" type="button" data-oq-action="select-hp-visual" data-hp-visual="compact">${escapeHtml(t("heatpump.visualCompact"))}</button>
        </div>
      </div>
    `;
  }

  export function patchHeatPumpControls(hpTools, heatPumpPanels) {
    if (!hpTools) {
      return false;
    }

    const copy = hpTools.querySelector(".oq-overview-hp-tools-copy");
    const schematicButton = hpTools.querySelector('[data-hp-visual="schematic"]');
    const compactButton = hpTools.querySelector('[data-hp-visual="compact"]');

    if (!copy || !schematicButton || !compactButton) {
      setInnerHtmlIfChanged(hpTools, renderHeatPumpControlsInner(heatPumpPanels));
      return true;
    }

    setInnerHtmlIfChanged(copy, `
      <h3>${escapeHtml(t("heatpump.toolsTitle"))}</h3>
      ${renderHeatPumpSummary(heatPumpPanels)}
    `);
    schematicButton.classList.toggle("is-active", state.hpVisualMode === "schematic");
    compactButton.classList.toggle("is-active", state.hpVisualMode === "compact");
    return true;
  }

  export function renderOverviewView() {
    const strategyLabel = getOverviewStrategyLabel();
    const heatPumpPanels = getHeatPumpPanels();
    const hpLayoutMode = getEffectiveHpLayoutMode(heatPumpPanels);
    const hpGridLayout = getHeatPumpGridLayoutVariant(heatPumpPanels);
    const heatPumpControls = renderHeatPumpControlsInner(heatPumpPanels);

    return `
      <section class="oq-helper-panel oq-helper-panel--flush">
        <div class="oq-overview-board oq-overview-board--${escapeHtml(state.overviewTheme)}">
          ${renderOverviewInstallationMonitoringNotice()}
          ${renderOverviewSummaryShell(strategyLabel)}
          <div class="oq-overview-main">
            ${renderOverviewNarrativePanel(getOverviewStrategySectionModel())}
          </div>
          ${heatPumpControls ? `<div class="oq-overview-hp-tools">${heatPumpControls}</div>` : ""}
          <div class="oq-overview-hp-grid oq-overview-hp-grid--${escapeHtml(hpGridLayout)}" data-oq-matrix-target="hardware-section">
            ${heatPumpPanels.map((panel, index) => renderHeatPumpPanel(panel.title, panel.keys, panel.accent, getHeatPumpPanelEmphasis(index, heatPumpPanels, hpLayoutMode), getHeatPumpPanelLayoutAction(index, heatPumpPanels, hpLayoutMode))).join("")}
            ${renderBoilerPanel()}
          </div>
        </div>
      </section>
    `;
  }

  export function setTextContent(root, selector, value) {
    if (!root) {
      return;
    }
    const node = root.querySelector(selector);
    if (node && node.textContent !== value) {
      node.textContent = value;
    }
  }

  export function syncAttribute(node, name, value) {
    if (node && node.getAttribute(name) !== value) {
      node.setAttribute(name, value);
    }
  }

  export function syncBoundText(root, bindings) {
    bindings.forEach(([bind, value]) => {
      setTextContent(root, `[data-oq-bind="${bind}"]`, value);
    });
  }

  export function syncBoundAria(root, bindings) {
    bindings.forEach(([bind, label]) => {
      syncAttribute(root.querySelector(`[data-oq-bind="${bind}"]`), "aria-label", label);
    });
  }

  export function syncBoundToggle(root, bind, active, tooltipBind = "") {
    const node = root.querySelector(`[data-oq-bind="${bind}"]`);
    if (!node) {
      return;
    }
    node.classList.toggle("is-active", active);
    syncAttribute(node, "tabindex", active ? "0" : "-1");
    if (!active && tooltipBind) {
      hideTechTooltip(root.querySelector(`[data-oq-bind="${tooltipBind}"]`));
    }
  }

  export function syncBoundFill(root, bind, value) {
    syncAttribute(root.querySelector(`[data-oq-bind="${bind}"]`), "fill", value);
  }

  export function setVariantClass(node, prefix, value, variants) {
    if (!node) {
      return;
    }
    const target = `${prefix}${value}`;
    const current = variants
      .map((variant) => `${prefix}${variant}`)
      .find((variantClass) => node.classList.contains(variantClass));

    if (current === target) {
      return;
    }

    variants.forEach((variant) => node.classList.remove(`${prefix}${variant}`));
    node.classList.add(target);
  }

  export function updatePipeGroup(root, id, tone, d) {
    const group = root.querySelector(`[data-oq-pipe="${id}"]`);
    if (!group) {
      return;
    }
    setVariantClass(group, "oq-hp-tech-pipe--", tone, ["supply", "return", "hotgas", "liquid", "expansion", "suction"]);
    group.querySelectorAll("path").forEach((path) => {
      if (path.getAttribute("d") !== d) {
        path.setAttribute("d", d);
      }
    });
  }

  export function hideTechTooltip(tooltip) {
    if (!tooltip) {
      return;
    }
    tooltip.classList.remove("is-active");
    tooltip.setAttribute("aria-hidden", "true");
  }

  export function showTechTooltip(board, layer, tooltip) {
    if (!board || !layer || !tooltip) {
      return;
    }

    board.querySelectorAll(".oq-hp-tech-tooltip.is-active").forEach((node) => {
      if (node !== tooltip) {
        hideTechTooltip(node);
      }
    });
    layer.appendChild(tooltip);
    tooltip.classList.add("is-active");
    tooltip.setAttribute("aria-hidden", "false");
    fitTechTooltip(tooltip);
  }

  export function wireTechTooltipTrigger(board, layer, trigger, tooltip) {
    if (!board || !layer || !trigger || !tooltip || trigger.dataset.oqTooltipWired === "true") {
      return;
    }

    trigger.dataset.oqTooltipWired = "true";
    const hideIfIdle = () => {
      if (trigger.matches(":hover") || document.activeElement === trigger) {
        return;
      }
      hideTechTooltip(tooltip);
    };

    trigger.addEventListener("mouseenter", () => showTechTooltip(board, layer, tooltip));
    trigger.addEventListener("mouseleave", hideIfIdle);
    trigger.addEventListener("focus", () => showTechTooltip(board, layer, tooltip));
    trigger.addEventListener("blur", hideIfIdle);
  }

  export function ensureTechTooltipLayering(board) {
    if (!board) {
      return;
    }

    const svg = board.querySelector(".oq-hp-tech-svg");
    if (!svg) {
      return;
    }

    let layer = svg.querySelector(".oq-hp-tech-tooltip-layer");
    if (!layer) {
      layer = document.createElementNS("http://www.w3.org/2000/svg", "g");
      layer.setAttribute("class", "oq-hp-tech-tooltip-layer");
      svg.appendChild(layer);
    }

    Array.from(svg.querySelectorAll(".oq-hp-tech-tooltip")).forEach((tooltip) => {
      layer.appendChild(tooltip);
    });

    board.querySelectorAll("[data-oq-tooltip-target]").forEach((trigger) => {
      const target = trigger.getAttribute("data-oq-tooltip-target");
      if (!target) {
        return;
      }
      const tooltip = board.querySelector(`[data-oq-bind="${target}-tooltip"]`);
      wireTechTooltipTrigger(board, layer, trigger, tooltip);
    });
  }

  export function syncTechTooltipLayers(root = state.root) {
    if (!root) {
      return;
    }

    root.querySelectorAll("[data-oq-hp-board]").forEach((board) => {
      ensureTechTooltipLayering(board);
    });
  }

  export function patchHeatPumpPanel(panel, title, keys, accent, layoutAction = null, runtime = null) {
    if (!panel) {
      return;
    }

    const resolvedRuntime = runtime || getHeatPumpRuntimeModel(title, keys, accent);
    const { mode, running } = resolvedRuntime;
    const model = resolvedRuntime.schematic;
    panel.classList?.toggle("is-alert", isHeatPumpAlertActive(title, model));
    const headTitle = panel.querySelector(".oq-overview-hp-head-title");
    if (headTitle) {
      setInnerHtmlIfChanged(headTitle, renderHeatPumpPanelTitle(title, layoutAction));
    }
    const headSide = panel.querySelector(".oq-overview-hp-head-side");
    if (headSide) {
      let headStatus = headSide.querySelector(".oq-overview-hp-status");
      if (!headStatus) {
        setInnerHtmlIfChanged(headSide, renderHeatPumpPanelStatus(mode, running, model.warningActive, model.failureText));
        headStatus = headSide.querySelector(".oq-overview-hp-status");
      }
      patchHpPanelStatusRow(headStatus, mode, running, model.warningActive, model.failureText);
    }

    const board = panel.querySelector("[data-oq-hp-board]");
    if (!board) {
      return;
    }

    if (board.className !== model.boardClass) {
      board.className = model.boardClass;
    }
    syncBoundText(board, [
      ...HEAT_PUMP_READINGS.map((reading) => [`${reading.bind}-value`, model[reading.valueKey]]),
      ["status", model.statusText],
      ["left-exchanger-title", model.leftExchangerTitle],
      ["right-exchanger-title", model.rightExchangerTitle],
      ["compressor-freq", model.compressorFreqText],
      ["compressor-freq-demand", model.compressorFreqDemandText],
      ["footer-mode", model.mode],
      ["footer-heat", model.heatText],
      ["footer-efficiency-label", model.efficiencyLabel],
      ["footer-efficiency", model.efficiencyText],
      ["fourway-detail", model.fourWayPositionText],
      ["eev-detail", model.eevPositionText],
    ]);
    const footerPower = board.querySelector('[data-oq-bind="footer-power"]');
    if (footerPower) {
      setInnerHtmlIfChanged(footerPower, renderHeatPumpFooterValue(model.powerText, model.estimatedCurrent));
    }
    const footerHeatLabel = board.querySelector('[data-oq-bind="footer-heat-label"]');
    if (footerHeatLabel) {
      syncAttribute(footerHeatLabel, "aria-label", model.heatLabel);
      const nextHeatLabelMarkup = model.heatLabel === t("heatpump.heatCoolLabel") ? t("heatpump.footerHeatCool") : t("heatpump.footerHeatWarm");
      if (footerHeatLabel.innerHTML !== nextHeatLabelMarkup) {
        footerHeatLabel.innerHTML = nextHeatLabelMarkup;
      }
    }
    [["bottom-heater", model.bottomPlateActive], ["crankcase-heater", model.crankcaseActive]].forEach(([bind, active]) => {
      syncBoundToggle(board, bind, active, `${bind}-tooltip`);
    });
    const defrostBadge = board.querySelector('[data-oq-bind="defrost-badge"]');
    if (defrostBadge) {
      syncAttribute(defrostBadge, "tabindex", model.defrostActive ? "0" : "-1");
      syncAttribute(defrostBadge, "aria-label", model.defrostActive ? t("heatpump.defrostOn") : t("heatpump.defrostOff"));
      if (!model.defrostActive) {
        hideTechTooltip(board.querySelector('[data-oq-bind="defrost-badge-tooltip"]'));
      }
    }

    [["supply-tooltip", model.supplyLineTone], ["return-tooltip", model.returnLineTone]].forEach(([bind, tone]) => {
      setVariantClass(board.querySelector(`[data-oq-bind="${bind}"]`), "oq-hp-tech-tooltip--", tone, ["warm", "supply", "return"]);
    });
    syncBoundAria(board, [
      ...HEAT_PUMP_READINGS.map((reading) => [`${reading.bind}-reading`, getHeatPumpReadingAria(reading, model)]),
      ["compressor-freq-trigger", model.compressorFreqAria],
      ["fourway-trigger", t("heatpump.readingFourWay", { value: model.fourWayPositionText })],
      ["eev-trigger", t("heatpump.readingEev", { value: model.eevPositionText })],
    ]);
    setVariantClass(board.querySelector(".oq-hp-tech-pump"), "oq-hp-tech-pump--", model.returnLineTone, ["supply", "return"]);
    const svgIdBase = String(model.title || "hp").toLowerCase().replace(/[^a-z0-9]+/g, "-");
    syncBoundFill(
      board,
      "cond-water",
      `url(#${(model.waterReversed ?? model.reverseCycle) ? `${svgIdBase}-cond-water-cool` : `${svgIdBase}-cond-water-heat`})`,
    );

    Object.entries(model.pipes).forEach(([id, pipe]) => {
      updatePipeGroup(board, id.replace(/[A-Z]/g, (match) => `-${match.toLowerCase()}`), pipe.tone, pipe.d);
    });
    ensureTechTooltipLayering(board);
    syncMotionAnimations(board);
  }

  export function patchOverviewDom() {
    if (!state.root || state.appView !== "overview") {
      return false;
    }

    const board = state.root.querySelector(".oq-overview-board");
    if (!board) {
      return false;
    }

    const nextBoardClass = `oq-overview-board oq-overview-board--${state.overviewTheme}`;
    if (board.className !== nextBoardClass) {
      board.className = nextBoardClass;
    }

    const strategyLabel = getOverviewStrategyLabel();
    const monitoringNotice = board.querySelector("[data-oq-monitoring-notice]");
    const summaryShell = board.querySelector(".oq-overview-summary-shell");
    const system = board.querySelector(".oq-overview-system");
    const temps = board.querySelector(".oq-overview-temps");
    const trends = board.querySelector(".oq-overview-trends");
    const hpTools = board.querySelector(".oq-overview-hp-tools");
    const hpGrid = board.querySelector(".oq-overview-hp-grid");
    const boilerPanel = board.querySelector("[data-oq-boiler-panel]");
    const heatPumpPanels = getHeatPumpPanels();

    if (monitoringNotice) {
      const monitoring = getInstallationMonitoringModel();
      replaceOuterHtmlIfSignatureChanged(
        monitoringNotice,
        getRenderSignature(monitoring),
        () => renderOverviewInstallationMonitoringNotice(),
      );
    }

    if (summaryShell) {
      const warmupNotice = summaryShell.querySelector("[data-oq-overview-warmup]");
      if (warmupNotice) {
        const progress = getWarmupProgressText();
        if (warmupNotice.textContent !== progress) warmupNotice.textContent = progress;
        warmupNotice.hidden = !progress;
      }
      const top = summaryShell.querySelector(".oq-overview-top");
      if (top) {
        setInnerHtmlIfChanged(top, renderOverviewStatCards(getOverviewTopCards()));
      }

      const statusPanel = summaryShell.querySelector(".oq-overview-statuspanel");
      if (statusPanel) {
        const controlModeLabel = getEntityStateText("controlModeLabel");
        replaceOuterHtmlIfSignatureChanged(
          statusPanel,
          getRenderSignature(getOverviewStatusModel(strategyLabel, controlModeLabel)),
          () => renderOverviewStatusPanel(strategyLabel, controlModeLabel),
        );
      }

      const summarySide = summaryShell.querySelector(".oq-overview-summary-side");
      if (summarySide) {
        const nextControlsSignature = getOverviewControlsRenderSignature();
        if (summarySide.dataset.renderSignature !== nextControlsSignature) {
          setInnerHtmlIfChanged(summarySide, renderOverviewControlPanels());
          summarySide.dataset.renderSignature = nextControlsSignature;
        }
      }
    }

    if (system) {
      replaceOuterHtmlIfSignatureChanged(
        system,
        getRenderSignature(getOverviewStrategySectionModel()),
        () => renderOverviewNarrativePanel(getOverviewStrategySectionModel()),
      );
    }

    if (temps) {
      const tempsModel = getOverviewTempsModel();
      replaceOuterHtmlIfSignatureChanged(
        temps,
        getOverviewTempsRenderSignature(tempsModel),
        () => renderOverviewTempsPanel(),
      );
    }

    if (trends && state.appView === "overview") {
      replaceOuterHtmlIfSignatureChanged(
        trends,
        getOverviewTrendRenderSignature(),
        () => renderOverviewTrendsPanel(),
      );
      patchOverviewTrendCurrentValues(board);
    }

    syncOverviewTrendInteractions(board);

    if (!hpTools || !hpGrid) {
      return false;
    }

    const hpLayoutMode = getEffectiveHpLayoutMode(heatPumpPanels);
    const hpGridLayout = getHeatPumpGridLayoutVariant(heatPumpPanels);
    patchHeatPumpControls(hpTools, heatPumpPanels);
    setVariantClass(hpGrid, "oq-overview-hp-grid--", hpGridLayout, ["single", "equal", "focus-hp1", "focus-hp2"]);

    if (state.hpVisualMode !== "schematic") {
      const nextGridMarkup = [
        ...heatPumpPanels.map((panel, index) => renderHeatPumpPanel(
          panel.title,
          panel.keys,
          panel.accent,
          getHeatPumpPanelEmphasis(index, heatPumpPanels, hpLayoutMode),
          getHeatPumpPanelLayoutAction(index, heatPumpPanels, hpLayoutMode),
        )),
        renderBoilerPanel(),
      ].join("");
      const nextGridSignature = getRenderSignature({
        visualMode: state.hpVisualMode,
        layout: hpGridLayout,
        markup: nextGridMarkup,
      });
      if (hpGrid.dataset.renderSignature !== nextGridSignature) {
        setInnerHtmlIfChanged(hpGrid, nextGridMarkup);
        hpGrid.dataset.renderSignature = nextGridSignature;
      }
      return true;
    }

    const nextBoilerModel = shouldRenderBoilerPanel() ? getBoilerPanelModel() : null;
    const nextBoilerMarkup = nextBoilerModel ? renderBoilerPanel() : "";
    const nextBoilerSignature = nextBoilerModel ? getBoilerPanelRenderSignature(nextBoilerModel) : "";
    if (Boolean(boilerPanel) !== Boolean(nextBoilerMarkup)) {
      return false;
    }
    if (boilerPanel && boilerPanel.dataset.renderSignature !== nextBoilerSignature) {
      boilerPanel.outerHTML = nextBoilerMarkup;
    } else if (boilerPanel && nextBoilerModel) {
      patchBoilerPanelRuntime(boilerPanel, nextBoilerModel);
    }

    const renderedPanels = hpGrid.querySelectorAll("[data-oq-hp-panel]");
    if (renderedPanels.length !== heatPumpPanels.length) {
      return false;
    }

    heatPumpPanels.forEach((panel, index) => {
      const panelNode = board.querySelector(`[data-oq-hp-panel="${panel.title}"]`);
      if (panelNode) {
        const runtime = getHeatPumpRuntimeModel(panel.title, panel.keys, panel.accent);
        setVariantClass(panelNode, "oq-overview-hp--", getHeatPumpPanelEmphasis(index, heatPumpPanels, hpLayoutMode), ["normal", "focus", "muted"]);
        patchHeatPumpPanel(panelNode, panel.title, panel.keys, panel.accent, getHeatPumpPanelLayoutAction(index, heatPumpPanels, hpLayoutMode), runtime);
      }
    });

    return true;
  }

  setViewPatchControls({ patchOverviewDom });
