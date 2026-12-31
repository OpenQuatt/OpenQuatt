# OpenQuatt Cloud: ontwerp firmwarekant

Status: **in aanbouw**. Gebouwd: registreren, koppelcode, uitzetten, de lokale endpoints en de web-app-sectie (`components/openquatt_cloud`), en inchecken over HTTPS met de status (met installatie en details per warmtepomp), meldingen, een nieuw secret na koppelen en de historie op aanvraag. Dit beschrijft hoe de controller de optionele OpenQuatt Cloud gebruikt. Het protocol zelf staat in de cloudrepo (`docs/protocol.md`, contract v1); dit document legt vast hoe de firmware dat invult, wat er in de firmware al is en wat er nog moet komen.

## Uitgangspunten

- **Standaard uit.** Zonder keuze van de gebruiker in de lokale web-app doet de controller niets met de cloud: geen registratie, geen verbinding, geen extra taak of buffer.
- **De cloud regelt niets, op één uitzondering na.** De controller stuurt status, meldingen en historie op aanvraag. Het enige commando dat hij uitvoert, is `set_chill`: de modus en de doeltemperatuur van een Chill, en alleen als de lokale schakelaar **Besturing op afstand** aan staat (standaard uit). Zie [Commando's](#commandos).
- **Lokaal blijft leidend.** Valt de cloud weg, dan merkt de regeling niets. De cloudcode raakt de regel- en veiligheidsketen niet.
- **Zo min mogelijk naar buiten.** De cloud bewaart alleen de laatste status en open meldingen. Historie blijft op de controller en gaat alleen mee als de app erom vraagt.

## Onderdelen

| Onderdeel | Waar | Rol |
|---|---|---|
| `components/openquatt_cloud/` | nieuw | registratie, koppelcode, inchecken, status, meldingen, historie; eigen HTTP-endpoints |
| `openquatt/oq_cloud.yaml` | nieuw | wiring: web-auth, klok, pauzesensor, entiteiten die de status leveren, versie en profiel |
| `openquatt/packages/60_ui_runtime.yaml` | aanpassen | package opnemen |
| `OpenQuattIncidentManager` | kleine uitbreiding | alleen-lezen `current_incidents()`: de actuele meldingen met key, ernst en warmtepomp |
| `OpenQuattEnergyHistory`, `OpenQuattTrends` | kleine uitbreiding | publieke leesfuncties voor de historie |
| web-app: `features/cloud*.js`, `features/qr-code.js` | nieuw | sectie onder Instellingen › Toegang & Cloud |

Sjabloon is de e-mailfunctie (`feature/mail-meldingen`): eigen NVS-namespace, geen Home Assistant-entiteiten, eigen endpoints met authenticatie, same-origin en CSRF, een worker voor netwerkwerk, de gedeelde HTTPS-slot en pauze bij OTA. Voor TLS volgt de component de telemetrieclients (`crt_bundle_attach`, diagnose zonder credentials).

## Opslag

Eigen NVS-namespace `oq_cloud`, één record met vaste opbouw en `static_assert` op de grootte:

| Veld | Inhoud |
|---|---|
| `magic`, `version` | opmaakcontrole |
| `enabled` | cloud aan of uit |
| `remote_control` | besturing op afstand aan (1) of uit (0); dit was een gereserveerde byte die altijd 0 was, dus een ouder record leest als uit en de versie blijft 1 |
| `device_id` | UUID van de cloud (36 tekens) |
| `secret` | 48 tekens; nooit in status, log of back-up |
| `mqtt_host`, `mqtt_port` | uit de registratie; voor een eventuele latere MQTT-verbinding |

- De worker schrijft, en de hoofdlus als de worker niets doet (de schakelaar voor besturing op afstand), met controle na het schrijven (zoals weer en mail). Kopieën van het secret worden gewist met `mbedtls_platform_zeroize`.
- Het record komt in `scripts/check_nvs_budget.py` en de back-up van instellingen slaat het over.
- NVS is (nog) niet versleuteld, net als het MQTT- en web-wachtwoord. Fabrieksreset wist het record.
- De koppelcode staat alleen in RAM, met de vervaltijd als resterende seconden (de klok kan nog niet gesynchroniseerd zijn).

## Aanzetten, koppelen, uitzetten

1. De gebruiker zet de cloud aan in de web-app (`POST`, same-origin en CSRF). De worker registreert met `POST /api/v1/device/registration` (`firmware_version`, `hardware_profile`) en bewaart ID, secret en brokergegevens.
2. **Koppelcode.** De web-app vraagt een code met `POST /openquatt/cloud/pair`; de firmware haalt die bij de cloud (`POST /api/v1/device/pairing-code`, Basic) of geeft de code uit de registratie zolang die geldig is. **De code staat alleen in het antwoord op die POST, nooit in een GET.** De webserver stuurt op elk antwoord `Access-Control-Allow-Origin: *` en web-authenticatie staat standaard uit; een GET met de code zou elke website die de gebruiker bezoekt de code laten lezen, en daarmee de controller aan een vreemd account laten koppelen.
3. De web-app toont de code als tekst en als QR-code (`openquatt://pair?code=XXXX-XXXX`) met een aftelling, en een knop voor een nieuwe code.
4. **Nieuw secret na koppelen.** De cloud stuurt bij elke check-in `req` met `type: rotate_secret` tot de controller het nieuwe secret gebruikt. De worker schrijft het eerst naar NVS (met controle) en pas daarna gebruikt de mainloop het; vanaf de eerste check-in met het nieuwe secret werkt het oude niet meer.
5. **Uitzetten** wist de registratie: `DELETE /api/v1/device/registration` (Basic), daarna het record. Lukt het verwijderen bij de cloud niet (offline), dan wist de controller lokaal toch en meldt dat; de gebruiker kan de woning in de app ontkoppelen.

Zonder web-authenticatie kan iedereen in het lokale netwerk een koppelcode opvragen. Dat hoort bij "koppelen alleen met lokale toegang"; de sectie raadt aan web-authenticatie aan te zetten.

## HTTP-endpoints (lokaal)

Via `web_server_base::add_handler` (dus achter web-auth als die aanstaat), met de bekende volgorde: authenticatie, beschikbaarheid (503), voor schrijfacties same-origin en CSRF, een lease tegen gelijktijdige verzoeken (429). Statuscodes 202/403/429/503 via `send_http_status()`.

Schrijfacties en de koppelcode vragen bovendien dat de `Host`-header het IP-adres, een `.local`-naam of een naam zonder punt is (`host_header_allowed`). Een pagina van een ander domein die zijn DNS naar het adres van de controller laat wijzen (DNS rebinding), houdt zijn eigen domein in `Host` en komt daardoor niet bij de code, ook niet als web-authenticatie uitstaat. Wie de web-app via een eigen domeinnaam opent, krijgt de melding de controller via het IP-adres of `openquatt.local` te openen.

| Route | Doel |
|---|---|
| `GET /openquatt/cloud/status` | `enabled`, `state` (`off`, `registering`, `registered`, `unregistering`), `error`, `switching`, `remote_control` en `remote_switching` (besturing op afstand), `pair_pending`, `auth_enabled`, `host_allowed`, `csrf_token`, en ter diagnose `worker_stack_min` en `internal_block_min` (bytes, 0 tot de eerste job). Geen secret, geen koppelcode. |
| `POST /openquatt/cloud/save` | `enabled=0/1` |
| `POST /openquatt/cloud/remote` | `enabled=0/1`: besturing op afstand; `409` met `not_registered` zolang de cloud uit staat |
| `POST /openquatt/cloud/pair` | `fresh=0/1`; geeft `200` met `code` en `expires_in_s`, of `202` zolang de code nog opgehaald wordt (opnieuw posten), of `409` met een foutcode |

## Verbinding met de cloud

Alles loopt over HTTPS naar `cloud.openquatt.nl`, op de gedeelde HTTPS-taak (`components/openquatt_common/HttpsWorker.h`). Die taak heeft een interne stack van 6 KB, want de TLS-handshake draait erop, en voert ook het werk van weer, tarieven en de manifestcontrole uit. Een TLS-verbinding van de component bestaat alleen zolang hij de gedeelde HTTPS-slot heeft, zodat hij nooit samenvalt met OTA, manifestcontrole, weer of tarieven. De mainloop neemt de slot voordat hij een job start. Een job wacht nooit op de slot, want de houder ervan kan achter hem op dezelfde taak wachten. Alleen met netwerk, een geldige klok en zonder OTA- of servicepauze.

**Registreren, code, verwijderen** gebeuren zelden, elk op een eigen verbinding met `Connection: close`.

**Inchecken** (`POST /api/v1/device/check-in`, protocol in de cloudrepo):

- De mainloop bouwt de body in PSRAM: `fw`, de status (`state`) en antwoorden op verzoeken. De worker stuurt die met Basic-authenticatie en leest het antwoord: verzoeken en `next_check_in_s`.
- Elke 30 seconden, en elke 5 seconden zolang iemand in de app kijkt; de cloud bepaalt dat met `next_check_in_s` (begrensd op 5–300 s). Antwoorden op verzoeken gaan direct in een nieuwe check-in.
- De eerste check-in na het opstarten volgt na 20–60 s willekeurige wachttijd, zodat controllers die samen herstarten (stroomstoring) niet tegelijk komen. Na registreren na 2 s.
- Mislukt een check-in, dan volgt de volgende na 5 s, oplopend tot 5 minuten, met ±25 % spreiding. Bij `401` direct 5 minuten; de koppelknop registreert dan opnieuw.
- De TLS-sessie blijft open tussen check-ins (`Connection: keep-alive`), zodat er niet elke keer een handshake nodig is, en houdt zolang de HTTPS-slot vast. Alleen de worker heeft de sessie. Hij sluit hem en geeft de slot vrij bij OTA, servicepauze en afsluiten (die zetten `cancel_` en wekken de worker direct), zodra iemand anders de slot wil (een mislukte poging zet de vlag `wanted` op de slot; de worker kijkt elke 250 ms), vóór registreren, code of verwijderen, en na 90 s zonder check-in. Dat sluiten gebeurt nooit terwijl de mainloop een job klaarzet: beide nemen eerst `slot_gate_`, en wie die niet krijgt, probeert het later opnieuw. Weer en tarieven krijgen de slot dus bij hun volgende poging. De tarieven proberen het elke loop. Het weer probeert het na een bezette slot ook de eerstvolgende loop opnieuw, en niet pas bij de volgende poll (10 s): anders pakt een cloud die elke 5 s incheckt de slot steeds eerst terug. De check-in daarna maakt een nieuwe verbinding.
- Heeft de server een stille sessie gesloten, of komt er op een hergebruikte sessie binnen 8 s geen byte terug (een NAT die hem vergat), dan probeert de worker het één keer op een nieuwe verbinding. Na een gedeeltelijk antwoord niet: dan kan de cloud de check-in al verwerkt hebben.
- `rotate_secret`: zie hierboven. `history` krijgt de historie (zie hieronder); onbekende verzoeken krijgen `{"status":"error","reason":"unsupported"}`. Per check-in gaat hooguit één historie mee (ongeveer 2 KB); een volgende volgt in de check-in direct daarna.
- De web-app toont **Verbonden** zolang de laatste check-in gelukt is en niet ouder is dan 150 s (de cloud zegt na 120 s offline).

**MQTT** is niet nodig. Komt er later een broker, dan blijven de berichten dezelfde en verandert alleen het transport.

## Status (`state`)

De mainloop vult de status bij elke check-in in de PSRAM-opslag, met een lambda in `openquatt/oq_cloud.yaml` (`state`) die de velden invult en `true` teruggeeft. De status staat dus niet op de stack van de mainloop. Bronnen:

| Veld | Bron |
|---|---|
| `mode` | `oq_enabled` uit → `standby`; `oq_control_mode_code` 0/1 → `idle`, 2/3/4 → `heating` (of `defrost` zolang een warmtepomp ontdooit, zoals `isHeatPumpDefrosting` in de web-app), 5 → `cooling`, 98 → `frost_protection`, 100 → `standby` |
| `room_temp`, `room_setpoint` | `room_temp_selected`, `room_setpoint_selected` |
| `outside_temp` | `outside_temp_selected` |
| `supply_temp` | `water_supply_temp_selected` |
| `return_temp` | `hp1_water_in_temp` (er is geen systeemretour; de web-app doet hetzelfde) |
| `flow_lph` | `flow_rate_selected` |
| `power_el_w` | `oq_total_power_input` |
| `power_th_w` | `oq_total_heat_power`, bij koelen `oq_total_cooling_power` |
| `cop` | `oq_total_cop`, bij koelen `oq_total_eer`; NaN wordt `null` |
| `boiler_active` | `boiler_active` |
| `silent_active` | `oq_silent_active` (nieuw veld in het protocol) |
| `remote_control` | de schakelaar **Besturing op afstand**, door de component zelf ingevuld |
| `supply_target` | `oq_strategy_supply_target_temp_sensor` (aanvoerdoel van de strategie) |
| `power_demand_w` | `oq_strategy_requested_power_w_sensor` (gevraagd vermogen van de strategie) |
| `installation` | `topology` (`single`/`duo`, uit het aantal warmtepompen), `boiler` (`none` zonder `oq_aux_heat_source_present`, anders `relay` of `opentherm` volgens `oq_boiler_connection`), `cooling_enabled` (`cooling_enable_selected`), `strategy` (`power_house`/`heating_curve` uit `oq_heat_control_mode`), `connection` (`wifi`/`ethernet` uit `oq_connection_text`), `wifi_rssi_dbm` (`oq_wifi_signal`, alleen op wifi), `chill_support` (`oq_chill_support_enabled`). Geen IP-adres. |
| `chill_help` | waarom de warmtepomp draait terwijl er Chills actief zijn, uit `oq_chill_heat_pump_help` (*Chill warmtepomphulp*): `geen` → `none`, `alleen chill` → `chill_only`, `met huis` → `with_house` |
| `heat_pumps[]` | per HP: `running` (`get_outputs(i).running_confirmed`), `compressor_hz`, `defrost` (zoals de web-app), `power_el_w`, `power_th_w` / koelvermogen, en wat het technische schema in de web-app toont: `compressor_hz_demand`, `water_in_temp`, `water_out_temp`, `flow_lph`, `outside_temp`, `fan_rpm`, `condenser_pressure_bar` (persdruk), `evaporator_pressure_bar` (zuigdruk), `discharge_temp` (`gas_discharge_temp`), `suction_temp` (`gas_return_temp`), `inner_coil_temp`, `evaporator_coil_temp`, `eev_steps`, `four_way_valve`, `crankcase_heater`, `bottom_plate_heater` |
| `chills[]` | elke slot met een gekoppelde controller (`oq_chill_peer_id_N` niet leeg), ook als de Chill uit staat; `[]` zonder Chill. Per Chill: `slot` (1 of 2, het vaste adres voor commando's), `name` (`oq_chill_label_N`, `null` als leeg; alleen hele UTF-8-tekens, hooguit 24 bytes), `enabled`, `commissioned`, `link` (`oq_chill_link_state_N`: `unpaired`, `waiting`, `auth_failed`, `connecting`, `connected`, `disabled`), `mode` (wat OpenQuatt de Chill opdraagt, `oq_chill_cmd_mode_N`: `off`, `cooling`, `heating`), `running`, `manual_mode` (`oq_chill_manual_mode_N`: `auto`, `off`, `cool`, `heat`), `setpoint` (`oq_chill_setpoint_N`), `fan` (`oq_chill_fan_mode_N`: `low`, `normal`, `high`), `room_temp`, `humidity`, `water_in_temp`, `water_out_temp`, `flow_ok`, `fault`, `attention` en `attention_min` (waarom de Chill-controller de unit uit houdt of laat wachten, zoals de web-app: `none`, `unit_silent`, `unit_fault`, `unit_locked`, `frost_wait`, `frost_pause`, `unit_protection`, of `other` van een nieuwere controller; `null` zonder verse telemetrie), `water_tank` (`unknown`, `ok`, `half`, `full`, `missing`), `hookup_reversed`, `on_mode` (`oq_chill_last_mode_N`, wat "aan" kiest: `cool` of `heat`) en `blocked` (`oq_chill_blocked_N`, waarom OpenQuatt hem tegenhoudt: `none`, `not_commissioned`, `fault`, `water_too_warm`, `water_too_cold`, `water_unknown`). |
| `incidents_active` | aantal actieve meldingen in de lijst die dezelfde check-in meestuurt; `null` zolang de controller ze nog niet kent |

Een onbekende of ongeldige waarde wordt `null`. Een check-in met alleen de status is ongeveer 0,9 KB (Single) of 1,4 KB (Duo); een Chill voegt ongeveer 0,4 KB toe. Een drukke Duo-status met twee Chills is 2,3 KB, onder de 4 KB die de cloud per status aanneemt (hosttest); bij meer dan vier Chills moet die grens omhoog. De body-buffer is 8 KB (PSRAM), genoeg voor een Duo-status met twee Chills, een historie en een handvol meldingen (hosttest: 6,6 KB); past het niet, dan vallen achtereenvolgens de status, de lijst en de historie weg.

## Meldingen (`event`)

Gebouwd. De incidentmanager blijft ongemoeid op één alleen-lezen functie na: `current_incidents()` kopieert onder de bestaande snapshot-lock de actuele meldingen met key, ernst en warmtepomp. Actueel is bevestigd actief, of vergrendeld tot een bevestigde stroomcyclus van de buitenunit; statusmeldingen (zoals olie-retour) gaan niet mee, net als in de web-app. Een automatisch herstelde melding met alleen een historievergrendeling telt niet als actief. Zolang niet elke geconfigureerde warmtepomp zijn eerste twee volledige foutsnapshots heeft geleverd (of zijn verbinding kwijt is), geeft de functie `false`: een lege lijst zou dan alleen 'nog niet gelezen' betekenen, en de cloud zou na een herstart meldingen sluiten die nog actief zijn. De `incidents`-lambda in `openquatt/oq_cloud.yaml` zet ze om naar de lijst van de cloudcomponent.

Dezelfde lambda voegt daarna de installatieproblemen toe die de web-app in de kaart Installatiebewaking toont (`getInstallationMonitoringModel` in `core/installation-monitoring.js`), met `hp` `0`: de installatie als geheel. De voorwaarden zijn die van de web-app:

| Key | Ernst | Actief als |
|---|---|---|
| `installation.low_flow` | `critical` | `oq_lowflow_fault_active_bs` |
| `installation.pt1000_read_problem` | `critical` | `oq_pt1000_read_problem` |
| `installation.boiler_low_water_pressure` | `critical` | `oq_boiler_connection` is `OpenTherm`, `otb_link_available` en `otb_low_water_pressure` |
| `installation.supply_temp_fallback` | `warning` | `oq_water_supply_temp_fallback_active` |
| `installation.flow_mismatch` | `warning` | alleen Duo: `oq_flow_mismatch` |
| `installation.compressor_cycling_2h` | `warning` | `oq_compressor_cycling_warning_2h` |
| `installation.compressor_cycling_72h` | `warning` | `oq_compressor_cycling_warning_72h` |
| `installation.alternating_compressor_starts` | `warning` | alleen Duo: `oq_compressor_alternating_warning` |
| `installation.boiler_no_response` | `warning` | `oq_aux_heat_source_present` aan, `oq_boiler_connection` is `OpenTherm` en `otb_connection_state` is `ot_no_response` |
| `installation.boiler_link_lost` | `warning` | idem, met `ot_link_lost` |
| `installation.thermostat_link_problem` | `warning` | `oq_ot_slave_enabled` aan en `ot_link_problem` |
| `installation.thermostat_status_invalid` | `warning` | zonder `installation.thermostat_link_problem`: `heating_enable_source` of `cooling_enable_source` is `OT thermostat` en `ot_thermostat_status_valid` is uit |

Niet mee gaan de herinnering dat er eerder pendelen is vastgelegd (`compressorCyclingAlertLatched`) en de storingstekst per warmtepomp die de web-app toont als de incidentmanager niet bereikbaar is: die storingen komen al van de incidentmanager. Een binaire sensor zonder status telt als uit. De lambda voegt geen eigen wachttijd toe: elke overgang van een bron gaat als overgang naar de cloud. De bronnen hebben hun eigen filters en wachttijden, zoals `delayed_on: 15s` op de PT1000-sensor en 60 s lage flow voor `installation.low_flow`; de cloud stuurt per melding hooguit één pushmelding per 10 minuten. De lijst begint met de warmtepompmeldingen, daarna de kritieke installatieproblemen, dan de waarschuwingen en als laatste de Chill-problemen. Tegelijk actief kunnen er hooguit elf zijn (geen antwoord en verbinding kwijt sluiten elkaar uit, net als de twee thermostaatproblemen); met acht warmtepompmeldingen en hooguit drie problemen per Chill zijn dat er 25. Dat past in de lijst, die er net als de cloud 25 aankan, en in de body (hosttest).

Als laatste voegt de lambda de problemen van elke Chill toe, ook met `hp` `0`. Het slot staat in de key (`chill_1.…`, `chill_2.…`), want de cloud houdt per key één open melding bij. De keuze is die van de Chill-kaart in de web-app (`getChillTrouble` in `features/chill-trouble.js`, en de labels naast de naam) en staat in `add_chill_incidents` in `OpenQuattCloudPolicy.h` (hosttest):

| Key | Ernst | Actief als |
|---|---|---|
| `chill_N.no_contact` | `critical` | de verbinding is niet `connected` of `auth_failed`; blijft hij op `connecting` staan, dan is de Chill ook niet te gebruiken |
| `chill_N.pairing_mismatch` | `critical` | de verbinding is `auth_failed` |
| `chill_N.unit_silent` | `critical` | storing, met reden `unit_silent` |
| `chill_N.unit_fault` | `critical` | storing, met reden `unit_fault`, zonder reden of met een reden die de storing niet verklaart |
| `chill_N.unit_locked` | `critical` | storing, met reden `unit_locked` |
| `chill_N.frost_wait` | `warning` | storing, met reden `frost_wait`, korter dan 15 minuten |
| `chill_N.frost_wait_long` | `critical` | idem, vanaf 15 minuten |
| `chill_N.frost_pause` | `critical` | storing, met reden `frost_pause` |
| `chill_N.protection_long` | `warning` | geen storing, wel een commando om te koelen of verwarmen, en al 15 minuten `unit_protection` |
| `chill_N.water_tank_full` | `critical` | waterbak vol |
| `chill_N.water_tank_missing` | `warning` | waterbak ontbreekt |
| `chill_N.hookup_reversed` | `warning` | `oq_chill_hookup_reversed_N` |

- Wat op de kaart rood is, is `critical`. Een korte vorstwachttijd niet, want die lost zichzelf op, en een ontbrekende waterbak ook niet: die heeft iemand er zelf uit gehaald. Voor `water_tank_missing` stuurt de cloud toch een pushmelding, als waarschuwing. Dat is een uitzondering in de cloudrepo (`is_pushed` in `src/actions/telemetry.rs`); andere waarschuwingen pusht hij niet. Een lange wachttijd heeft een eigen key, omdat de cloud alleen bij een nieuwe melding pusht en niet als de ernst stijgt.
- Alleen een Chill die gekoppeld is, aan staat en in bedrijf is gesteld telt mee. Zet je hem uit, dan vervallen zijn meldingen meteen.
- Een probleem telt pas, en verdwijnt pas, als het aanhoudt: 5 minuten voor `no_contact`, `pairing_mismatch`, `water_tank_missing` en een storing waarvoor de controller geen reden doorgeeft (OpenChill vóór 0.4.8, dat een korte vorstbeveiliging zo meldt), 30 seconden voor de rest. De waterbak legen geeft zo geen melding. Een update van de Chill-controller of een korte wifi-storing geeft zo geen pushmelding, en de reden van een nieuwe storing is dan binnen. `hookup_reversed` heeft zijn eigen wachttijd van 10 minuten. Zonder verbinding blijft de laatste stand van de waterbak staan.
- Heeft OpenQuatt zelf geen netwerk, dan zegt een weggevallen verbinding niets over de Chill. De meldingen blijven dan zoals ze waren, en de wachttijden beginnen opnieuw zodra het netwerk terug is.
- Na een herstart geldt de lijst als onvolledig tot van elke Chill de eerste stand vaststaat: 30 seconden met verbinding, 5 minuten zonder verbinding of zonder waterbak, en hooguit 6 minuten als de verbinding blijft wisselen. Anders zou de cloud een probleem sluiten dat er nog is en het daarna opnieuw openen, met een tweede pushmelding. Wat bij het opstarten al actief is, gaat zolang als overgang mee, zodat een storing van een warmtepomp niet op een Chill wacht. `hookup_reversed` staat alleen in het werkgeheugen en sluit dus wel bij een herstart; het komt terug zodra de controle opnieuw is gelukt.

- De cloudcomponent vergelijkt die lijst elke seconde op de hoofdlus, zolang de controller geregistreerd is. Wat erbij komt of verdwijnt, gaat als overgang in een wachtrij van 16 in de PSRAM-opslag; is die vol, dan vervalt de oudste. De eerste vergelijking na een herstart legt alleen de beginstand vast; is de lijst dan nog onvolledig, dan gaat die beginstand als overgangen mee.
- Elke check-in stuurt de oudste vier overgangen als `incident`-event, met daarna de lijst van actuele meldingen als `incidents`-event. Met de lijst sluit en opent de cloud wat er tijdens een herstart, storing of volle wachtrij gemist is. Een lijst die niet volledig past (meer dan 25 meldingen) gaat niet mee. Is de check-in te groot, dan vallen achtereenvolgens de status, de lijst en de historie weg.
- Overgangen verdwijnen pas uit de wachtrij na een `200` op de check-in die ze droeg (op volgnummer, zodat nieuwe overgangen blijven staan), of na een andere `4xx` dan `401`/`429`, zodat een geweigerd bericht niet blijft terugkomen.
- Na een nieuwe overgang volgt de check-in binnen 3 seconden in plaats van na het normale interval, maar alleen als check-ins de cloud al bereiken: de gespreide eerste check-in na een herstart en de backoff na een mislukte check-in blijven staan. Staan er nog overgangen in de wachtrij, dan volgt de volgende check-in ook binnen 3 seconden.
- Ernst: INFO → `info`, WARNING → `warning`, FAULT → `critical`. De synthetische meldingen (1001–1005) zijn FAULT, dus `critical` (pushmelding in de app). Van de installatieproblemen zijn lage flow, het PT1000-leesprobleem en lage waterdruk van de ketel `critical`.
- `hp` is `1` of `2` voor meldingen van een warmtepomp, `0` voor een installatieprobleem (key `installation.…`) en voor een Chill (key `chill_N.…`). Dezelfde key op dezelfde warmtepomp telt één keer (niet-geclassificeerde ODU-bits delen `unclassified_odu_fault`).
- `incidents_active` in de status is het aantal meldingen in de lijst.
- Bericht: `{"v":1,"ts":…,"type":"incident","id":"<key>","severity":"…","hp":1,"state":"active|resolved"}` en `{"v":1,"ts":…,"type":"incidents","active":[{"id":"<key>","severity":"…","hp":1}]}`. Zonder geldige klok ontbreekt `ts`; de cloud gebruikt dan het ontvangstmoment.

## Historie (`req` type `history`)

De cloud bewaart geen historie; de controller bouwt hem bij een verzoek op de mainloop, in de tijdzone van de firmware (Europe/Amsterdam). De parameter `tz` van het verzoek telt niet mee.

| Weergave | Blokken | Bron op de controller |
|---|---|---|
| Dag | vermogen per 15 min, energie en COP per uur, vandaag vanaf lokale middernacht tot en met het lopende kwartier en uur (zoals de dag in de web-app) | uren: `openquatt_energy_history`; vermogen: `openquatt_trends` |
| Week | vermogen per 2 uur, energie per dag, COP per 6 uur, deze week van maandag 00:00 lokale tijd tot en met zondag (zoals de week in de web-app); de dagen die nog komen blijven leeg | idem |

- **Uren:** `OpenQuattEnergyHistory::visit_recent_hours` geeft eerst de nieuwste 32 dagrecords met uren uit flash (na een herstart staat alleen vandaag in de live uren), daarna de live uren uit de PSRAM-ring, die nieuwer zijn. Het beleid (`add_history_hour`) zet elk uur op zijn UTC-uur; een uur dat twee keer langskomt, telt één keer. Het slot op de uurstatus wordt niet afgewacht: is het bezet (import of wissen), dan krijgt het verzoek `history_unavailable`.
- **Vermogen:** `OpenQuattTrends::average_power` middelt de 5-minutenwaarden `input_w`/`output_w` per blok; een blok zonder metingen wordt `null`.
- **Energie:** elektrisch, warmte (warmtepomp) en ketel in kWh per blok; een uur zonder record telt als 0, want het protocol kent daar geen `null`. **COP:** warmte ÷ (elektrisch − koelen), `null` onder 10 Wh invoer.
- **Zomer- en wintertijd:** het herhaalde uur in oktober valt op één van de twee UTC-uren (het andere blijft leeg), het overgeslagen uur in maart bestaat niet. Een dag met 23 of 25 uur blijft één dag; de dag heeft dan 23 of 25 uren en tot 100 kwartieren.
- **Geen `mktime`:** ESPHome (2026.11) stelt op de controller geen `TZ` in, maar vervangt alleen `localtime_r` door eigen tijdzonecode. `mktime` leest lokale tijd daar als UTC, waardoor elk uur een uur te laat in de historie stond. Het beleid rekent lokale datum en uur daarom om met `localtime_r` (`local_hour_start`). De hosttest blokkeert `mktime`, zodat een nieuw gebruik niet compileert.
- Het antwoord volgt het compacte formaat uit het protocol (`start`, `step`, reeksen) en is voor een dag ongeveer 2 KB.

## Commando's

De cloud zet commando's in het antwoord op een check-in (`commands`, hooguit 4); de controller stuurt het resultaat direct in een nieuwe check-in (`command_results`). Er is één commando: `set_chill` met `slot` en een `mode` (`auto`, `off`, `on`, `cool`, `heat`), een `setpoint` of allebei.

- **Schakelaar.** `run_commands_` weigert alles met `remote_control_off` zolang **Besturing op afstand** uit staat. Alleen `POST /openquatt/cloud/remote` zet die aan, met dezelfde controles als de andere schrijfacties. Uit gaat hij langs dezelfde weg, en meteen als de cloud wordt uitgezet (`request_enabled`), ook als het afmelden nog moet wachten. De hoofdlus slaat hem op in het record zodra de worker niets doet (`apply_remote_control_`). Aanzetten geldt pas als het is opgeslagen. Uitzetten geldt meteen. Mislukt het opslaan, van aan of van uit, dan gaat de schakelaar uit en probeert de controller dat elke 10 seconden opnieuw op te slaan. Bij een nette herstart (`App.safe_reboot()`, ook na een update) slaat `teardown` een wachtend uit alsnog op. Bij stroomuitval, een crash of een geforceerde herstart (`App.reboot()`) in dat venster leest de controller de oude stand terug; tot het is opgeslagen meldt de status `remote_switching`. Een nieuwe registratie begint met de schakelaar uit.
- **Controle.** Eerst schakelaar, type, leesbaarheid en verlooptijd (`command_refusal`), daarna de installatie (`chill_command_refusal`): gekoppeld, ondersteuning en Chill aan, in bedrijf gesteld, en de temperatuur binnen het bereik en de stap van het number. Alles wordt gecontroleerd voordat er iets verandert, zodat een commando nooit half uitgevoerd wordt.
- **Uitvoering.** De lambda `chill_command` in `openquatt/oq_cloud.yaml` zet op de mainloop dezelfde select en hetzelfde number als de web-app (`oq_chill_manual_mode_N`, `oq_chill_setpoint_N`). De coördinatie met zijn vergrendelingen en watergrenzen blijft ongewijzigd. `on` telt alleen vanuit *uit* en kiest wat `oq_chill_last_mode_N` aanbiedt, zoals de knop op de Chill. Zo hangt "aan" niet af van een status die de app al even geleden kreeg.
- **Log.** Net als de bediening in de web-app staat een commando in het gewone log (`chill`), niet in de wijzigingslog.
- **Redenen:** `remote_control_off`, `unsupported`, `invalid`, `expired`, `unknown_chill`, `chill_off`, `not_commissioned`, `out_of_range`.
- **Geheugen.** De commando's staan in het antwoord (`CheckInReply`) en hooguit 8 resultaten in de PSRAM-opslag van de component, samen ongeveer 0,7 KB. Er komt geen taak of verbinding bij.

## Leren (`POST /api/v1/device/learning`)

Staat passief leren aan, dan krijgt de app wat de web-app onder Leren toont: de dagmetingen, de ingestelde en de geleerde woninglijn en de leerstatus. De cloud bewaart alleen de laatste versie.

- **Inhoud:** de ingestelde woninglijn (`house_cold_temp_c`, `house_zero_power_temp_c`, `house_rated_power_w`), het statusdocument van `/openquatt/learning/status` zonder de warmtevraagvergelijking (die heeft een eigen verlooptijd en is alleen voor de lokale web-app), en de export van `/openquatt/learning/export` zonder de diagnoseregels: alles tussen `kExportDiagnosticsPrefix` en `kExportDailyCollectionPrefix` valt weg. Zo is een upload hooguit ~26 KB in plaats van 42 KB, en verandert hij niet bij elke tick.
- **Wanneer:** één keer na het opstarten (of na registreren), als de vingerafdruk van de leerruntime verandert (`cloud_fingerprint()`: het aantal dagmetingen en de eindtijd van de laatste, het resultaat van de fit met de geleerde woninglijn, en of het leren aan staat en loopt), en verder elk uur, of elke 10 minuten zolang iemand meekijkt (de laatste check-in vroeg om terugkomen binnen 5 s). De vingerafdruk volgt bewust niet de actuele meting: die wisselt bij elke compressorstop of ketelronde. Wachtredenen in de status komen dus met de verversing mee. Nooit binnen 2 minuten na de vorige, zodat het nooit meer wordt dan de 30 per uur van de cloud. Een upload wacht op een check-in die nog moet; hij gaat alleen als check-ins de cloud bereiken.
- **Leren uit:** één keer `{"v":1,"enabled":false}`, ook na het opstarten, zodat de cloud vergeet wat hij nog had.
- **Fouten:** `https_busy` probeert het na 2 s opnieuw; andere fouten met een backoff van 1 minuut tot 1 uur met spreiding. Een `4xx` anders dan `401` en `429` telt als verstuurd, zodat dezelfde inhoud niet blijft terugkomen.
- **Uitvoering:** een vijfde job (`LEARNING`) op de check-insessie. De mainloop leest de provider hooguit elke 5 s, kopieert de documenten onder het slot van het leer-endpoint rechtstreeks in een eigen buffer (`copy_status_document`, `copy_export_document`) en knipt de diagnoseregels eruit; de worker leest die buffer alleen tijdens de job.

## Geheugen

De check-insessie is de eerste blijvende TLS-verbinding in de firmware. mbedTLS-buffers staan al in PSRAM (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`). Intern blijft:

- de stack van de gedeelde HTTPS-taak (6 KB plus taakbeheer, samen ~6,5 KB). Weer, tarieven en de manifestcontrole gebruiken dezelfde taak, dus de cloud voegt die alleen toe als geen van die al draait. Tot december 2026 had de cloud een eigen taak, net als het weer en de tarieven;
- de open sessie tussen check-ins: de esp-tls-context (`calloc`, 1,7 KB) en de socket met lwIP-buffers;
- het componentobject (~0,7 KB, statisch).

Met een eigen taak kostte de cloud op een Q Duo ~9,7 KB vrij intern geheugen (van 85,7 naar 76 KB). Minimaal vrij sinds de start was ~38–40 KB, grootste blok ~32 KB. Er is nog geen afgesproken budget. Daarom:

- Zonder cloud: geen sessie, geen socket, en de cloud start de gedeelde taak niet. Eenmaal gestart blijft de taak bestaan, ook na uitschakelen, tot een herstart.
- `socket.consume_sockets(1, "openquatt_cloud")`: hooguit één TLS-sessie tegelijk.
- Toestand en buffers in strikt PSRAM met een fail-closed pad: lukt de allocatie niet, dan blijft de cloud uit met een duidelijke reden. Het budget daarvoor is 24 KB (`static_assert` in `OpenQuattCloud.h`); sinds de Chills in de status staan is de body 8 KB.
- De buffer voor leeruploads is een aparte strikte PSRAM-buffer van 42,5 KB (`policy::kLearningBodyMax`: de status- en exportbuffers van het leer-endpoint plus de envelop). De mainloop reserveert hem bij de eerste leerupload van een registratie en geeft hem vrij bij uitschakelen; met de cloud uit kost hij dus niets. Lukt de reservering niet, dan werkt de cloud zonder leeruploads tot een nieuwe registratie. Intern geheugen en de stack van de gedeelde taak veranderen niet: de body gaat in delen uit PSRAM over dezelfde TLS-sessie.
- HIL-meting volgens CONTRIBUTING.md vóór een release: basislijn en kandidaat met dezelfde configuratie, cloud uit en aan, na een volledige herstart. Scenario's: opstarten en eerste check-in (stack-watermerk van de gedeelde taak, `worker_stack_min` in de status), een gesloten sessie vervangen, OTA met open sessie, weer of tarieven terwijl de sessie open is, check-ins elke 5 s (app open) tegelijk met gebruik van de web-app en Home Assistant, en later historieverzoeken. Zonder marge voor de zwaarste gelijktijdige allocatie gaat het niet mee in een release.
- Onafhankelijke review vóór publicatie (geheugen, gelijktijdigheid, levenscyclus).

## Web-app

Sectie **OpenQuatt Cloud** onder Instellingen › Toegang & Cloud (na Toegang & Beveiliging), als platte rijen in de sectiekaart, zonder kaarten in de kaart:

- schakelaar met uitleg wat er gedeeld wordt en een link naar de privacyverklaring;
- statusregel (uit, registreren, verbonden, geen verbinding met reden);
- met een Chill: **Besturing op afstand** toestaan of uitzetten;
- knop **App koppelen** met code, QR-code en aftelling, en **Nieuwe code**;
- melding als web-authenticatie uitstaat.

De QR-code komt van een kleine, eigen encoder in de bron (`features/qr-code.js`, SVG); er zijn geen runtime-afhankelijkheden en dat blijft zo. De inhoud past in QR-versie 3.

## Wijzigingen aan het protocol (cloudrepo)

- `state`: `silent_active`, `supply_target`, `power_demand_w`, `installation` en de details per warmtepomp toevoegen. Later `installation.chill_support`, `chill_help` en `chills[]`. Alleen nieuwe velden, dus contract v1 blijft gelden; de cloud bewaart en geeft de status ongewijzigd door.
- `event`: veld `hp`, en een bericht met de lijst actieve meldingen na verbinden. `hp` `0` met keys `installation.…` voor de installatieproblemen.
- App: installatiegegevens uit `state.installation` en de details per warmtepomp tonen.

## Open punten

- Of de check-insessie later ook de gebruiksstatistiek kan meenemen, zodat er maar één TLS-sessie is.
- Na een herstart komen de vorige dagen uit de 32 flashrecords met het hoogste volgnummer, niet de 32 recentste datums. Veel tussentijdse schrijfacties (OTA, nette herstart, handmatig opslaan) of een import van oude dagen kunnen recente dagen buiten dat venster duwen. Die dagen staan dan op 0 kWh tot er nieuwe dagen zijn geschreven. Oplossing: records op datum kiezen in `visit_recent_hours`.

## Stappen

1. Dit ontwerp.
2. Component met opslag, endpoints, registreren, code en uitzetten; YAML-wiring; NVS-budget; hosttests voor het beleid.
3. Web-app-sectie met QR-code, teksten, mock en tests.
4. Inchecken over HTTPS met open sessie, backoff, OTA-pauze en nieuw secret.
5. Status.
6. Meldingen: elke seconde vergelijken via `current_incidents()` en de installatieproblemen uit de web-app (`hp` 0), overgangen en de actuele lijst bij elke check-in (gebouwd).
7. Meer status: installatie, aanvoerdoel, gevraagd vermogen en de technische details per warmtepomp (gebouwd).
7. Historie via leesfuncties in energiehistorie en trends (gebouwd).
8. Gebruikersdocumentatie (`docs/cloud.md`, instellingen, privacy) (gebouwd).

Daarna HIL-meting en onafhankelijke review.
