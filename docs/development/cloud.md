# OpenQuatt Cloud: ontwerp firmwarekant

Status: **in aanbouw**. Gebouwd: registreren, koppelcode, uitzetten en de lokale endpoints (`components/openquatt_cloud`). Nog niet: web-app-sectie, MQTT, status, meldingen en historie. Dit beschrijft hoe de controller de optionele OpenQuatt Cloud gebruikt. Het protocol zelf staat in de cloudrepo (`docs/protocol.md`, contract v1); dit document legt vast hoe de firmware dat invult, wat er in de firmware al is en wat er nog moet komen.

## Uitgangspunten

- **Standaard uit.** Zonder keuze van de gebruiker in de lokale web-app doet de controller niets met de cloud: geen registratie, geen verbinding, geen extra taak of buffer.
- **De cloud regelt niets.** In deze fase stuurt de controller status, meldingen en historie op aanvraag. Hij abonneert zich niet op commando's (`cmd`); die volgen in fase 2 met een eigen review.
- **Lokaal blijft leidend.** Valt de cloud weg, dan merkt de regeling niets. De cloudcode raakt de regel- en veiligheidsketen niet.
- **Zo min mogelijk naar buiten.** De cloud bewaart alleen de laatste status en open meldingen. Historie blijft op de controller en gaat alleen mee als de app erom vraagt.

## Onderdelen

| Onderdeel | Waar | Rol |
|---|---|---|
| `components/openquatt_cloud/` | nieuw | registratie, koppelcode, MQTT-verbinding, status, meldingen, historie; eigen HTTP-endpoints |
| `openquatt/oq_cloud.yaml` | nieuw | wiring: web-auth, klok, pauzesensor, entiteiten die de status leveren, versie en profiel |
| `openquatt/packages/50_integrations.yaml` | aanpassen | package opnemen |
| `OpenQuattIncidentManager` | kleine uitbreiding | luisteraar voor start/einde van een incident met key en ernst |
| `OpenQuattEnergyHistory`, `OpenQuattTrends` | kleine uitbreiding | publieke leesfuncties voor de historie |
| web-app: `features/cloud*.js`, `features/qr-code.js` | nieuw | sectie onder Instellingen › Integraties |

Sjabloon is de e-mailfunctie (`feature/mail-meldingen`): eigen NVS-namespace, geen Home Assistant-entiteiten, eigen endpoints met authenticatie, same-origin en CSRF, een worker voor netwerkwerk, de gedeelde HTTPS-slot en pauze bij OTA. Voor de blijvende MQTT-verbinding volgt de component `openquatt_mqtt_config` (worker met generatieteller, abonneren vanuit de worker, binnenkomende data in vaste slots die de mainloop leest) en voor TLS de telemetrieclients (`crt_bundle_attach`, diagnose zonder credentials).

## Opslag

Eigen NVS-namespace `oq_cloud`, één record met vaste opbouw en `static_assert` op de grootte:

| Veld | Inhoud |
|---|---|
| `magic`, `version` | opmaakcontrole |
| `enabled` | cloud aan of uit |
| `device_id` | UUID van de cloud (36 tekens) |
| `secret` | 48 tekens; nooit in status, log of back-up |
| `mqtt_host`, `mqtt_port` | uit de registratie |

- Alleen de worker schrijft, met controle na het schrijven (zoals weer en mail). Kopieën van het secret worden gewist met `mbedtls_platform_zeroize`.
- Het record komt in `scripts/check_nvs_budget.py` en de back-up van instellingen slaat het over.
- NVS is (nog) niet versleuteld, net als het MQTT- en web-wachtwoord. Fabrieksreset wist het record.
- De koppelcode staat alleen in RAM, met de vervaltijd als resterende seconden (de klok kan nog niet gesynchroniseerd zijn).

## Aanzetten, koppelen, uitzetten

