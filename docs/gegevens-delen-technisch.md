# Gegevens delen: technische naslag

Deze naslag beschrijft het uurbericht met gebruiksstatistieken. Zie [Gegevens delen en privacy](web-app/privacy.md) voor de gebruikerskeuzes. Crashrapporten en optionele prestatiemetingen zijn afzonderlijke berichten.

## Gebruiksstatistieken en privacy


Tijdens een nieuwe Quick Start staat delen standaard aan en verschijnt de opt-out vóór het afronden. De keuze wordt pas opgeslagen wanneer die stap werkelijk wordt geopend. Je kunt de keuze later wijzigen via **Instellingen → Gegevens delen → Gebruiksstatistieken**. Zolang Quick Start niet is afgerond, wordt niets verzonden. Daarna, of wanneer je delen later zelf aanzet, verstuurt OpenQuatt vrijwel direct en vervolgens ongeveer elk uur één klein bericht naar de centrale OpenQuatt-loggingserver.

Een ontbrekende telemetrykeuze geldt nooit als toestemming. Bestaande installaties starten na de introductie van deze functie daarom met delen uit, ook wanneer hun oude Quick Start-status ontbreekt. Als correctie op de eerste telemetryversie wordt de oude opslagindeling eenmalig naar uit gemigreerd; het willekeurige installatie-ID blijft behouden. Ook wie delen in die korte eerste versie bewust had aangezet, moet het daardoor eenmalig opnieuw inschakelen. Nieuwe installaties krijgen de standaard-aan opt-out alleen wanneer ze de gebruiksstatistiekenstap van Quick Start werkelijk openen.

Het bericht bevat uitsluitend:

- een willekeurig installatie-ID;
- de Unix-timestamp van de momentopname in seconden, of `null` zolang de klok nog niet is gesynchroniseerd;
- uptime;
- firmwareversie en releasekanaal;
- `odu_fw`: de uitgelezen ODU-firmwareversie per warmtepomp als string, bijvoorbeeld `["2.02", "2.01"]`;
- hardwareprofiel en, als beschikbaar, hardwarerevisie;
- `hardware_serial`: het serienummer van de Q-controllerprint binnen de batch (1–1023), of `null` bij waarde 0, ontbrekende programmering, een uitleesfout of een ander hardwareprofiel;
- `Single` of `Duo` en `Wi-Fi` of `Ethernet`;
- `quatt_hybrid_generation_config`: `v1`, `v1_5` of `v2` volgens de ingestelde Quatt Hybrid-versie;
- `water_supply_source`: `pt1000`, `ds18b20` of `home_assistant`; bij `Local` wordt de Q-specifieke keuze voor PT1000 of DS18B20 gebruikt, en op andere profielen is de lokale bron DS18B20;
- `flow_source_config`: `controller_local` of `outdoor_unit`, afgeleid uit de algemene en (bij Q) Q-specifieke flowselectie;
- `heating_strategy`: `power_house` of `heating_curve`;
- de gekozen regelbronnen in `room_temperature_source`, `room_setpoint_source`, `outside_temperature_source`, `heating_enable_source`, `cooling_enable_source`, `cooling_dew_point_source`, `external_heat_demand_source` en `heating_supply_target_source`, genormaliseerd naar vaste waarden zoals `auto`, `local`, `outdoor_unit`, `cic`, `opentherm`, `home_assistant`, `api_input`, `mqtt`, `cic_or_home_assistant`, `schedule`, `disabled` en `heating_curve`;
- vrij heapgeheugen, het minimum sinds de start, het grootste vrije heapblok en vrij PSRAM;
- maximale looptijd van de firmwareloop, ESP-chiptemperatuur en reden van de laatste herstart;
- vier Modbus-betrouwbaarheidstellers, rechtstreeks op de primaire ODU-bus geteld en onafhankelijk van het ingestelde logniveau: partial responses, parse failures, succesvol herstelde responses met voor- of naloopruis en offline-transities. Per bericht wordt de toename sinds de vorige succesvolle publicatie verstuurd;
- bij een beschikbare MAX31865: `max31865_refin_low_fault_count`, `max31865_rtdin_low_fault_count` en `max31865_consecutive_errors_fault_count`. De laatste telt elke `NaN`-publicatie doordat de grens voor opeenvolgende sensorfouten is overschreden, niet SPI-leesfouten of time-outs. Ook deze velden bevatten de toename sinds de vorige succesvolle publicatie;
- bij Wi-Fi: de signaalsterkte in dBm;
- of de OpenTherm-thermostaatkoppeling aanstaat;
- `cic_polling_enabled` en `cic_compatibility_enabled` blijven in schema 1 aanwezig als `null`.
- `boiler_assist_enabled`: of CV-ketel-/boilerondersteuning aanstaat;
- `boiler_connection`: `on_off` voor de `R1`-aansluiting en `opentherm` voor OTB; firmware zonder OTB-keuze rapporteert automatisch `on_off`;
- of MQTT inputbronnen als geheel aanstaan;
- `cloud_enabled`: of OpenQuatt Cloud is ingeschakeld en geregistreerd (true), uitgeschakeld (false), of onbekend (null);
- of RAM-trends, flashtrends, beslisloghistorie en lifetime-energiehistorie aanstaan; RAM-loghistorie wordt altijd als `true` gerapporteerd omdat die permanent actief is.

