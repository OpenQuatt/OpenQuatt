# Geheugenbelasting van bulkentity-requests

**Stand 10 december 2026.** Dit rapport hoort bij stap 3 (Bulkentities) van het geheugenplan. Het meet de tijdelijke en blijvende geheugenkosten van `POST /openquatt/entities` met `detail=state` en `detail=all`, van bodyontvangst tot en met de response. Het productiepad is gedragsmatig ongewijzigd; alle metingen komen uit een HIL-only meetbuild.

## Referentie en meetopstelling

| Onderdeel | Vastgelegd |
| --- | --- |
| Worktree | `OpenQuatt-worktrees/2026-12-09-entities-geheugen` |
| Branch | `codex/entities-geheugen-onderzoek` |
| Referentie | `origin/dev` `b981054329413e6574c0968f76fdfd4b753b6833`, OpenQuatt v0.64.0 |
| Auditbron | `b6595b038b3b2e46542b10900c4be21b7c34386f` |
| Controle auditcode | `git diff --stat b6595b0..b9810543 -- components/openquatt_entities components/web_server_base components/web_server` gaf geen wijzigingen. De geauditeerde code is op `dev` nog actueel. |
| Target | `configs/heatpump_controller_q/duo_hil.yaml` via `scripts/hil/configs/base_duo.yaml` |
| Meetbuild | `scripts/hil/configs/bulk_entities_memory_duo.yaml`, met `-DOPENQUATT_ENTITY_MEMORY_TRACE=1` |
| Firmware | config-hash `0xb3ab0750`, OTA-bin SHA-256 `7ac796801c2cb04fdd92eb33317389150658dbc8c004a3c8c13d7f8aa5a6340c` |
| Buildomvang | linker-RAM 206.667 B, flash 2.870.935 B |
| Toolchain | ESPHome 2026.11.1, ESP-IDF 5.5.6, Python 3.13.7, Node 25.8.2 (meetrunner; projectvereiste is Node 24) |
| Controller | fysieke HCQ-testcontroller `http://192.168.2.86`, profiel `heatpump_controller_q`, Wi-Fi |
| Resetpad | OTA-upload afgerond om 09:06:16 lokaal; meting 09:06:40–09:07:07; eerste boot na OTA voor alle runs |
| Herstel | OTA-artefact `f7e824f5` teruggezet; daarna `v0.64.0`, trace-endpoint afwezig, debugrecorder actief |

De firmwareidentiteit tijdens de reeks was `v0.64.0` met profiel `heatpump_controller_q`. De identiteitsread aan het begin meldde `uptime: unknown` omdat de uptime-tekstsensor nog niet gepubliceerd was. De reeks duurde 26,5 s en eindigde ruim vóór de firmwaremanifestcontrole na 300 s stabiele netwerktoegang.

Het gemeten artefact is gebouwd vóór een kleine, allocatie-neutrale opschoning van dezelfde instrumentatie (de parsevector kreeg een eigen scope en naam). De gecommitte bron bouwt naar `94774a6a…` met dezelfde RAM-voetafdruk (206.667 B) en 2.871.051 B flash; dat is niet opnieuw geflasht. De hash `7ac79680` geldt daarom alleen voor het bewaarde meetartefact.

De entity `Heap Free` en de traceprobe gebruiken niet exact dezelfde telwijze. De identiteitsread meldde 106.815 B vrij; de probe van het trace-endpoint, met `MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`, lag vlak vóór de runs op 77.319 B en daarna stabiel rond 75,6 KB. Alle delta's in dit rapport zijn binnen die traceprobe gemeten. Het grootste interne blok volgens de probe was steeds 31.744 B, gelijk aan de eerdere recorder-nulmeting.

### Instrumentatie

De meetbuild voegt alleen onder `OPENQUATT_ENTITY_MEMORY_TRACE` toe:

- een vast, statisch trace-record met tien fasemarkeringen: `handler_entry_post_body`, `handler_after_arg`, `write_entry`, `write_alloc_done`, `parse_done`, `payloads_done`, `missing_done`, `errors_done`, `response_flush_begin`, `response_done`;
- per fase de vrije interne heap, het cumulatieve interne minimum sinds boot, het grootste vrije interne blok en dezelfde drie waarden voor PSRAM;
- per entity-iteratie tellers voor pogingen, gevonden, ontbrekend en fout, plus bouw-/serialisatietijd, hoogste JSON-grootte en de hoogste interne daling binnen één entity;
- een HIL-only `GET /openquatt/hil/entities-memory`. `?reset=1` wapent alleen een volgende capture; de endpoint leest niets en muteert geen controllerinstellingen.

De capture start alleen bij een request met `oq_trace=1`. Achtergrondbulkrequests zonder dat token resetten of verlengen de capture niet. Zonder de macro zijn alle aanroepen no-ops en worden het trace-record en de endpoint niet gecompileerd. De productiebuild is apart gecontroleerd; zie [Productiecontrole](#productiecontrole).

De markering `handler_entry_post_body` ligt ná ontvangst en buffering door de webserver; de ruwe netwerkontvangst is niet apart te meten. De `arg`-markering meet de aanvraagdecodering en de extra `std::string`-kopie. Lookup (`find_entity_payload`) en JSON-opbouw delen dezelfde per-entity-lus; de tellers splitsen wel bouw en serialisatie, maar niet de lookup afzonderlijk.

## Methode

De runner `scripts/hil/run-bulk-entities-memory.mjs` leest eerst read-only de firmwareidentiteit en lost daarna de entitydefinities uit `openquatt/web/js/src/core/config.js` op via kleine preflightbatches. Op deze firmware werden 718 definities gevonden en 42 niet; de scenario's gebruiken alleen gevonden definities. De interne `HIL Test Profile` wordt in de meetoverlay toegevoegd.

Per run doet de runner achtereenvolgens: trace capture wapenen, 400 ms wachten, `POST /openquatt/entities` met `oq_trace=1`, 400 ms wachten en de trace lezen. Alle requests lopen serieel. Er zijn drie herhalingen per scenario en geen retries nodig; alle 27 runs waren de eerste poging.

| Scenario | detail | regels | bodytekens | Doel |
| --- | ---: | ---: | ---: | --- |
| `small-state` | state | 6 | 236 | Kleine batch over sensor, binary_sensor, text_sensor, switch, select en number |
| `small-all` | all | 6 | 236 | Zelfde batch met volledige metadata |
| `app-limit-state` | state | 20 | 889 | Gemengde batch tot de webapp-limiet van 900 bodytekens |
| `app-limit-all` | all | 20 | 889 | Zelfde batch met `detail=all` |
| `mixed-state` | state | 24 | 1.040 | App-limietbatch plus één duplicaatsleutel, twee onbekende sleutels en de interne HIL-entity |
| `mixed-all` | all | 24 | 1.040 | Zelfde mixed batch met `detail=all` |
| `server-large-state` | state | 66 | 3.351 | Grootste batch waarvan de URL-encoded body onder 3.800 tekens blijft (encoded 3.773) |
| `server-large-all` | all | 66 | 3.351 | Zelfde servergrensbatch met `detail=all` |
| `metadata-all` | all | 7 | 323 | Grote geldige metadataresponses van `update`, `select` en `text_sensor` |

Een run is alleen bruikbaar als het trace-record exact tien fasen in de verwachte volgorde bevat, `entities.attempts` gelijk is aan het aantal regels, `body_chars` gelijk is aan de gedecodeerde body, `detail` klopt, de responsekeys exact in requestvolgorde staan en `errors` leeg is. Alle 27 runs voldeden. De controle staat in `verification.txt` bij de ruwe data.

## Resultaten

### Interne kosten per fase

De onderstaande tabel gebruikt de mediaan van drie runs. `server+request` is de al aanwezige request/bodyopslag bij binnenkomst in de handler. `arg-kopie` is de extra `std::string`-kopie van de body. `parse intern` en `parse PSRAM` zijn de allocaties van `parse_entities`; `payload intern` is de netto daling tijdens de entity-/JSON-loop. De som is de fasedecompositie; die sluit bij de meeste scenario's exact aan op de gemeten daling ten opzichte van de probe.

### Tabel 1 - interne kosten per fase (mediaan van 3 runs, bytes)

| Scenario | detail | regels | bodytekens | server+request | arg-kopie | parse intern | parse PSRAM | payload intern | som | daling t.o.v. probe | loopminimum (mediaan / slechtste) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| small-state | state | 6 | 236 | 420 | 244 | 780 | 0 | 3.120 | 4.564 | 4.564 | 72.379 / 71.839 |
| small-all | all | 6 | 236 | 420 | 244 | 808 | 0 | 1.560 | 3.028 | 3.784 | 70.067 / 70.067 |
| app-limit-state | state | 20 | 889 | 1.204 | 900 | 3.040 | 0 | 3.120 | 8.264 | 8.264 | 66.391 / 66.379 |
| app-limit-all | all | 20 | 889 | 1.204 | 900 | 3.024 | 0 | 3.120 | 8.252 | 8.252 | 66.363 / 64.503 |
| mixed-state | state | 24 | 1.040 | 1.332 | 1.092 | 3.080 | 0 | 3.364 | 8.864 | 8.864 | 65.107 / 63.775 |
| mixed-all | all | 24 | 1.040 | 1.320 | 1.092 | 3.088 | 0 | 3.224 | 8.728 | 8.728 | 65.195 / 63.667 |
| server-large-state | state | 66 | 3.351 | 3.956 | 3.460 | 2.776 | 9.220 | 1.784 | 11.988 | 11.988 | 60.515 / 60.383 |
| server-large-all | all | 66 | 3.351 | 3.964 | 3.460 | 2.772 | 9.220 | 2.924 | 13.332 | 13.332 | 57.307 / 55.951 |
| metadata-all | all | 7 | 323 | 496 | 340 | 872 | 0 | 4.680 | 6.388 | 7.248 | 67.563 / 67.563 |

Toelichting:

- **Bodyontvangst is bij grote batches de grootste interne post.** Voor 66 regels kost de al aanwezige requestopslag 3.956 B en de extra `std::string`-kopie 3.460 B: samen 7.416 B, ruim boven de parse- en payloadkosten. Voor 20 regels is dat samen 2.104 B; voor 6 regels 664 B. De serveropslag schaalt met ongeveer 1,2–1,8× de bodygrootte, de extra kopie met vrijwel 1,0×.
- **De parser kost 0,8–3,1 KB intern.** Bij 20 regels blijft de parsevector volledig intern (circa 3,0 KB); bij 6 regels is dat 0,8 KB. Bij 66 regels daalt het interne deel naar 2,8 KB en verschijnt 9.220 B PSRAM. Dat PSRAM-deel komt bij `missing_done` volledig terug; de vector leeft dus tot het einde van de entity-loop en wordt daarna vrijgegeven.
- **De payloadloop is bij kleine batches de grootste post** (3.120 B netto voor 6 en 20 regels). Bij 66 regels is de netto daling kleiner (1.784–2.924 B), maar de mediane per-entity piek blijft 3,1–3,5 KB. Eén mixed-run mat 5.024 B; dat is een uitschieter, geen mediaan.
- **Het loopminimum ligt tot 6,5 KB onder de fasemarkeringen.** De vaste markeringen zien alleen de fasegrenzen; de per-entity bemonstering vangt binnen de payloadloop een diepere dip. Voor `server-large-all` is het verschil tussen het grenswaarde-minimum (62.311 B) en het loopminimum (57.307 B mediaan, 55.951 B slechtste) 5.004–6.360 B. De werkelijke kortste piek tussen twee samples blijft onbekend.
- **De som sluit aan op de gemeten daling**, behalve waar het dieptepunt van een run na de payloadfase valt (`small-all` en `metadata-all`). Daar is de som 756–860 B kleiner dan de daling ten opzichte van de probe. De fasedecompositie is dus een ondergrens voor die runs.
- **Herstel:** de probe bleef na de eerste runs rond 75,6 KB en de parsevector en JSON-buffer werden elke run vrijgegeven. Er is in deze reeks geen blijvende daling van de vrije interne heap zichtbaar.
- **Het cumulatieve interne minimum sinds boot bleef 39.828 B** in alle runs; het grootste vrije interne blok bleef 31.744 B. De 66-regelbatches verlaagden dus geen van beide watermerken. Het PSRAM-minimum sinds boot daalde in de reeks tot 4.980.132 B, maar dat is een series-brede watermerk met achtergrondactiviteit; de request zelf kost 5.640 B buffer plus maximaal 9.220 B parsevector.

### Tabel 2 - minima, PSRAM en responstijd

De wandtijd is de POST zoals gemeten in de tracebuild. Die bevat de bemonstering en is **niet** representatief voor de productielatentie. `build` en `serialize` komen uit de per-entity-tellers; `build` omvat ook de bemonstering.

| Scenario | detail | resp. bytes | wandtijd trace ms | spreiding ms | grenswaarde-min free | grootste blok min | PSRAM-buffer | max JSON/entity | build ms | serialize ms | flush ms | sampling ms/entity |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| small-state | state | 567 | 43,5 | 2,9 | 72.379 | 31.744 | 5.640 | 80 | 10,5 | 3,3 | 0,9 | 1,19 |
| small-all | all | 1.349 | 46,8 | 2,4 | 72.607 | 31.744 | 5.640 | 267 | 14,5 | 6,4 | 1,4 | 1,35 |
| app-limit-state | state | 2.134 | 80,3 | 3,6 | 68.127 | 31.744 | 5.640 | 134 | 39,0 | 14,5 | 1,2 | 1,23 |
| app-limit-all | all | 3.844 | 88,0 | 11,5 | 68.139 | 31.744 | 5.640 | 267 | 47,1 | 18,5 | 1,4 | 1,43 |
| mixed-state | state | 2.360 | 85,1 | 17,7 | 66.991 | 31.744 | 5.640 | 134 | 44,8 | 15,1 | 1,2 | 1,23 |
| mixed-all | all | 4.266 | 98,4 | 1,4 | 66.903 | 31.744 | 5.640 | 267 | 52,4 | 19,6 | 1,2 | 1,37 |
| server-large-state | state | 7.148 | 200,4 | 9,6 | 63.647 | 31.744 | 5.640 | 167 | 135,4 | 53,8 | 1,4 | 1,24 |
| server-large-all | all | 13.051 | 233,5 | 17,0 | 62.311 | 31.744 | 5.640 | 267 | 161,3 | 61,0 | 1,3 | 1,52 |
| metadata-all | all | 1.631 | 52,9 | 3,6 | 68.387 | 31.744 | 5.640 | 243 | 15,9 | 5,3 | 1,2 | 1,51 |

`detail=all` verdubbelt ongeveer de response (2,1–2,4×) en verhoogt de maximale JSON per entity van 80–167 B naar 267 B. De bodyontvangst en parse kosten evenveel als bij `state`; de serialisatietijd stijgt met 13–30% bij 20–66 regels en bijna verdubbelt bij de kleine batch. De responseflush blijft 0,9–1,4 ms en is nooit dominant.

De metadatarespons van 7 entities (`update`, vijf `select` en één `text_sensor`) gaf 1.631 B en 243 B maximale JSON. De netto payloaddaling was 4.680 B met een spread van 3.228 B. Die hoge spread valt binnen de payloadfase en niet in body of parser; waarschijnlijk spelen achtergrondallocaties of allocatorhergebruik mee. Deze post is daarom minder scherp dan de kleine en grote batches.

### Tabel 3 - faseverloop (mediaan, ms vanaf handlerstart)

De duur van `payloads_done` bevat de bemonstering en is alleen bruikbaar om fasen ten opzichte van elkaar te plaatsen, niet als echte verwerkingstijd.

**small-state**

| Fase | t (ms) | duur (ms) | interne free (B) | daling vorige fase (B) | PSRAM free (B) |
|---|---:|---:|---:|---:|---:|
| handler_entry_post_body | 0,01 | 0,01 | 76.531 | 0 | 5.074.264 |
| handler_after_arg | 0,61 | 0,61 | 76.287 | 244 | 5.074.264 |
| write_entry | 1,09 | 0,48 | 76.287 | 0 | 5.074.264 |
| write_alloc_done | 1,54 | 0,44 | 76.287 | 0 | 5.068.624 |
| parse_done | 2,31 | 0,78 | 75.499 | 780 | 5.068.624 |
| payloads_done | 15,51 | 13,20 | 72.379 | 3.120 | 5.068.624 |
| missing_done | 15,99 | 0,48 | 73.167 | -780 | 5.068.624 |
| errors_done | 16,38 | 0,39 | 73.167 | 0 | 5.068.624 |
| response_flush_begin | 16,77 | 0,40 | 73.167 | 0 | 5.068.624 |
| response_done | 17,72 | 0,93 | 73.151 | 20 | 5.068.624 |

**server-large-state**

| Fase | t (ms) | duur (ms) | interne free (B) | daling vorige fase (B) | PSRAM free (B) |
|---|---:|---:|---:|---:|---:|
| handler_entry_post_body | 0,01 | 0,01 | 71.675 | 0 | 4.996.304 |
| handler_after_arg | 1,05 | 1,05 | 68.215 | 3.460 | 4.996.304 |
| write_entry | 1,65 | 0,60 | 68.215 | 0 | 4.996.304 |
| write_alloc_done | 2,10 | 0,45 | 68.215 | 0 | 4.990.664 |
| parse_done | 4,96 | 2,85 | 65.435 | 2.776 | 4.981.444 |
| payloads_done | 170,41 | 165,47 | 63.647 | 1.784 | 4.981.444 |
| missing_done | 171,21 | 0,84 | 66.655 | -3.484 | 4.990.664 |
| errors_done | 171,61 | 0,40 | 66.655 | 0 | 4.990.664 |
| response_flush_begin | 172,01 | 0,40 | 66.655 | 0 | 4.990.664 |
| response_done | 173,39 | 1,42 | 65.095 | 1.560 | 4.990.664 |

Het faseverloop laat zien dat de vaste allocaties (JSON-buffer, chunkbuffer) in PSRAM terechtkomen, de parsevector bij 66 regels deels ook, en dat de vrijgave van de parsevector zichtbaar is als negatieve daling bij `missing_done`. De responseflush zelf is klein; de response wordt in chunks van 512 B verzonden.

## Contractcontrole

Alle 27 runs behielden:

- **volgorde:** de responsekeys zijn exact de requestkeys in dezelfde volgorde;
- **duplicaten:** de bewuste dubbele `heapFree` staat twee keer in de response, met dezelfde payload;
- **onbekende entities:** `unknownEntityAlpha` en `unknownEntityBeta` staan in `missing`, in requestvolgorde; `errors` blijft leeg;
- **interne entity:** `HIL Test Profile` wordt expliciet gevraagd en teruggegeven met waarde `bulk-entities-trace`;
- **metadata:** de `update`-/`select`-/`text_sensor`-respons bevat de verwachte velden en `option`-lijsten.

De controle over de opgeslagen responses staat in `measurements/2026-12-10T08-06-40-644Z/verification.txt`. De runner voert dezelfde controle nu ook live uit en weigert een run bij afwijking.

## Meetkwaliteit

- **Herhaling en interval.** Drie runs per scenario, 400 ms tussen reset, POST en trace-uitlezing. De hele reeks duurde 26,5 s, zodat alle runs dezelfde eerste boot na OTA en hetzelfde venster vóór de manifestcontrole deelden.
- **Spreiding.** De meeste interne dalingen hebben een spread van 0–0,4 KB. Uitzonderingen: `app-limit-all` 1,6 KB, `mixed-state` 1,7 KB, `server-large-all` 3,1 KB en `metadata-all` 3,2 KB. Het loopminimum varieert sterker (tot 6,5 KB onder de grenswaarde). Gebruik daarom de mediaan én het slechtste loopminimum, niet één run.
- **Bemonsteringsoverhead.** De per-entity-tellers meten `build_us` inclusief bemonstering en `serialize_us` daarbinnen. Het verschil is 1,19–1,52 ms per entity: circa 7–9 ms voor 6 regels en 82–100 ms voor 66 regels. Dat verklaart waarom de tracewandtijd (43–234 ms) veel hoger is dan een normale request. De exacte overhead is niet met een gecontroleerde A/B op dezelfde build gemeten; de wandtijd is daarom alleen indicatief.
- **Achtergrond en gedeelde controller.** De reeks eindigde vóór de firmwaremanifestcontrole na 300 s. Korte tijd daarna stond de gedeelde controller op een andere labbuild (`v0.64.0-lab.92040008-pr1059`) en was het trace-endpoint verdwenen. De timingpogingen uit dat venster zijn niet gebruikt, omdat niet aantoonbaar dezelfde build voor de trace- en niet-tracemetingen draaide. De restore naar `f7e824f5` is vóór die overname geverifieerd: `v0.64.0`, geen trace-endpoint, debugrecorder actief. De controller is daarna door de parallelle HIL-sessie overgenomen; die sessie is eigenaar van de huidige toestand.
- **Blinde vlekken.** De tien fasemarkeringen en vier metingen per entity zijn steekproeven. De kortste piek tussen twee metingen, de exacte grootste gelijktijdige allocatie, allocatiefouten en stack-watermerken zijn niet gemeten en blijven onbekend. Het grootste vrije blok is wel per markering vastgelegd en bleef 31.744 B.
- **Scope.** Alleen fysiek gemeten. De eerdere virtuele nulmeting is een apart profiel en is hier niet als vergelijking gebruikt.

## Conclusie en volgende kleine wijziging

Per fase, in volgorde van bewezen interne kosten:

1. **Requestontvangst.** Twee interne kopieën van de body kosten bij 66 regels samen 7,4 KB en bij de app-limiet 2,1 KB. De eerstvolgende kleine wijziging is het vermijden van de tweede kopie: lees de body uit de requestopslag en parse die direct, zonder `const std::string entities = request->arg("entities")`. Verwachte interne winst: ongeveer 3,5 KB bij 3,35 KB body en ongeveer 0,9 KB bij de app-limiet, zonder contractwijziging. Dit hoort in een aparte productie-PR.
2. **Parser.** De parser kost 0,8–3,1 KB intern en maakt per regel een tijdelijke substring. Bij 66 regels komt daar 9,2 KB PSRAM bij. Een vervolgstap is `reserve()` plus splitsen zonder per-regel-`substr`, met behoud van volgorde, duplicaten en `missing`. Dit is de logische tweede wijziging; de volledige parserrefactor blijft buiten deze PR.
3. **JsonBuilder en serialisatie.** De vaste 5.120 B-buffer en 512 B-chunkbuffer staan in PSRAM (5.640 B). De serialisatie per request is 3,3–61 ms en de mediane per-entity piek is 3,1–3,5 KB. De builder is voor het interne geheugen niet de grootste post; hergebruik of direct schrijven naar de chunkwriter levert vooral tijdwinst en kan later apart worden onderzocht.
4. **Response verzenden.** De flush is 0,9–1,4 ms en niet dominant. Hier is geen wijziging nodig.

De vergelijking parser versus `JsonBuilder` versus requestontvangst is daarmee: bij kleine batches domineert de payloadloop (circa 3,1 KB), bij de app-limiet zijn requestontvangst en parser samen ongeveer 5,1 KB en de payload 3,1 KB, en bij de 66-regelbatch domineert requestontvangst (7,4 KB) vóór parser (2,8 KB intern plus 9,2 KB PSRAM). De responseflush is in alle gevallen klein.

## Relatie tot de nulmeting

De fysieke nulmeting op `f7e824f5` vond in rust een mediaan minimum van 75.879 B, tijdens de webbelasting 70.139 B, met 6.684 B spread, een cumulatief minimum van 39.828 B en een grootste blok van 31.744 B. Deze reeks gebruikt een andere firmware en een andere belasting (6–66 entities in plaats van drie per batch), dus de waarden zijn alleen context:

- de app-limietbatch van 20 entities komt met 68,1 KB ongeveer 2 KB onder het eerdere webminimum;
- de 66-regelbatch komt met 63,6/62,3 KB (grenswaarde) en 60,5/57,3 KB (loopminimum) ongeveer 6,5–12,8 KB onder dat eerdere webminimum.

Dat is een indicatie van de orde van grootte, geen regressieconclusie. De virtuele nulmeting (circa 106,8 KB in rust en 104,6 KB onder web belasting) hoort bij het emulatorprofiel en is hier niet gemengd met de fysieke cijfers.

## Beperkingen

- Eén fysieke controller, één boot, drie herhalingen per scenario; geen onafhankelijke herstartreeks.
- De wandtijd is door de tracebemonstering opgeblazen en niet als productielatentie bruikbaar.
- De exacte piek tussen samples, allocatiefouten en stack-marges zijn onbekend.
- De metadatarespons had een relatief grote spread; de netto payloaddaling van 4.680 B is minder hard dan de overige cijfers.
- Na de reeks is de gedeelde controller door een parallelle HIL-sessie naar een andere labbuild overgezet. De restore is vóór die overname geverifieerd, maar de controller is niet opnieuw aan deze sessie toegewezen.
- De productiecontrole is hieronder apart uitgevoerd; de meetbuild zelf is niet in productie gebruikt.

## Productiecontrole

De productieconfiguratie `configs/heatpump_controller_q/duo_hil.yaml` is zonder `OPENQUATT_ENTITY_MEMORY_TRACE` gecompileerd: config-hash `0xf9fa652e`, linker-RAM 206.027 B, flash 2.868.347 B, OTA-SHA-256 `553afd17…`. In de OTA-bin van die build komt de string `openquatt/hil/entities-memory` niet voor (`grep -c` gaf 0); in de meetbuild kwam die string wel voor. De trace-tak en de endpoint verdwijnen dus uit productie.

De meetbuild gebruikt 640 B meer statisch RAM (206.667 versus 206.027 B) en ongeveer 2,6 KB meer flash dan deze productiebuild. Dat verschil is de bovengrens van de instrumentatie plus de HIL-testentity; het zegt niets over de runtimeheap. De productiecontrole is een aparte build en reproduceert niet het eerdere restore-artefact `f7e824f5`, dat uit een andere HIL-overlay kwam.

## Herhalen

```bash
# Meetbuild bouwen met de project-pinned ESPHome 2026.11.1
.venv/bin/esphome compile scripts/hil/configs/bulk_entities_memory_duo.yaml

# Meten (controller moet de meetbuild draaien)
node scripts/hil/run-bulk-entities-memory.mjs \
  --controller http://192.168.2.86 \
  --repeats 3 --interval-ms 400 \
  --output-root .tmp/2026-12-09-entities-geheugen/measurements \
  --preflight-cache .tmp/2026-12-09-entities-geheugen/preflight.json
```

Ruwe data staat in `.tmp/2026-12-09-entities-geheugen/`:

- `measurements/2026-12-10T08-06-40-644Z/`: `plan.json`, `summary.json`, `runs/`, `responses/`, `traces/`, `verification.txt`;
- `preflight.json`: 718 gevonden en 42 ontbrekende definities;
- `measure-3.log`: runuitvoer;
- `flash-instrumented-2.log`, `flash-restore.log`: OTA-bewijs;
- `raw/pre-flash-identity.json`, `raw/post-restore-identity.json`: identiteit vóór en na;
- `artifacts/measured-0xb3ab0750-7ac79680.ota.bin`: gemeten artefact;
- `artifacts/rebuild3-instrumented.ota.bin`, `artifacts/production-compile3.ota.bin`: herhaal- en productiebuild na de opschoning;
- `rebuild3-instrumented.log`, `production-compile3.log`: bijbehorende compile-uitvoer;
- `timing-notrace-2.log`, `timing-trace-2.log`: onbruikbare nameting na de firmwarewissel, alleen als bewijs van de contaminatie bewaard.

De gebruikte runner en timingtool staan in `scripts/hil/run-bulk-entities-memory.mjs` en `scripts/hil/measure-bulk-entities-timing.mjs`. De timingtool hoort alleen op dezelfde meetbuild en binnen hetzelfde bootvenster te worden gebruikt; de hier uitgevoerde nameting voldeed daar niet aan.