1. De gebruiker zet de cloud aan in de web-app (`POST`, same-origin en CSRF). De worker registreert met `POST /api/v1/device/registration` (`firmware_version`, `hardware_profile`) en bewaart ID, secret en brokergegevens.
2. **Koppelcode.** De web-app vraagt een code met `POST /openquatt/cloud/pair`; de firmware haalt die bij de cloud (`POST /api/v1/device/pairing-code`, Basic) of geeft de code uit de registratie zolang die geldig is. **De code staat alleen in het antwoord op die POST, nooit in een GET.** De webserver stuurt op elk antwoord `Access-Control-Allow-Origin: *` en web-authenticatie staat standaard uit; een GET met de code zou elke website die de gebruiker bezoekt de code laten lezen, en daarmee de controller aan een vreemd account laten koppelen.
3. De web-app toont de code als tekst en als QR-code (`openquatt://pair?code=XXXX-XXXX`) met een aftelling, en een knop voor een nieuwe code.
4. **Nieuw secret na koppelen.** De cloud stuurt `req` met `type: rotate_secret`. De worker bewaart het nieuwe secret en verbindt opnieuw; vanaf dan werkt alleen het nieuwe.
5. **Uitzetten** wist de registratie: `DELETE /api/v1/device/registration` (Basic), daarna het record. Lukt het verwijderen bij de cloud niet (offline), dan wist de controller lokaal toch en meldt dat; de gebruiker kan de woning in de app ontkoppelen.

Zonder web-authenticatie kan iedereen in het lokale netwerk een koppelcode opvragen. Dat hoort bij "koppelen alleen met lokale toegang"; de sectie raadt aan web-authenticatie aan te zetten.

## HTTP-endpoints (lokaal)

Via `web_server_base::add_handler` (dus achter web-auth als die aanstaat), met de bekende volgorde: authenticatie, beschikbaarheid (503), voor schrijfacties same-origin en CSRF, een lease tegen gelijktijdige verzoeken (429). Statuscodes 202/403/429/503 via `send_http_status()`.

Schrijfacties en de koppelcode vragen bovendien dat de `Host`-header het IP-adres, een `.local`-naam of een naam zonder punt is (`host_header_allowed`). Een pagina van een ander domein die zijn DNS naar het adres van de controller laat wijzen (DNS rebinding), houdt zijn eigen domein in `Host` en komt daardoor niet bij de code, ook niet als web-authenticatie uitstaat. Wie de web-app via een eigen domeinnaam opent, krijgt de melding de controller via het IP-adres of `openquatt.local` te openen.

| Route | Doel |
|---|---|
| `GET /openquatt/cloud/status` | `enabled`, `state` (`off`, `registering`, `registered`, `unregistering`), `error`, `switching`, `pair_pending`, `auth_enabled`, `host_allowed`, `csrf_token`. Geen secret, geen koppelcode. |
| `POST /openquatt/cloud/save` | `enabled=0/1` |
| `POST /openquatt/cloud/pair` | `fresh=0/1`; geeft `200` met `code` en `expires_in_s`, of `202` zolang de code nog opgehaald wordt (opnieuw posten), of `409` met een foutcode |

## Verbinding met de cloud

**HTTPS** (registreren, code, verwijderen) gebeurt zelden. Op een vaste worker met interne stack (de TLS-handshake blijft intern), met de gedeelde HTTPS-slot zodat het niet samenvalt met OTA, manifestcontrole, weer of tarieven. Alleen met een geldige klok.

**MQTT** loopt over één blijvende verbinding:

- MQTT 3.1.1 over TLS op poort 8883, met de volledige certificaatbundel (Let's Encrypt zit erin). MQTT 5 is niet nodig: het protocol gebruikt eigen `req`/`res`-topics. Zo blijft `CONFIG_MQTT_PROTOCOL_5` uit, dat ook de drie bestaande MQTT-clients zou raken.
- Client-ID en gebruikersnaam zijn het device-ID, wachtwoord het secret. Keepalive 60 s.
- Last Will op `online`: `{"v":1,"status":"offline"}`, QoS 1, retained. Na verbinden `{"v":1,"ts":…,"status":"online","fw":"…"}`, retained.
- Abonnement: alleen `oq/v1/{id}/req`, vanuit de worker na `CONNECTED`.
- Opnieuw verbinden met eigen backoff (`disable_auto_reconnect`): 5 s oplopend tot 5 minuten, met willekeurige spreiding. De eerste verbinding na het opstarten pas na stabiel netwerk, een geldige klok en 20–60 s willekeurige wachttijd.
- Bij OTA of `oq_runtime_polling_paused` sluit de worker de sessie, zodat de OTA-download het geheugen heeft. Daarna verbindt hij opnieuw.
- Levenscyclus volgens `openquatt_mqtt_config`: een vaste worker met PSRAM-stack, generatieteller op callbacks, nooit `init/start/stop/destroy` vanuit de mainloop, het stopbeleid zonder doorvallen naar `destroy`.
- Binnenkomende `req`-berichten gaan naar een vast PSRAM-slot; de mainloop verwerkt ze.

**Broker:** de cloud geeft host en poort mee bij de registratie. Het telemetrie-adres is al `mqtt.openquatt.nl` (nu poort 1883 zonder TLS, gedeeld account). Welke broker de cloud gebruikt, staat nog open (zie open punten).

## Status (`state`)

De mainloop bouwt het bericht in een PSRAM-buffer: bij een relevante wijziging, hooguit eens per 10 s, en minstens eens per 5 minuten. Bronnen:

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
| `heat_pumps[]` | per HP: `running` (`get_outputs(i).running_confirmed`), `compressor_hz`, `defrost` (zoals de web-app), `power_el_w`, `power_th_w` / koelvermogen |
| `incidents_active` | aantal meldingen dat de controller als actief aan de cloud gemeld heeft |
| `installation` (nieuw) | `topology`, `boiler` (`opentherm`, `relay` of `null` volgens `oq_aux_heat_source_present` en `oq_boiler_connection`), `cooling`, `strategy`, `connection` (`wifi`/`ethernet`), `rssi`. Geen IP-adres. |

Een onbekende of ongeldige waarde wordt `null`. Het bericht blijft onder 1 KB.

## Meldingen (`event`)

De incidentmanager heeft geen callbacks; overgangen ontstaan door elke seconde te vergelijken. Nodig: een luisteraar in `OpenQuattIncidentManager` die vanuit `publish_incident_transition_` en `publish_synthetic_transition_` de key (`definition.key`, bijvoorbeeld `ambient_temperature_frequency_limit` of `hp_link_loss`), de ernst, de warmtepomp en actief/opgelost doorgeeft. Alleen een extra aanroep; de bestaande logica verandert niet. De cloudcomponent zet overgangen in een begrensde wachtrij en verstuurt ze met QoS 1.

- Ernst: INFO → `info`, WARNING → `warning`, FAULT → `critical`. De synthetische meldingen (1001–1005) zijn FAULT, dus `critical` (pushmelding in de app).
- Bericht: `{"v":1,"ts":…,"type":"incident","id":"<key>","state":"active|resolved","severity":"…","hp":1}`. `hp` is nieuw in het protocol.
- Na elke (her)verbinding stuurt de controller de lijst actieve meldingen, zodat de cloud meldingen kan sluiten die tijdens een onderbreking voorbij zijn gegaan (nieuw berichttype in het protocol).

## Historie (`req` type `history`)

| Weergave | Bron op de controller |
|---|---|
| Energie per uur, laatste 24 uur (elektrisch, warmte, ketel) | `openquatt_energy_history`: uurrecords in de PSRAM-ring (168 uur) |
| Energie per dag, laatste 7 dagen | `openquatt_energy_history`: dagrecords plus vandaag |
| COP per uur / per 6 uur | berekend uit de uurrecords: warmte ÷ (elektrisch − koelen), zoals de web-app |
| Vermogen per 15 min (dag) en per 2 uur (week) | `openquatt_trends`: 5-minutenwaarden `input_w`/`output_w`, gemiddeld per blok |

Beide componenten hebben nu alleen een HTTP-endpoint. Nodig: publieke leesfuncties die op de mainloop draaien. Het antwoord volgt het compacte formaat uit het protocol (`start`, `step`, reeksen) en blijft rond 2 KB. De uurrecords zijn op lokale datum en uur gesleuteld (Europe/Amsterdam, vast in de firmware); de omzetting naar Unix-tijd volgt die tijdzone. Bij de wintertijdovergang zijn twee uren samengevoegd, bij de zomertijdovergang ontbreekt er een; het antwoord laat dat blok leeg.

Onbekende `req`-types krijgen `{"status":"error","reason":"unsupported"}`.

## Geheugen

Dit is de eerste blijvende TLS-verbinding in de firmware. mbedTLS-buffers staan al in PSRAM (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`), maar dit blijft intern zolang de cloud aanstaat:

- de stack van de esp-mqtt-taak (de telemetrie gebruikt 12 KB voor TLS; de kleinste werkende waarde meten);
- esp-mqtt-buffers en outbox (`malloc` tot 8 KB gaat intern); buffers klein houden, alleen het historieantwoord heeft meer nodig;
- de socket en lwIP-buffers.

Gemeten op Q Duo: minimaal ~40 KB vrij intern sinds de start, grootste blok ~32 KB. Er is nog geen afgesproken budget. Daarom:

- Zonder cloud: geen taak, geen buffer, geen socket. De workers starten bij de eerste keer aanzetten en blijven daarna bestaan.
- `socket.consume_sockets(2, "openquatt_cloud")` (HTTPS en MQTT kunnen samenvallen).
- Toestand en buffers in strikt PSRAM met een fail-closed pad: lukt de allocatie niet, dan blijft de cloud uit met een duidelijke reden.
- HIL-meting volgens CONTRIBUTING.md vóór een release: basislijn en kandidaat met dezelfde configuratie, cloud uit en aan, na een volledige herstart. Scenario's: opstarten en eerste verbinding, herverbinden, OTA met actieve verbinding, historieverzoek tegelijk met gebruik van de web-app en Home Assistant. Zonder marge voor de zwaarste gelijktijdige allocatie gaat het niet mee in een release.
- Onafhankelijke review vóór publicatie (geheugen, gelijktijdigheid, levenscyclus).

## Web-app

Sectie **OpenQuatt Cloud** onder Instellingen › Integraties (na MQTT), volgens het patroon van de MQTT- en e-mailsectie:

- schakelaar met uitleg wat er gedeeld wordt en een link naar de privacyverklaring;
- statusregel (uit, registreren, verbonden, geen verbinding met reden);
- knop **App koppelen** met code, QR-code en aftelling, en **Nieuwe code**;
- melding als web-authenticatie uitstaat.

De QR-code komt van een kleine, eigen encoder in de bron (`features/qr-code.js`, SVG); er zijn geen runtime-afhankelijkheden en dat blijft zo. De inhoud past in QR-versie 3.

## Wijzigingen aan het protocol (cloudrepo)

- `state`: `silent_active` en `installation` toevoegen.
- `event`: veld `hp`, en een bericht met de lijst actieve meldingen na verbinden.
- Hooks: als de broker gedeeld wordt met de telemetrie, antwoorden de hooks `ignore` voor het telemetrieaccount, zodat dat account alleen zijn eigen topics kan gebruiken en nooit bij `oq/v1/…`.
- App: installatiegegevens uit `state.installation` tonen.

## Open punten

- **Broker:** het bestaande `mqtt.openquatt.nl` hergebruiken (TLS op 8883 en per-controller-authenticatie via de cloudhooks toevoegen), of een EMQX-service op Ploi Cloud. De firmware maakt geen verschil: hij gebruikt host en poort uit de registratie.
- Kleinste werkende stack voor de esp-mqtt-taak met TLS.
- Of de MQTT-verbinding later ook de gebruiksstatistiek kan meenemen, zodat er maar één TLS-sessie is.

## Stappen

1. Dit ontwerp.
2. Component met opslag, endpoints, registreren, code en uitzetten; YAML-wiring; NVS-budget; hosttests voor het beleid.
3. Web-app-sectie met QR-code, teksten, mock en tests.
4. MQTT-verbinding met Last Will, backoff, OTA-pauze en nieuw secret.
5. Status.
6. Meldingen via de luisteraar in de incidentmanager.
7. Historie via leesfuncties in energiehistorie en trends.
8. Gebruikersdocumentatie (`docs/cloud.md`, instellingen, privacy).

Daarna HIL-meting en onafhankelijke review.
