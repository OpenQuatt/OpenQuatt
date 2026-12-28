# System Overview

This document explains the current OpenQuatt architecture as implemented in the YAML codebase.

For the operating principles, equations and worked examples, read
[Verwarmingsregeling](verwarmingsregeling.md) and [Koelregeling](koelregeling.md).
YAML owns configuration and scheduler wiring; stateful `*_runtime.h` adapters
and testable `*_logic.h` decisions implement the control paths.

## Table of Contents

- [1. Top-Level Composition](#1-top-level-composition)
- [2. Ownership Model](#2-ownership-model)
- [3. Core Runtime Loops](#3-core-runtime-loops)
- [4. Data Pipeline](#4-data-pipeline)
- [5. Heating Strategy Mechanics](#5-heating-strategy-mechanics)
- [6. Thermal Request Control Mechanics](#6-thermal-request-control-mechanics)
- [7. Flow Control Mechanics](#7-flow-control-mechanics)
- [8. Safety Model](#8-safety-model)
- [9. Hardware Profiles and Pin Strategy](#9-hardware-profiles-and-pin-strategy)
- [10. UI and Observability Organization](#10-ui-and-observability-organization)
- [11. Engineering Notes](#11-engineering-notes)

## 1. Top-Level Composition

OpenQuatt is driven from explicit matrix entrypoints under `configs/`:

- `configs/heatpump_controller_q/single.yaml`
- `configs/heatpump_controller_q/duo.yaml`

The entrypoints pin the topology build flag and build directory. The hardware
profile owns the pin map and UART RX pull-up; `openquatt/topology/single.yaml`
and `duo.yaml` are complete ESPHome packages with topology substitutions and,
for Duo, the HP2 package. There are no separate topology wrapper files.

Custom entrypoints should include `topology/single.yaml` or `topology/duo.yaml`
under `packages`, replacing the former `single_package.yaml` or
`duo_package.yaml` include. Remove a separate `duo_packages.yaml` include;
Duo already contains it. A direct `substitutions: !include` of a topology file
must also become a package include. Hard-coded Q profile-fragment paths must
use the new `profiles/heatpump_controller_q/` subdirectory.

Only `single.yaml`, `duo.yaml` and `duo_hil.yaml` remain under
`configs/heatpump_controller_q/`. Each firmware supports both WiFi and Ethernet;
select the preferred connection at runtime. The historical YAML aliases have
been removed. Update custom includes and saved commands as follows:

| Removed entrypoints | Canonical entrypoint |
| --- | --- |
| `single_wifi.yaml`, `single_eth.yaml` | `single.yaml` |
| `duo_wifi.yaml`, `duo_eth.yaml` | `duo.yaml` |
| `duo_wifi_hil.yaml` | `duo_hil.yaml` |

Custom entrypoints must also replace the removed connection packages
`openquatt/connection/wifi.yaml`, `openquatt/connection/eth.yaml` and
`openquatt/connection/wifi_w5500_power_down.yaml` with
`openquatt/connection/wifi_eth.yaml`. This package owns both interfaces and their
runtime selection, including W5500 power management. Do not retain the former
separate SPI power-down component alongside it.

Each Q topology has one set of factory and OTA files for both interfaces.

`duo_hil.yaml` has a separate test controller identity. Scenario overlays live
under `scripts/hil/configs/` and are excluded from `build_targets.yaml`.

Each entrypoint includes:

- global project/board/framework config from `openquatt/base/common.yaml`
- one connection package from `openquatt/connection/`
- package includes via `openquatt/oq_packages_common.yaml`

Shared runtime services are loaded from `openquatt/oq_common.yaml`, including:

- logging, API, and OTA
- HTTP client and Modbus transport

Package include order is intentional:

1. `oq_common`
2. `oq_supervisory_controlmode`
3. `oq_commissioning`
4. `oq_thermal_limits`
5. `oq_strategy_manager`
6. `oq_cooling_strategy`
7. `oq_heating_curve_strategy`
8. `oq_power_house_strategy`
9. `oq_thermal_request_control`
10. `oq_thermal_actuator`
11. `oq_flow_control`
12. `oq_flow_autotune`
13. `oq_boiler_control`
14. `oq_energy`
15. `oq_ha_inputs`
16. `oq_local_sensors`
17. `oq_sensor_sources`
18. `oq_webserver`
19. `oq_HP_io` (HP1 always; HP2 only on Duo)
20. `openquatt_incident_manager` (heat-pump incident lifecycle and availability)

This order mirrors data dependencies and ownership boundaries.
The Heatpump Controller Q profile includes the room/setpoint/heating-enable source selectors and `oq_ot_slave`; it uses the ESP-IDF RMT-based OpenTherm runtime.

## 2. Ownership Model

OpenQuatt follows strict subsystem ownership:

- **Control Mode state machine**: `oq_supervisory_controlmode`
- **Commissioning / service tasks**: `oq_commissioning`
- **Shared heating strategy interface (`oq_heat_mode_code`, `oq_strategy_*`)**: `oq_strategy_manager`
- **Heating-curve demand and compressor requests**: `oq_heating_curve_strategy`
- **Power House demand and compressor requests**: `oq_power_house_strategy`
- **Cooling demand and compressor requests**: `oq_cooling_strategy`
- **Thermal request control**: `oq_thermal_request_control`
- **Safe HP mode/level writes**: `oq_thermal_actuator`
- **Pump iPWM regulation**: `oq_flow_control`
- **Boiler relay control**: `oq_boiler_control`
- **Heat-pump incident lifecycle and availability**: `openquatt_incident_manager`
- **External HA proxy ingest**: `oq_ha_inputs`
- **Local DS18B20 ingest**: `oq_local_sensors`
- **Source selection and selected-source synthesis**: `oq_sensor_sources`
- **Shared runtime services and service entities**: `oq_common`

This prevents hidden control coupling and keeps debugging deterministic.

## 3. Core Runtime Loops

| Subsystem | Interval | Purpose |
|---|---:|---|
| Supervisory | `${oq_supervisory_loop_s}` (default 5s) | Mode decisions, flow interlock, frost logic, power-cap safety net |
| Strategy manager | `${oq_strategy_loop_s}` (default 5s) | Active strategy selection plus shared `oq_strategy_*` interface state |
| Heating curve | `${oq_strategy_loop_s}` plus `${oq_heat_loop_tick_s}` | Curve target generation, PID demand, and curve compressor requests |
| Power House | `${oq_heat_loop_tick_s}` with effective cadence `${oq_ph_demand_loop_s}` | Power model, demand regulation, first-start intent, and Power House compressor requests |
| Cooling | `${oq_heat_loop_tick_s}` | Cooling target, PI demand, and cooling compressor requests |
| Thermal request control | Tick `${oq_heat_loop_tick_s}` (default 5s), effective cadence `${oq_heat_loop_curve_s}` (Curve) / `${oq_heat_loop_powerhouse_s}` (Power House), with immediate evaluation on mode or strategy-request changes | Shared request control, guards, and actuator input |
| Flow control | `${oq_flow_loop_s}` (default 5s) | Pump iPWM control (AUTO/MANUAL/FROST/CM100 autotune override) |
| Boiler control | `${oq_boiler_loop_s}` (default 5s) | CM3 assist, CM4 fault fallback and CM100 boiler test under shared safety guards |
| HP incident manager | component loop plus fresh HP observations | Debounce, incident lifecycle, HP availability, start/stop confirmation and CM4 eligibility |

### 3.1 Boot and first-run timing

Configured startup delays are relative to the ESPHome scheduler becoming active. Network association, restored-state callbacks and physical bus responses make their observed wall-clock time variable.

| Subsystem | First configured activity after scheduler start | Steady cadence / gate |
|---|---:|---|
| HP1 Modbus | `${oq_modbus_startup_delay_ms}` (default 0ms) | Fast poll every `${oq_modbus_update_interval_s}` (default 10s) plus slow control-readback poll every third cycle (30s); hub turnaround `${oq_modbus_command_throttle_ms}` (default 100ms) |
| HP2 Modbus (Duo) | 2500ms | Same base cadence; the offset intentionally stages HP1 and HP2 traffic |
| OpenTherm thermostat slave (OTT) | Component setup | Runtime validation every 2s |
| OpenTherm boiler master (OTB) | Enabled at late boot for normal OpenTherm control, or temporarily for the bounded R1 startup verification | R1 remains unavailable until the safe `STATUS(CH=off)` probe completes; a matching response latches a connection mismatch and keeps both R1 and OpenTherm CH off. Normal link/freshness checks start after 2s and run every `${oq_otb_link_watch_s}` (default 1s) |
| MQTT usage statistics | 90s after setup-complete, opt-in, broker configuration and network gates are all satisfied | Publishes every 1h; a boot-time network loss restarts the 90s delay |
| Firmware manifest | `${oq_firmware_initial_check_delay_s}` (default 300s) of continuously available network without an active OTA, sampled every 5s | Automatic checks every `${oq_firmware_periodic_check_interval}` (default 4h); manual checks and real runtime channel/target changes remain immediate |

These offsets spread network and bus work; they are not readiness guarantees. A successful Modbus or OpenTherm exchange can only occur once the corresponding external equipment is connected and responsive.

De compressorbeveiliging telt per HP `${oq_hp_min_off_s}` (standaard 240 seconden) vanaf bevestigde stilstand: verse compressorfrequentie en standby-modus moeten de stop bevestigen. Via **Restart** kan reeds bewezen uit-tijd eenmalig worden meegenomen bij een gecontroleerde herstart van dezelfde firmware. Na de herstart zijn opnieuw verse stopmetingen nodig; de tijd zonder metingen wordt niet meegerekend. Een HP die draaide, verouderde metingen, een crash, stroomuitval of een firmwarewissel geven geen verkorting. De afzonderlijke minimale koel-uit-tijd blijft gelden.

Het herstartrecord wordt vóór safe mode en OTA-toegang uit NVS verbruikt. Als dat niet aantoonbaar lukt, herstart de controller zonder HP-starts of OTA-toegang vrij te geven; alleen extra wachten zou hergebruik van oude uit-tijd niet voorkomen. Deze opslagfout vereist herstel voordat normaal bedrijf kan hervatten.

Daarnaast houdt de thermal actuator per compressor de laatste zes vrijgegeven startopdrachten bij in een vaste RAM-ringbuffer. Bij zes starts in de laatste 60 minuten wordt alleen een nieuwe start uitgesteld tot de oudste start verloopt. Doorlopen, moduleren en stoppen blijven mogelijk. Dit geldt voor verwarmen, koelen en handmatige HP-bediening. De startgeschiedenis vervalt bij iedere reboot en telt OQ-opdrachten, niet autonome ODU-herstarts; de bestaande gemeten startdiagnostiek blijft afzonderlijk beschikbaar.

## 4. Data Pipeline

### 4.1 Input layer

- HP telemetry and status from `oq_HP_io` (Modbus registers)
- Home Assistant proxy inputs from `oq_ha_inputs`
- Local DS18B20 from `oq_local_sensors`

### 4.2 Source abstraction layer

`oq_sensor_sources` produces selected control inputs:

- `water_supply_temp_selected`
- `flow_rate_selected`
- `outside_temp_selected`
- `room_temp_selected`
- `room_setpoint_selected`

Runtime selectors decide per signal whether selected values come from local or external inputs.

`water_supply_temp_selected` first uses the configured source and then a fresh heat-pump outlet fallback. If neither is
available, it briefly holds the last value from that exact source: 15 seconds for local sensor dropouts and 300
seconds for HA input so a Home Assistant restart does not interrupt control. Any source change clears the held value;
after the applicable timeout the signal returns to the existing `NaN` fail-safe path.

On a Duo the fallback uses the outlet of the unit that the water passes last. The firmware reads that order from the
water temperatures: the total rise lies between the inlet of the first unit and the outlet of the last one. It assumes
HP2 is last after every restart. The order changes only after five minutes of uninterrupted evidence with a running
compressor and a total rise or drop of at least 2 °C. With one selected unit (`HP1 only` or `HP2 only`) the fallback
always uses that unit. If the last unit is offline, the fallback is unavailable, because the other outlet may differ from
the supply temperature.

### 4.3 Demand layer

- Heating Curve publishes `oq_demand_raw` and `oq_heating_demand_filtered` on the `0..20` demand scale.
- Cooling publishes `oq_cooling_demand_raw` on the `0..10` scale, subject to `Cooling Demand Max`.
- Heating Curve and Cooling each publish their step demand in `oq_demand_filtered`.
- Power House publishes its effective thermal request in watts as `oq_strategy_requested_power_w`.
- Downstream diagnostics and supervisory logic use the `oq_strategy_*` status.

### 4.4 Thermal request layer

`oq_thermal_request_control` computes:

- finalized HP level requests and actuator inputs (applied-state bookkeeping belongs to the actuator)
- shared `oq_P_hp_cap_w` and `oq_P_deficit_w` diagnostics for strategy paths that use them

### 4.5 Supervisory and safety layer

`oq_supervisory_controlmode` resolves:

- `oq_control_mode` / `oq_control_mode_code`
- low-flow fault timing and state
- power cap factor (`oq_power_cap_f`)
- silent window state
- CM4 boiler-only fallback after confirmed heat-pump unavailability and safe stop

The incident manager consumes raw heat-pump telemetry separately for HP1 and
HP2. It classifies register bits as status, protection, warning or fault, and
derives effects such as display-only, capacity limit, start block, stop request
and CM4 eligibility. Each incident retains active/latched state, first and last
occurrence, recovery condition, user action and affected HP.

### 4.6 Actuation layer

- Compressor level writes via HP select entities
- Pump iPWM writes to HP1 (and HP2 on Duo control paths)
- Boiler relay writes via GPIO output

### 4.7 Telemetry and energy layer

`oq_energy` derives:

- electrical energy daily/total
- heat pump thermal energy daily/total
- boiler thermal energy daily/total
- system thermal energy daily/total
- daily heat pump COP metric

### 4.8 Service and diagnostics layer

`oq_common` and `oq_thermal_request_control` provide:

- firmware update entities, runtime update-channel select, and manual check trigger
- runtime logger level controls
- runtime balancing service entities from thermal request control (`Runtime lead HP`, runtime counter reset)
- a bounded, two-client SSE log stream for the local web UI

The log stream is a local UI diagnostic interface, not a public API contract. It sends only new records after a cursor (`since` or `Last-Event-ID`); `/openquatt/logs/recent` remains the bounded backfill source after reconnect. Each client has a preallocated PSRAM frame buffer. Slow clients never create an unbounded queue and are closed after sustained send backpressure.

## 5. Heating Strategy Mechanics

### Power House mode

Computes requested power from:

- outdoor temperature model (`Tc`, `T0`, `Pr`)
- room error below the effective cold comfort edge and warm-side pullback above `setpoint + comfort above`, with stateful comfort memory
- response profile plus rise/fall times scaled to rated house power (`Pr`)

The electrical feedback limiter provides a ceiling on the thermal request through `request_limit_w`.
Power House applies that ceiling before selecting compressor candidates. It publishes the effective
request as `oq_strategy_requested_power_w` and clears `oq_demand_raw`,
`oq_demand_filtered` and `oq_heating_demand_filtered` to zero. The `Demand raw` and `Demand filtered`
sensors report `NaN` in Power House mode. See [the full Power House and heating-curve path](verwarmingsregeling.md).

Power House stability guards in supervisory:

- short start confirmation before a new Power House heating request may leave idle
- dynamic low-load thresholds from performance map level-1 thermal power (`pmin/off/on`)
- last-known-good dynamic thresholds across short telemetry dropouts
- internal fallback low-load OFF/ON thresholds when dynamic input is unavailable
- low-load heat-request latch (OFF/ON hysteresis on `P_req`)
- temporary CM2 re-entry block after CM2 idle-exit trip
- CM2 startup-grace and high-load guard on idle-exit path
- shared water-temperature limiter on effective `P_req` using `water_supply_temp_selected`
- per-compressor minimum runtime once a compressor has started (user-tunable, lower bound `300 s`)

### Water Temperature Control mode

Uses:

- heating-curve interpolation to derive supply target
- PID climate loop to track supply temperature
- PID output mapped to demand `0..20`
- coarse curve phase (`HEAT`/`COAST`/`OFF`) plus detailed operating regime (`RECOVERY`/`MAINTAIN`)

When PID SP/PV is invalid, demand falls back to 0 and integral is reset.

Heating-curve stability guards around zero-demand edge:

- profile-based outside-temperature smoothing and target quantization
- start/stop gating with OFF-confirmation and low-PID requirement
- near-target `COAST` phase and low-load operating regime (instead of immediate drop to `0`)
- room-temperature coupling trims supply target when room drifts warm
- target clamp at `Maximum water temperature`
- explicit per-HP slew-rate limiting with slower up and faster down behavior
- in heating-curve mode: single-HP-first allocation with dual-enable hysteresis and sequential HP step changes

## 6. Thermal Request Control Mechanics

`oq_thermal_request_control.yaml` schedules `oq_thermal_request_runtime.h`.
The runtime selects an explicit manual-service, inactive or strategy path. It
combines demand/cap diagnostics, per-HP startup inhibition, strategy request
selection, frequency constraints and minimum-runtime stop handling. Automatic
heating is allowed in CM2/CM3 and automatic cooling in CM5; CM4 requests zero
automatic HP output. Manual HP service has its own guarded ownership path.

`oq_thermal_actuator_runtime.h` owns the final guards, mode/level writes,
write-on-change behavior and application bookkeeping. Requests alone do not
confirm physical execution. See [Koelregeling](koelregeling.md) for cooling
dispatch, limiter and restart semantics.

Power House uses `Power House demand rise time` as its single upward rate limiter. A validated room-demand or
thermostat-raise first start may temporarily request the lowest viable capacity; normal watt regulation resumes after
the compressor starts.

For both heating strategies, the 30 s CM1 preflow window starts with the first heating request and overlaps
flow establishment, Power House demand confirmation and the cold-start water check. Once flow is sufficient,
each online ODU receives a targeted read of holding register `2134` (water outlet temperature), using the existing
sensor filters and calibration. One persistent reader per HP permits at most one pending request and retries
at most once per 10 s. Flow loss, cancelled demand, OTA pause or service control cancels pending probe ownership;
callbacks for those detached requests cannot refresh a later circulation session. Normal polling remains unchanged.

An expired preflow window stays in CM1 until fresh water samples, flow and the other start guards permit CM2;
it does not start another 30 s window. No compressor is released solely because a read was queued or preflow
elapsed. The per-HP 240 s minimum-off gate and the Heating Curve 5/8/10-minute water re-entry blocks still apply.

Power House duo request selection works in simple steps:

- compare the best valid single-HP and dual-HP candidates separately
- prefer the topology with the lower electrical input by default
- allow a less-efficient topology only when it has a clear heat-match advantage
- keep the current combination unless a switch gives clear heat or power benefit
- after a recent single<->duo change, keep the current topology a bit longer if the alternative gives only a small advantage
- if two single-HP options are equally good, choose the runtime lead HP
- defrost derating now follows the real `4-Way valve` phase, and extra compensation is only added if the chosen combination would otherwise still underdeliver

## 7. Flow Control Mechanics

Flow control execution priority:

1. CM0 early return
2. autotune override (CM100 commissioning task only)
3. manual/frost fixed iPWM
4. AUTO PI path

Key behaviors:

- startup hold phase with integrator freeze
- setpoint ramping
- asymmetric action limits
- validity-based failsafe (`iPWM=850`)
- automatic selection between the normal flow setpoint and the cooling flow setpoint in CM5
- separate stable-flow tracking for normal and cooling `last_good_pwm`

## 8. Safety Model

Safety is distributed but coordinated:

- flow safety and CM gating in supervisory
- incident debounce prevents a short communication dip from stopping a running HP or triggering CM4
- confirmed HP faults can block a new start, request a stop and mark only the affected HP unavailable
- Duo fallback requires that no HP remains available and that every unavailable HP has an explicitly allowed fallback cause
- CM4 entry requires confirmed HP stop plus valid flow, supply temperature, boiler permission and temperature guards
- automatic compressor requests gated to CM2/CM3 for heating and CM5 for cooling; manual service has separate guarded ownership
- shared water-temperature limiter/trip across strategy manager, thermal request control, and boiler control
- conservative fallback on invalid numeric inputs

CM3 is normal boiler assistance; CM4 is boiler-only fault fallback.
Changing between those roles must not toggle the physical relay or the
OpenTherm CH-enable output while the output safety guards remain unchanged.

### 8.1 Transport-neutral command, target-fulfilling output

The boiler command from `oq_boiler_dispatch` is transport-neutral: it carries
`demand_present`, `heat_request`, `requested_power_w`, `target_temperature_c`,
`source` and `updated_at_ms`. Power House, Heating Curve, cold start and the
optional defrost assist may request heat and a target; CM4 fallback and CM100
commissioning keep their own on/off semantics.

The optional defrost assist (`Boiler support during defrost`, off by default) is
its own permission, independent of `Boiler assist enabled`. It is supervisory
policy in `includes/control/oq_boiler_defrost_assist_logic.h`. The
supervisory observes the defrost, promotes CM2 to CM3 for that cycle and hands
the dispatcher only the ownership and the target to hold: the supply
temperature from just before the defrost plus `oq_boiler_defrost_assist_margin_c`.
The dispatcher caps it below the water-limit soft band
(`supply_hold_target_ceiling`), so the assist cannot throttle the heat pumps. The boiler chain itself still has
no defrost observation. A target alone does not make a heat source fire:
every boiler starts below its own offset under the setpoint. Where the
transport reports the flame (OpenTherm), the session therefore confirms it.
The supervisory passes the policy whether fresh feedback exists, whether
the boiler chain has applied the command, whether the source fires for
heating (a domestic-hot-water flame does not count) and the boiler water
temperature. A flame that already burned before the session's command was
applied (normal assist handing CM3 over) does not count until it has gone
out once. While an applied command is not followed by a flame, the
policy raises the target by `oq_boiler_defrost_assist_raise_step_c` after
`_ignition_wait_s` and then every `_raise_interval_s`, by `_raise_max_c` in
total at most and never above the ceiling. At that bound the session stays
active with the raised target until it ends normally. After an interruption
of the applied command, the feedback or by hot water, the source gets
`_ignition_wait_s` again. An OpenTherm fault indication
counts as no feedback. After a confirmed flame it raises once more at most, and only if
the flame stays away for `_flame_loss_confirm_s` with the boiler water
below the target. The raise ends with the session. Without feedback (R1 or
stale status) the target stays the reference plus margin. The session bypasses the normal CM2/CM3 timers and
carries its own anti-cycling (`oq_boiler_defrost_assist_confirm_s`,
`_min_run_s`, `_release_s`, `_rearm_s`). The release time also carries one
session across a short gap between two outdoor units that defrost one after
the other. There is one session per defrost report, bounded by
`oq_boiler_defrost_assist_max_s`, and it needs a real system supply
measurement (not the heat-pump outlet fallback). The reference is never
learned while the boiler may be heating (CM3, CM4 or an active boiler output)
or within `oq_boiler_defrost_assist_reference_settle_s` after it, so boiler
heat from normal assist or an earlier session cannot lift the next target. A CM3 that normal assist
already owns is left untouched; a defrost-owned CM3 always returns to CM2 and
never continues as normal assist.

`oq_boiler_runtime` owns validation, safety and transport. The selected
transport decides how the requested target is realised:

- OpenTherm transmits `CH enable` plus the target as TSet and lets the boiler
  modulate.
- R1 has no target channel, so `oq_boiler::evaluate_relay_target` in
  `includes/boiler/oq_boiler_relay_target_logic.h` regulates the binary output
  around that same target with a Schmitt trigger. `RelayTargetConfig` holds the
  isolated policy (`oq_boiler_relay_target_start_delta_c`,
  `oq_boiler_relay_target_stop_delta_c`); both must be positive with the start
  delta strictly above the stop delta, otherwise the band collapses and the
  relay would toggle around a single temperature.

A satisfied target is a normal end of the heat request, so it resolves in this
order: safety, ownership, target control, anti-cycling, then the output. A
configured minimum on-time therefore still holds the relay, while a safety trip,
a lost ownership or an unavailable target control withdraws heat immediately.
The last one deliberately bypasses the minimum on-time: a target control that
cannot judge the request, because the measurement or the hysteresis policy is
unusable, must never keep an energised burner. That matches OpenTherm, where an
invalid TSet forces CH off immediately. Such a command is a real blockade, so it
reports `BLOCK_TARGET_INVALID` with `ControllerDecision::blocked` true.

An off relay inside the band is not a satisfied target. With the relay off and
the supply strictly between the two thresholds the relay stays off because the
supply is not yet low enough to start it, while the requested target can still be
up to `start_delta_c` below the supply. That is `RELAY_TARGET_HOLD_OFF` /
`BLOCK_TARGET_HOLD_OFF`, not `RELAY_TARGET_SATISFIED`, so a later analysis can
tell a genuinely reached target apart from a relay that is only held off inside
the band. Both are normal control stops: neither is a fault and neither is a
blocked boiler.

`ControllerDecision::blocked` is deliberately false for a satisfied target and
for a held-off relay, and the runtime must use that verdict rather than
recomputing "blocked" from the output state. Otherwise a normal control stop
would reappear as a `decision_blocked` event and as a "Boiler blocked" log line.
For the same reason the web status model treats both reasons as idle rather than
blocked.

A heat request with an invalid target is refused for both transports. The
`target_valid` guard covers a command that needs a target over OpenTherm and a
command that R1 target control regulates around, so R1 reuses the existing
`<= 90 C` and `> 0 C` validation instead of a second bound, and also withdraws
heat immediately.

Defrost is not a second heating strategy. `oq_supervisory_state_logic` and the
boiler dispatch contain no defrost input, so an active defrost cannot promote
CM2 to CM3 or start the boiler on its own; that stays with the normal deficit,
HP-saturation and cold-start paths.

## 9. Hardware Profiles and Pin Strategy

The Heatpump Controller Q-edition profile is defined in `openquatt/profiles/heatpump_controller_q.yaml`.

This entrypoint owns the pin/capability map and Q release-manifest templates.
Its modules are grouped under `openquatt/profiles/heatpump_controller_q/`: local
PT1000/flow sensors, hardware revision and status LEDs.
The hardware-revision C++ helper lives under `openquatt/includes/hardware/`
and is included through the shared header directory. Headers from that
directory must not also be listed individually in `esphome.includes`; ESPHome
would create a second flat copy whose `#pragma once` recognition can depend on mtime.

Shared non-hardware constants are in `openquatt/oq_substitutions_common.yaml`.

Compile-time profile selection is done by choosing a `Single` or `Duo` matrix entrypoint from `build_targets.yaml`. The Q-edition chooses Wi-Fi or Ethernet at runtime.
OpenTherm thermostat support is part of the Heatpump Controller Q profile.

### 9.1 Memory and flash expectations

All active hardware profiles configure PSRAM with `ignore_not_found: false`. OpenQuatt therefore treats PSRAM as required hardware for supported profiles, not as an optional acceleration path. Missing PSRAM should surface as a hardware or profile mismatch instead of silently degrading Trends and LogHistory behavior.

#### Runtime heap discipline

PSRAM capacity does not replace internal DRAM headroom. Wi-Fi, lwIP, TLS, ESP-MQTT, DMA and several FreeRTOS operations still require internal memory, sometimes as one contiguous allocation. Large long-lived state, histories, payloads and response scratch buffers should therefore use explicit PSRAM ownership where their execution context permits it. ISR/DMA data, cache-disabled paths and platform-restricted network task stacks must remain in compatible internal memory.

Heap diagnostics have distinct meanings:

- current internal free heap describes one moment;
- minimum internal free heap is the cumulative low watermark since boot;
- largest internal free block shows whether a contiguous allocation can still succeed;
- fragmentation is derived from the gap between total free internal heap and that largest block;
- task-stack high-watermarks show the unused stack at the worst observed point.

A low minimum watermark is not by itself a leak, but it proves that the firmware entered that allocation state at least once. Static linker RAM totals also cannot reveal transient task stacks, TLS buffers or overlapping network allocations.

Memory-sensitive changes require a baseline/candidate comparison with verified full application restarts, comparable startup conditions and realistic combined load. Follow the [HIL restart guidance](hil-testing.md#herstarten-bij-geheugenmetingen) for restart evidence and physical power-on requirements. Measurements should cover the applicable HA, web, API, MQTT, Modbus, OpenTherm and OTA/flash paths without aggressive polling that distorts the heap. After a temporary operation, current heap and largest-block values should recover without a continuing downward trend.

OpenQuatt treats allocation failures, unexplained regressions or a minimum/largest-block result without measured margin for the worst simultaneous allocation as release-blocking. Healthy HIL baselines should be maintained per hardware profile and converted into explicit profile budgets; one global heap number is not sufficient. Prefer targeted PSRAM placement, bounded reusable buffers and persistent workers over a global malloc-threshold change. When strict PSRAM allocation fails, the feature must degrade explicitly and safety-relevant control must fail closed.

Persistent histories use separate, sector-aligned regions inside `openquatt_data`. The shared layout is defined in
`components/openquatt_common/OpenQuattFlashLayout.h` so one archive cannot silently grow into another:

| Archive | Maximum reserved space | Contents |
|---|---:|---|
| Trends | 360 KiB | 720 hourly blocks, up to 30 days |
| Energy day totals | 1024 KiB | Long-term daily records |
| Energy hour detail | 368 KiB | Up to 365 retained day records |
| Decision log | 128 KiB | Up to 5120 exact events, limited to 7 days |
| Crash telemetry | 8 KiB | Two alternating crash records |
| Passive house-learning journal | 16 KiB | Two 8 KiB A/B journal slots |
| Settings change log | 12 KiB | Three-sector ring of 80-byte records; at least the newest 100 changes |

The decision log keeps exact events in PSRAM and normally writes new records to flash in hourly batches.
Safety-relevant incident, HP-availability, mode and fallback transitions request an earlier coalesced flash write.
Each compact flash
record is 24 bytes and retains its timestamp, type, source, reason, mode, transition values and duration. The smallest
`openquatt_data` partition is 1920 KiB; all maximum archive regions together use 1916 KiB and therefore leave 4 KiB
unassigned. The 16 MB table leaves 4100 KiB unassigned. Each region is checked at compile time against the
smallest partition and at runtime against the partition actually present.

The settings change log is fed by the web UI: after a setting is written, the browser posts the label and the old and
new display value to `/openquatt/change-log` (authenticated, same-origin and CSRF-checked). The HTTP task validates
the UTF-8 text (label, from and to share 65 bytes), keeps the entry in a strict-PSRAM ring and queues it; only the main
loop writes flash, one record per loop iteration. A sector is erased only when it becomes the new head, and any
failed or unverified write disables persistence until reboot while the RAM copy keeps working. A rate limit of 20
entries plus one every 30 seconds bounds flash wear from a misbehaving client.


## 10. UI and Observability Organization

The OpenQuatt SPA owns the layout of built-in entities. Built-in packages deliberately do not attach ESPHome
`sorting_group_id` or `sorting_weight` metadata: ESPHome stores one dynamic map entry for every expanded entity
assignment, while the OpenQuatt SPA does not consume that metadata.

`oq_webserver.yaml` therefore defines no ESPHome sorting groups. The OpenQuatt web app is the only browser interface. The ESPHome webserver and
its REST and event endpoints remain available. Home Assistant entity mapping is unaffected.

## 11. Engineering Notes

- Keep ownership boundaries intact when refactoring.
- Preserve entity IDs unless migration is documented.
- Keep loop intervals and hysteresis semantics stable unless retuning intentionally.
- Always run config + compile validation after structural changes.