Een niet-ondersteunde functie, tijdelijk nog niet geïnitialiseerde keuze, onbekende keuze of niet-beschikbare sensor krijgt de waarde `null`; `false` betekent dat de functie beschikbaar maar uitgeschakeld is. Dit geldt ook afzonderlijk voor de nieuwe configuratievelden. `water_supply_source` is `null` zolang de bronkeuze (of op Q de lokale sensorselectie) nog geen bekende geldige toestand heeft. `flow_source_config` is `null` zolang de benodigde flowselectie nog geen bekende toestand heeft. Zo is de Wi-Fi-signaalsterkte bij Ethernet `null`. `boiler_connection` is alleen `null` wanneer de OTB-select bestaat maar tijdelijk nog geen geldige toestand heeft, of een onbekende optie bevat.

In de lokale preview is `cloud_enabled` ook `null` als de cloudstatus niet kan worden opgehaald of tijdens registratie nog niet kan worden vastgesteld of er al een registratie bestaat.

`odu_fw` volgt altijd de volgorde HP1, HP2. Single bevat één element, Duo twee,
ook wanneer een warmtepomp niet draait. Elke waarde komt uit Modbus-register
`2122`: de hoge byte is de hoofdversie, de lage byte de subversie, met minimaal
twee cijfers na de punt. Zo wordt `0x0202` de string `"2.02"`. Een ontbrekende,
ongeldige of nog niet uitgelezen waarde wordt `null`; `0x0000` en `0xFFFF` gelden
als onbekend. Nieuwe versies hoeven niet vooraf in een lijst te staan. De laatst
uitgelezen versie blijft beschikbaar bij tijdelijk communicatieverlies; dit veld
is geen indicatie dat de warmtepomp online is. Er worden geen extra registers
gelezen. `firmware_version` blijft de OpenQuatt-versie en
`quatt_hybrid_generation_config` blijft de ingestelde generatie.

Het bericht bevat nooit een MAC-adres, lokaal IP-adres, wifi-netwerknaam, wifi-wachtwoord, gebruikersnaam, ander wachtwoord of andere inloggegevens. Ook MQTT-servergegevens, topics, ontvangen MQTT-waarden, ingestelde temperaturen of grenzen, verwarmingsmetingen, regelwaarden, Modbus-frames en gewone logregels gaan niet mee. Alleen de hierboven genoemde communicatie- en sensorfouttellers worden gedeeld. De OpenQuatt-loggingserver ziet bij een netwerkverbinding technisch wel het bron-IP-adres, maar dit staat niet in de payload en OpenQuatt slaat het niet op. In de web-app staat onder **Welke gegevens worden gedeeld?** (in Quick Start **Wat gaat er mee?**) een eenmalige momentopname van de JSON-vorm. De vier Modbus-tellers en, op de Q-controller, drie MAX31865-tellers worden bij de echte verzending uitgelezen en zijn geen web-/Home Assistant-entiteiten; daarom staan deze zeven velden op de Q-controller in de lokale preview op `null` (op andere profielen alleen de vier Modbus-tellers). Het getoonde `message_id` en `timestamp_s` worden voor een echte verzending opnieuw bepaald; `reset_reason` is niet via de lokale web-API beschikbaar en staat in deze preview eveneens op `null`.

