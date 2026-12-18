// Fail when gzip growth exceeds the smaller of these two limits.
export const WEB_BUNDLE_GZIP_GROWTH_LIMIT = { bytes: 7_680, ratio: 0.03 };

export const WEB_BUNDLE_BUDGETS = [
  {
    file: "js/openquatt-app.js",
    // Storage dialogs, live confirmations and clear actions: +3,390 B raw / +2,567 B gzip versus dev 53fb0720 (Node 24.14.1).
    rawGrowthAllowance: 3_390,
    // Includes passive learning, trend goals, the curve editor and air-purge status.
    // With daily-learning UI and legacy compatibility, plus the performance invitation.
    // dev baseline: 1,308,178 B; invitation adds ~7.5 kB raw / ~2.6 kB gzip on Node 24.14.1.
    // Includes topology-aware Single rendering from dev.
    // Historical heating-stop reasons and both locale catalogues add ~10.6 kB raw.
    // Aux relay (R2) run-on settings, copy in both locales and legacy-backup migration add ~2.2 kB raw / ~0.7 kB gzip.
    // Explicit recorder retries preserve the pending choice and reject stale responses (+1 KiB raw).
    // Hiding CV energy and decision-log views without an auxiliary heat source adds ~0.8 kB raw / ~0.3 kB gzip.
    // An automatic theme that follows the device light/dark setting adds ~1.3 kB raw / ~0.3 kB gzip.
    // The existing relative gzip growth limit remains unchanged.
    // Complete heating/cooling inputs: +314 B raw versus dev (Node 24.19.0).
    // Grouped start sequences, truthful historical evidence and confirmed compressor history:
    // Includes stop sequences, observed operating periods, concise details and recorded restart waits.
    // +23,809 B raw / +7,071 B gzip versus #882 on Node 24.19.0; relative gzip limits unchanged.
    // Usage telemetry water-supply source adds 238 B raw / 125 B gzip on Node 24.14.1.
    // Plus the unchanged 13,452 B allowance for warmup controls and diagnostics.
    // dev 9b8dfa57 raw budget 1,363,500 B; relative gzip limits stay unchanged.
    // Measured raw: dev 1,363,238 B, PR 1,375,748 B (Node 24.14.1); gzip +3,779 B (+0.99%).
    // Passive-learning progress, readiness and both locales: +10,701 B raw / ~3.1 kB gzip
    // versus dev 388f6f9d on Node 24.14.1; preserves the existing 1,204 B raw headroom.
    // Delta T flow control settings, status and copy in both locales:
    // measured raw dev 1,375,784 B, PR 1,379,267 B (+3,483 B; gzip +1,275 B, Node 24.19.0).
    // Shared allowance for recorder copy preparation (+2,000 B) and DHW-only diagnostics (+1,161 B).
    // Keep PRs #897 and #899 compatible in either merge order; relative gzip limits stay unchanged.
    // Daily recovery reasons and conditional gap-budget copy in both locales:
    // +2,378 B raw / +702 B gzip versus dev 5ae3951f (Node 24.14.1).
    // Power house memory max c (+241 B)
    // Preserve the existing 411 B raw headroom and unchanged relative gzip limits.
    // Retained daily quality, server weights and truthful restart help (Node24.14.1):
    // +4,705 B raw / +1,365 B gzip versus dev2575a93d.
    // Preserve444 B raw headroom; all relative gzip limits remain unchanged.
    // Learning page, two measurement bars and retained-day progress in both locales:
    // +6,919 B raw / +1,750 B gzip versus dev 6dd491f5 (Node 24.14.1).
    // Bounded readback, export and focus handling add 556 B raw / 134 B gzip.
    // Preserve 444 B of raw headroom and the existing relative gzip limits.
    // Provisional curve ranges and firmware fit progress: +1,860 B raw / +550 B gzip
    // versus b18f4d15 on Node 24.14.1, preserving 444 B raw headroom.
    // All-days display preview and NL/EN explanation: +1,300 B raw vs664f45c.
    // Preserve444 B raw headroom; relative gzip limits remain unchanged.
    // Outlook, localized settings, atomic scenario and the interactive weather charts.
    // On current PR1: +30,871 B raw / +9,824 B gzip (Node24.14.1).
    // Keep the existing 9,922 B migration allowance.
    // Inherit only PR1's 588 B raw budget increase; merge guards leave 122 B raw headroom.
    // Merged raw/gzip: 1,443,352 / 405,092 B; PR1 gzip base: 395,270 B (Node24.14.1).
    // Move the absolute ceiling with that base, preserving the feature allowance.
    // Demand comparison retains its existing 5,763 B raw allowance over PR2.
    // Measured delta over PR2: 5,762 B raw / 2,074 B gzip (Node24.14.1).
    // Until the parent PR merges, the dev-targeted stack includes that exact gzip delta.
    // Preserve the inherited 100 B migration margin and the regular relative limits.
    // Bounded expiry refresh and write invalidation: +1,501 B raw / +469 B gzip
    // versus 63002f64 on Node24.14.1; keep the existing raw/gzip headroom.
    // Optional outside source: +1,243 B raw / +350 B gzip versus PR2 (Node24.14.1).
    // Add that measured delta on top of dev's ceilings; relative limits stay unchanged.
    // Settings change log (settings group, table, posting entries and copy in both locales):
    // measured raw 1,400,322 B, +4,053 B versus the feedback-position commit (Node 24.4.1); 80 B raw headroom.
    // Undo for plain settings writes in the feedback toast (#783): +1,286 B raw; 80 B raw headroom.
    // Change-log JSON export, fault outline on heat-pump panels and a fault pill next to the logo:
    // +1,832 B raw; 80 B raw headroom.
    // Combined with dev eef39329+: measured raw 1,459,066 B / gzip 410,912 B (Node 24.4.1),
    // +2,642 B gzip versus dev (within the relative limit); 80 B raw headroom.
    // Leren uses the Settings side navigation for its two panels: +123 B raw; 80 B raw headroom.
    // Results and Diagnose share a Charts tab with a side navigation that remembers the last view:
    // +1,264 B raw; 80 B raw headroom.
    // Settings tabs of their own for Backup and Data sharing, moved out of System: +622 B raw; 80 B raw headroom.
    // A change-log link in the settings toast and stacked toasts (up to three, fanned out on hover,
    // dismissable one by one, undo per toast): +3,790 B raw; 80 B raw headroom.
    // Toasts on Leren and a brain icon for its tab: measured raw 1,464,379 B (Node 24.4.1); 80 B raw headroom.
    // Learning workspace, illustrated guide and curve display: +19,263 B raw
    // versus dev 790c7742 on Node 24.14.1. Leaves 84 B raw headroom.
    // Visible learning download/status errors and stable legacy outlook patches:
    // +251 B raw / +67 B gzip versus c6837b0 on Node 24.14.1.
    // Preserve the existing 84 B raw headroom and relative gzip growth limits.
    // The recovery tooltip and both translations add 226 B raw on Node 24.14.1.
    // The import token and clear notification add 108 B raw, preserving 44 B headroom.
    // Provisional heat demand and Outlook status copy: +1,266 B raw versus dev 7252cab3.
    // House learning chart 95% confidence interval and legend labels
    // Manual house-line advice, apply, restore and recheck: +8,542 B raw / +2,835 B gzip versus dev acfe7df2.
    // Per-HP ODU firmware in telemetry previews and NL/EN disclosure: +575 B raw
    // versus dev acfe7df2 (Node 24.22.1); existing headroom and relative gzip limits unchanged.
    // Detected ODU generation and firmware in installation settings: +714 B raw versus dev 7536e6bc (Node 24.22.1).
    // Measurement archive: +9,481 B raw / +3,097 B gzip versus dev f0da4507 (Node 24.14.1).
    // Separate learning data and archive settings: +1,534 B raw / +368 B gzip versus f34b1f9 (Node 24.22.1).
    // Power House run-extension switch, hidden tuning fields when off and NL/EN copy:
    // +1,799 B raw / +438 B gzip; merged with dev: measured raw 1,509,887 B (Node 24.14.1).
    // Quiet mode selector in installation settings: +336 B raw / +125 B gzip (Node 24.14.1).
    // Scheduled per-unit exclusions and frequency preview: +5,913 B raw / +2,250 B gzip versus dev (Node 24.14.1).
    // Clearer exclusion summaries and restore feedback: +1,082 B raw / +180 B gzip (Node 24.14.1).
    // Compressor frequency demand in both overview modes: +376 B raw / +114 B gzip (Node 24.14.1).
    // Outlook during defrost and missing-input messages: +1,296 B raw / +267 B gzip versus dev 89e28f53 (Node 24.14.1).
    // Compressor levels below the quiet/day sliders: +836 B raw / +287 B gzip (Node 24.14.1).
    // Live COP during the defrost transition: +727 B raw / +307 B gzip (Node 24.14.1).
    // House heat-capacity graph and interactive legend: +7,075 B raw / +2,536 B gzip versus dev (Node 24.14.1).
    // Local chart preferences add 530 B raw / 97 B gzip on Node 24.14.1.
    // Error toast for a typed number outside the firmware range: +438 B raw / +166 B gzip versus dev 720f74b0 (Node 24.4.1).
    // Solar and wind forecasts with local time axes and in-plot arrows: +4,124 B raw / +1,617 B gzip
    // versus dev 40dff330 on Node 24.14.1, preserving 288 B raw headroom.
    // Defrost method dialog in NL and EN: +2,453 B raw / +868 B gzip versus dev 40dff330 (Node 24.14.1).
    // Outdoor unit ceilings below the quiet-hours slider: +1,234 B raw / +467 B gzip
    // versus dev 40dff330 (Node 24.14.1); preserves 288 B of raw headroom.
    // Confirm frequency boundaries and keep partial ranges visible: +4,325 B raw / +1,170 B gzip versus dev 3d2ca639.
    // Optional boiler support during defrost (settings switch and copy in both locales):
    // +1,073 B raw versus dev 3d2ca63, measured raw 1,536,368 B (Node 24.21.0); raw headroom unchanged.
    // Energy-history import deep link and exporter link: +1,550 B raw / +550 B gzip versus dev c2c070fc (Node 24.14.1 on macOS).
    // Preserve the existing 121 B raw headroom.
    // Defrost recovery switch: +955 B raw / +271 B gzip versus dev 3d2ca639 (Node 24.14.1).
    // Chill support (conditional Chill tab with unit cards, cross-section with live telemetry and
    // fan-speed buttons, a Chill settings group with discovery and pairing, both catalogues):
    // raw 1,535,295 -> 1,565,183 B (+29,888 B), gzip 436,523 -> 445,893 B (+9,370 B, +2.15%) versus dev
    // 3d2ca639 (Node 24.4.1); the Chill reuses the heat pumps' schematic. That exceeds the regular
    // +7,680 B gzip limit, so this one feature gets a one-time migration ceiling of 446,500 B gzip; once
    // merged, the regular relative limit applies again.
    // Commissioning wizard after pairing (question, checklists, flow test step, both catalogues) and
    // water colours from the measured temperatures, a progress bar for the flow test, bleeding through
    // OpenQuatt's air purge for a new unit: +20,700 B raw versus the previous Chill build (Node 24.4.1).
    // Schematic tooltips widen to fit their text, room temperature beside the Chill setpoint: +450 B raw.
    // Controller "update available" label and wizard durations (both catalogues): +780 B raw.
    // Collapsible Chill cards with quick controls and a status chip: +1,266 B raw / +316 B gzip
    // versus the previous Chill build (Node 24.4.1), preserving ~75 B raw headroom.
    // Chill line on the overview (units, room and target, heat-pump help) and "for the Chill" in the
    // heat-pump summary, polled only with a configured Chill: +1,478 B raw / +568 B gzip (Node 24.4.1).
    // Chill branch merged with dev 4446e139: raw 1,598,750 B, gzip 456,221 B versus dev 437,883 B
    // (+18,338 B, +4.19%; CI, Node 24.14.1) for the whole Chill feature, wizard included. The one-time
    // Chill migration ceiling moves to 456,600 B gzip; once merged, the regular relative limit applies again.
    // Commissioning check also asks to bleed the highest point (both catalogues): +199 B raw.
    // Outlook measurement progress and defrost context in NL and EN: +1,449 B raw / +444 B gzip versus dev 4446e139.
    // Chill branch merged with dev 21e901b9 (which brings that line): Chill ceiling +444 B gzip to 457,100 B.
    // Chill settings say it needs OpenChill firmware (notice and link, both catalogues): +770 B raw /
    // +270 B gzip (Node 24.4.1); ceiling to 457,370 B.
    // Force CM durations and confirmed readback: +2,758 B raw / +874 B gzip versus dev 21e901b9 (Node 24.14.1).
    // Chill branch merged with dev 031387a8 (which brings that line): Chill ceiling +874 B gzip to 458,244 B.
    // Chill hookup check (chip, status line, wizard point; both catalogues): +1,179 B raw / +446 B gzip
    // versus dev 509c35fa (Node 24.4.1), inside the regular relative gzip limit; 81 B raw headroom kept.
    // Single-Duo on dev 53fb0720: +1,799 B raw / +536 B gzip (Node 24.14.1).
    // Full backup and restore on dev 347b326a, including storage dialogs: +25,496 B raw / +8,712 B gzip.
    // Measured 1,635,749 B raw / 470,271 B gzip (Node 24.14.1); retain the existing 130 B / 44 B headroom.
    // DHW residual heat on dev 4406500b: +749 B raw / +303 B gzip (Node 24.14.1).
    // Chill trouble block (reason, since when, steps; both catalogues): +8,659 B raw / +2,397 B gzip versus dev bd6beb58
    // (Node 24.4.1), gzip inside the regular relative limit; the existing headroom stays.
    // Continuous costs on dev 4406500b: +5,285 B raw / +1,930 B gzip (Node 24.14.1).
    // Dynamic tariffs and quarter chart on dev 12a59674 (Node 24.14.1).
    // Blue frost-protection tone, styled "show more" button and settings menu order:
    // +331 B raw / +110 B gzip versus dev b6595b03 (Node 24.4.1); dev's 198 B raw headroom is used first.
    // Fixed dual-rate form and both locales: +3,159 B raw / +893 B gzip versus dev b9810543 (Node 24.14.1).
    // OpenQuatt Cloud section (status, pairing code, own QR encoder, both catalogues):
    // +18,913 B raw / +6,361 B gzip versus dev b9810543 (Node 24.4.1), inside the regular relative gzip limit.
    // Cloud "connected" state, its copy and two more error keys (Node 24.4.1); 40 B raw headroom.
    // Settings group "Toegang & Cloud" with access and cloud in flat rows: +21 B raw (Node 24.4.1); 40 B raw headroom.
    // Merged: dev's dual-rate budget plus the cloud's +19,420 B raw.
    // Boiler block reasons in both locales (#1072): +5,271 B raw versus dev 01f62c97 (Node 24.14.1).
    // Links to the cloud web panel, Google Play and the App Store: +838 B raw / +227 B gzip
    // versus dev 886b1e14 (Node 24.4.1); preserves the existing 655 B raw headroom.
    // Tariffs 3/6: manual choice and its diagnostics add 1,803 B raw on dev 3b38c3ec (Node 24.14.1).
    // CM98 start setting: +187 B raw / +76 B gzip on d0912ee3 (Node 24.14.1); preserves raw headroom.
    // Fixed tariff contracts: 501,261 B gzip on dev 2e8d2d07 (+9,077 B; Node 24.14.1).
    // HIL-combinatie met economische bronkeuze (#1090) voegt 25 B gzip toe.
    // Breder contractoverzicht en bewerkpaneel op a8bb4b27: +2.033 B raw en +747 B gzip (Node 24.14.1).
    // Datuminvoer, kalender en onafhankelijke tarieftypes: +7.270 B raw en +2.521 B gzip.
    // Lopend contract bewerken en in gebruik nemen (+4.705 B raw en +871 B gzip).
    // Verlopen contracten bewerken (+993 B raw en +302 B gzip).
    // Actuele periode verplaatsen en expliciet stoppen (+952 B raw en +255 B gzip).
    // Contract verwijderen en herberekenen (+4.599 B raw en +827 B gzip).
    // Algemene kostenmelding verwijderd in 824cb381 (−228 B raw en +18 B gzip op Node 24.14.1).
    // Controllerkoppeling en aanvullingen, gemeten met Node 24.14.1 (1.726.576 B raw, 510.130 B gzip).
    // Periodes zonder prijs en tariefkoppeling vanuit Verbruik (+5.845 B raw en +2.400 B gzip).
    // Historical edit offers plus the compact missing-cost list and manual rate input:
    // measured 1,736,902 B raw with Node 24.14.1, including the shared allowance above.
    // Historical dual-rate hourly coverage and the optional estimate (+1 KiB raw).
    // The rebased Tarieven 4 stack and hourly result validation require another 256 raw bytes.
    raw: 1_735_120,
    // Expliciete keuze voor de volgende vaste stroomprijs (+452 B gzip na de layoutwijziging).
    // Inkoopvergoeding op de tariefkaart en bron onder de grafiek (+4 B gzip).
    // Tarieven 5 boven Tarieven 4 en dev 6036a843: 1.738.382 B raw, 516.111 B gzip (Node 24.14.1).
    gzipBaselineCeiling: 516_350,
  },
  // Includes passive-learning cards and the curve editor: ~207.9 kB raw.
  // Dark-theme contrast fixes (accent tokens, heating advice, tooltips, badges and inputs) add ~4.5 kB raw / ~0.8 kB gzip.
  // Passive-learning layout: +2,969 B raw / +493 B gzip versus dev 388f6f9d
  // on Node 24.14.1; preserves the existing 1,581 B raw headroom.
  // Outlook and weather graphs add 4,367 B raw and 823 B gzip.
  // Heat-pump schematic motion moves from a per-frame JS loop to CSS animations:
  // +408 B CSS raw while the JS bundle shrinks by 1,392 B raw (Node 24.4.1);
  // preserves the existing 80 B raw headroom.
  // A top or bottom position for settings feedback, chosen in the interface menu: +105 B CSS raw;
  // preserves the 80 B raw headroom.
  // Settings change log table and its stacked phone layout: +973 B CSS raw; preserves the 80 B raw headroom.
  // Edge fades on sideways-scrolling tab strips, driven by a scroll timeline: +939 B CSS raw;
  // preserves the 80 B raw headroom.
  // Touch-safe sliders and the undo action in the feedback toast (#783): +870 B CSS raw;
  // preserves the 80 B raw headroom.
  // Fault outline, fault notice tone, header fault pill and wrapping section actions: +1,066 B CSS raw;
  // preserves the 80 B raw headroom.
  // The calmer UI restyles every view at once: +1,607 B gzip versus dev 6dd491f5 (+3.8%), above the 3%
  // relative limit. This ceiling admits that once with ~180 B gzip headroom; after the merge the base
  // reaches the ceiling, so later changes fall back to the regular relative limit.
  // Re-measured after merging dev with the weather graphs: raw 225,789 B, gzip 44,805 B versus
  // dev 43,167 B (+1,638 B, +3.8%; Node 24.4.1); ~180 B gzip and 80 B raw headroom.
  // Charts tab: energy-history controls stack by panel width and the side-navigation column shrinks its
  // content: +161 B CSS raw; preserves the 80 B raw headroom.
  // Learning workspace and curve display: +2,604 B raw against the same base.
  // Manual house-line advice: +444 B raw / +94 B gzip versus dev acfe7df2.
  // Responsive ODU identity rows and detection status: +531 B raw versus dev 7536e6bc.
  // Measurement archive layout: +1,162 B raw / +239 B gzip versus dev f0da4507.
  // Frequency exclusion summaries span the card width: +67 B raw.
  // Compact compressor frequency demand: +77 B raw / +9 B gzip (Node 24.14.1).
  // Compressor level rows: +250 B raw / +39 B gzip (Node 24.14.1).
  // House heat-capacity graph and interactive legend: +650 B raw / +196 B gzip versus dev (Node 24.14.1).
  // Weather charts, compass arrows and compact scenario state: +1,433 B raw / +282 B gzip (Node 24.14.1).
  // Defrost method sections and interval table: +447 B raw / +124 B gzip versus the same dev build.
  // Outdoor unit ceiling value with hint below the quiet-hours slider: +49 B raw / +9 B gzip versus dev 6d537ac1.
  // Range thumbs and touch sizing: +562 B raw / +111 B gzip versus dev 3d2ca639.
  // Readable boiler status pills in the light theme (#1034): +431 B raw / +87 B gzip versus dev c2c070fc.
  // Chill unit cards, power/mode/fan controls, link badges, telemetry readings and the pairing flow:
  // raw 233,608 -> 237,289 B (+3,681 B), gzip 46,749 -> 47,403 B (+654 B) versus dev 3d2ca639 (Node 24.4.1).
  // Commissioning wizard (options, checklist, flow test with progress bar, live facts): +2,600 B raw.
  // Room temperature beside the setpoint, schematic caption, controller update label, wizard durations: +100 B raw.
  // Collapsible Chill cards (title toggle, quick-control row with phone layouts, heating/cooling chips):
  // +1,348 B raw / +279 B gzip versus the previous Chill build (Node 24.4.1), preserving ~75 B raw headroom.
  // Notes under an overview status row (the Chill line): +105 B raw.
  // Chill branch merged with dev 4446e139: raw 242,700 B, gzip 48,452 B versus dev 46,959 B (+1,493 B,
  // +3.18%; Node 24.4.1). One-time Chill migration ceiling of 48,750 B gzip, as for the JS bundle.
  // Dynamic tariff form and quarter chart on dev 12a59674: 243,693 B raw, +773 B gzip.
  // Single heat pump readings beside the drawing, tab bar without vertical overflow, standalone learning cards
  // with their status notes in cards of their own, and a blue frost-protection tone in the decision log:
  // +665 B raw / +142 B gzip versus dev b6595b03 (Node 24.4.1).
  // Fixed dual-rate form layout and aligned controls: +615 B raw / +145 B gzip versus dev b9810543.
  // OpenQuatt Cloud section and its QR code: +1,102 B CSS raw / +141 B gzip versus dev b9810543 (Node 24.4.1).
  // Flat rows instead of cards in cards for access and cloud: +73 B raw (Node 24.4.1); 40 B raw headroom.
  // Merged: dev's dual-rate budget plus the cloud's +1,215 B raw.
  // Cloud app links on one line without underline: +47 B raw versus dev 886b1e14 (Node 24.4.1); 40 B raw headroom.
  // Responsieve contractdialoog op a8bb4b27: +3.677 B raw en +764 B gzip (Node 24.14.1).
  // Datuminvoer, kalender en tarieftypes: +1.319 B raw en +308 B gzip.
  // Acties en indicatie voor gekozen contract (+87 B raw en +15 B gzip).
  // Bewerk en Herberekenen naast elkaar op brede schermen (+142 B raw en +6 B gzip).
  // Verwijderbevestiging en herberekening (+1.531 B raw en +309 B gzip).
  // Tariefkaarten met de actieve bron (+445 B raw, +102 B gzip).
  // Uitlijning van tariefperiodes en gedeelde iconen (+500 B raw, +155 B gzip).
  // Tarief toepassen met expliciete prijskeuze (+499 B raw, +98 B gzip).
  // Periodes zonder prijs boven de grafiek (+618 B raw en +145 B gzip).
  // Kleinere bronvermelding onder de kwartiergrafiek (+87 B raw, +18 B gzip).
  // Kwartiergrafiek met vaste aslabels en prijsopbouw (+674 B raw, +161 B gzip).
  // Tarieven 5 boven Tarieven 4 en dev 6036a843: 255.937 B raw, 51.536 B gzip (Node 24.14.1).
  { file: "css/openquatt-app.css", raw: 256_000, gzipBaselineCeiling: 51_580 },
];