Wanneer delen voor het eerst actief wordt, maakt de controller met de hardware-randomgenerator een UUIDv4 aan en bewaart die lokaal. Een UUIDv4 heeft 122 willekeurige bits; zelfs bij één miljoen installaties is de kans op minstens één dubbel ID kleiner dan ongeveer `10^-25`. Dit ID blijft gelijk na een OTA-update en wanneer je delen tijdelijk uitzet. Je kunt het bekijken via **Instellingen → Gegevens delen → Gebruiksstatistieken**. Een fabrieksreset maakt een nieuw ID. De keuze en het ID worden niet via een instellingenbackup naar een andere controller gekopieerd. Uitzetten stopt nieuwe berichten direct; er wordt geen wachtrij voor later opgeslagen. Na een mislukte verzending maakt iedere retry een verse momentopname, maar behoudt binnen dezelfde retryreeks het `message_id` zodat een verloren QoS 1-bevestiging kan worden gededupliceerd.

De statistiekenclient staat los van de configureerbare [MQTT inputbronnen](mqtt.md): hij publiceert alleen dit ene bericht, subscribed nergens op en schakelt ESPHome MQTT-discovery, entiteitspublicaties en logexport niet in. De standaardverbinding naar de centrale broker gebruikt MQTT via TLS op poort 8883, met controle van het servercertificaat via de vertrouwde CA-bundel. Prestatiemetingen gebruiken hetzelfde transport; crashtelemetrie gebruikt een aparte client met dezelfde broker- en TLS-instellingen. Het JSON-bericht wordt met QoS 1 en zonder retain gepubliceerd op `openquatt/devices/<installation-id>/telemetry`. De broker bewaart het daardoor niet als retained state voor later verbindende subscribers; de loggingserver slaat ieder ontvangen bericht zelf op. Een eerder door oude firmware retained opgeslagen payload wordt door een non-retained publicatie niet gewist en moet zo nodig eenmalig op de centrale broker worden verwijderd. Een build zonder geconfigureerde centrale loggingserver maakt ook wanneer delen aanstaat geen externe verbinding.

## ODU-firmware in prestatiemetingen

Het afzonderlijke performancebericht op `openquatt/devices/<installation-id>/performance`
bevat hetzelfde veld `odu_fw`, één keer per batch. Bijvoorbeeld:

```json
{
  "gen": "v2",
  "map": "v2-2026-09-a",
  "odu_fw": ["2.02", "2.01"]
}
```

Dit is een fragment; de overige batchvelden en minuutrecords blijven aanwezig.
`gen` blijft de ingestelde generatie en `map` de versie van de prestatiekaart;
`fw` blijft de OpenQuatt-versie. De ODU-versies worden tijdens de metingen
vastgelegd en blijven gelijk bij een retry. Als een versie gedurende een minuut
verandert, vervalt die minuut. Complete minuten met verschillende ODU-versies
worden in afzonderlijke batches ondergebracht, ook bij een overgang van of naar
`null`. Een nieuwe batch wacht op het bestaande verzendmoment. Toestemming,
publicatieschema en wachtrijlimieten blijven ongewijzigd. De bestaande
schemaversies (`schema_version: 1` en `v: 1`) blijven gelijk; `odu_fw` is een
aanvullend veld. Bij berichten uit oudere firmware kan het veld ontbreken.
