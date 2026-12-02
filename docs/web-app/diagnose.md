# Diagnose en logboeken

## Welk hulpmiddel kies je?

| Vraag | Hulpmiddel |
| --- | --- |
| Welke waarden veranderen tijdens het probleem? | Diagnose: actuele waarden en grafieken |
| Waarom schakelt of begrenst de regeling? | Beslislog: regelkeuzes en redenen |
| Welke technische meldingen verschijnen? | Logboek: live meldingen |
| Welke gegevens moet ik voor support bewaren? | Systeemrecorder: downloadbaar diagnosebestand |

## Diagnose

`Diagnose`, onder `Verbruik`, combineert actuele waarden met korte historie. Dat helpt bij vragen zoals:

- loopt de aanvoertemperatuur rustig op;
- blijft de flow stabiel;
- schakelt het systeem vaak;
- reageert de regeling logisch op setpoint en kamertemperatuur.

Gebruik bij een probleem dat je opnieuw kunt veroorzaken ook het **Logboek**. Nieuwe regels verschijnen daar live; valt de verbinding kort weg, dan vult OpenQuatt de gemiste recente regels weer aan. Het logboek is vluchtige diagnose-informatie: bewaar voor support daarnaast altijd een Systeemrecorder-diagnosebestand.

Via `Instellingen → Systeem → Gegevens bewaren` beheer je welke historie OpenQuatt bewaart. OpenQuatt maakt daarbij onderscheid tussen twee soorten geheugen:

- **PSRAM (tijdelijk, vluchtig)** — snelle opslag voor recente diagnosegegevens en RAM-logs. Deze historie is direct beschikbaar zolang de controller online is en verdwijnt na een herstart.
- **Flash-partitie `openquatt_data` (persistent)** — blijft normaal bewaard na een herstart of update. Hier staan energie-dagtotalen (standaard aan, 180 dagen uurdetail), beslislog (standaard aan, maximaal 7 dagen, per uur gebundeld naar flash), diagnosehistorie (standaard aan, maximaal 30 dagen) en het wijzigingslogboek van de instellingen (altijd aan, laatste 100 wijzigingen). Bij de overstap van diagnosehistorie-formaat v1 naar v2 wordt alleen de oude diagnosehistorie eenmalig gewist; de andere archieven blijven staan.

Tijdelijke PSRAM-historie is op alle ondersteunde profielen standaard aan en wordt niet als aparte keuze in Quick Start getoond; ontbrekende PSRAM wijst op een hardware- of profielprobleem. Persistente flash-historie kun je per domein (Diagnose / Beslislog / Energie) aan of uit zetten onder Gegevens bewaren. Zet je een flash-optie uit, dan blijft bestaande flashhistorie gewoon staan — OpenQuatt stopt alleen met nieuw wegschrijven. Met `Nu opslaan` kun je vóór een herstart of update alvast een extra opslagmoment forceren. De technische opslagdetails tonen voor diagnosehistorie ook de langste volledige opslagactie, sector-erase, flashwrite en index-update sinds de laatste start.

## Beslislog

`Beslislog` laat zien welke regelkeuze OpenQuatt maakte en welke signalen daarbij meespeelden. Gebruik dit scherm vooral om een onverwachte omschakeling of begrenzing te verklaren. De functie is nog beta; combineer de uitleg daarom met de actuele waarden in `Diagnose`.

Bij een verwarmstop staat een korte reden, zoals **kamer warm genoeg**, **weinig
warmte nodig** of **water warm genoeg**. Daarbij staat alleen de temperatuur of het
vermogen dat die stop verklaart. **Kamer was al warm genoeg** betekent dat het besluit
eerder viel, ook als de kamer bij het stoppen alweer iets is afgekoeld.

Klik op de stop om te zien waarom de pomp stopt en wanneer hij weer kan starten.
De volledige meetwaarden staan onder **Details voor support**: de warmtevraag,
het laatst gemeten warmtepompvermogen en de gebruikte temperatuur- of vermogensgrenzen.
De waarden horen bij het besluit; het pompvermogen is de laatst beschikbare meting
vóór de stopopdracht. Ontbrekende waarden blijven onbekend. Oudere records krijgen
geen achteraf ingevulde meetwaarden.
Na een stop kan de kamer nog opwarmen door opgeslagen warmte en kan de circulatiepomp
nalopen. Dat telt niet als een nieuwe compressorstart of extra stop.


## Diagnosesensoren in Home Assistant

De ESPHome-integratie staat in OpenQuatt standaard aan. Voeg je apparaat eenmalig toe in Home Assistant. Volg daarvoor [OpenQuatt koppelen aan Home Assistant](../dashboard/koppelen.md).

De diagnosesensoren zijn optioneel en staan standaard uit, zowel in OpenQuatt als per sensor in Home Assistant.

1. Zet in OpenQuatt **HA-diagnosesensoren** aan onder **Instellingen → Bronnen / integraties → Home Assistant**.
2. Open in Home Assistant **Instellingen → Apparaten & diensten → Apparaten** en kies je OpenQuatt-apparaat.
3. Open de lijst met uitgeschakelde entiteiten en selecteer een diagnosesensor, bijvoorbeeld `System Debug State`.
4. Open de instellingen van de entiteit via het tandwiel, schakel de entiteit in en sla de wijziging op. Herhaal dit voor iedere gewenste diagnosesensor.

OpenQuatt onthoudt de instelling op dezelfde controller. Een instellingenbackup neemt de schakelaar niet mee. Na het uitschakelen in OpenQuatt melden de sensoren `disabled` en stoppen de periodieke diagnoseupdates.

Home Assistant bewaart wijzigingen in Recorder als de ingestelde filters de sensoren toelaten. De teksthistorie blijft standaard tien dagen beschikbaar. Stel voor een langere bewaartermijn `purge_keep_days` in bij Recorder. Bekijk of exporteer de waarden via **Geschiedenis**. Eerder opgeslagen waarden blijven na een OpenQuatt-herstart beschikbaar. Bij een verbroken verbinding kan er een gat in de historie ontstaan.

Elke diagnosesensor geeft één tekstregel van maximaal 220 ASCII-tekens via ESPHome. Een `?` staat voor een onbekende, ongeldige of niet-toepasselijke waarde. De diagnosewaarden zijn in Home Assistant beschikbaar. De webapp toont de schakelaar.

- `Strategy Debug State` toont de OpenQuatt-aanstand `enabled`, de Power House-vraagbron `demand` en de beslisreden `reason` van de actuele strategie.
- In `Heating Debug State` is `cap` de gefilterde stooklijnvraag na vermogensbegrenzing in vraagstappen. `curve` geeft de stooklijnfase. Power House toont het begrensde vermogen in watt als `reqW` in de Strategy-regel.
- In `Cooling Debug State` is `guard` het beveiligingsregime, bijvoorbeeld `dew_ha`, `dew_api`, `dew_mqtt`, `user` of `fallback`. `block` geeft de reden uit de koelveiligheid en `start` de code van de effectieve startblokkade. `waitS` geeft de resterende wachttijd in seconden als die bekend is en is `0` als er geen startblokkade is.
- In `Sensor Debug State` telt `hold` de actieve bronbits op (1 aanvoerwater, 2 buiten, 4 kamer, 8 kamersetpunt, 16 externe warmtevraag, 32 aanvoerdoel, 64 dauwpunt).
- In `Flow Debug State` geven `local` en `ctrl` de lokale en de controllerflow in L/h. `target` is het effectieve flowdoel in L/h voor de PI-regelaar, inclusief Delta T en handbediening. `cmd1` en `cmd2` zijn de iPWM-opdrachten per pomp en `fb1` en `fb2` de terugmeldingen. HP2-velden staan alleen in Duo-firmware. `ctrl` is beschikbaar op Q.
- In `HP1 Debug State` en `HP2 Debug State` is `cmdF` de laatst opgedragen F-stand. `Hz=30/30/36` betekent tabel-/vraag-/gemeten frequentie in Hz. `regs` geeft R2119, R2120 en R2121 in die volgorde als hexadecimale bitmaskers, bijvoorbeeld `regs=0008/0000/0000`. `status` toont leesbare namen op volgorde van ernst, bijvoorbeeld `compressor_oil_return`. Een `+` aan het eind verwijst naar verdere meldingen in `regs`. `none` geeft aan dat er geen statusbits actief zijn. Bij `raw_only` hebben de actieve bits geen leesbare naam.
- In `Boiler Debug State` geeft `err` de OpenTherm-transportfouten sinds opstarten op Q. Bron, blokkade, relais en startbeveiliging hebben korte tekstlabels.
- In `System Debug State` is `uptimeMin` het aantal volle minuten sinds de controller is opgestart.

## Systeemrecorder voor support

De Systeemrecorder bewaart continu recente systeemgegevens, dus je hoeft een opname niet vooraf te starten:

1. Open **Diagnostiek → Systeemrecorder**.
2. Kies het venster dat het probleem afdekt: laatste 15, 30 of 60 minuten, 2 of 6 uur, of alles wat beschikbaar is.
3. Download het diagnosebestand.
4. Voeg het gedownloade `.oqdebug.json`-bestand toe aan je Discord-vraag of GitHub-issue. Via **Open analyser** kun je het bestand zelf alvast bekijken op OpenHeatPumps; er wordt niets automatisch verzonden.

Je kunt de gegevens ook kopiëren met **Kopieer gegevens** of **Kopieer + analyser**. De gegevens worden alvast opgehaald wanneer je de popup opent of een periode kiest. Zodra de kopieerknoppen beschikbaar zijn, volstaat één klik. De popup vermeldt het tijdstip van de momentopname voor kopiëren; kies de periode opnieuw om die te vernieuwen. De analyser opent nadat het kopiëren is gelukt.

De recorder gebruikt een ringbuffer van 2 MiB in PSRAM en neemt elke 10 seconden een sample. Met de volledige standaardveldenset past er minstens 6 uur historie in; de beschikbare duur hangt af van de aanwezige sensoren en staat in de popup. De recorder blijft doorlopen en vervangt de oudste samples zodra de buffer vol is. Uitschakelen bewaart de huidige historie nog tot een herstart van het apparaat; **Nieuwe opname** wist de historie. Na een apparaatherstart begint de historie opnieuw.

De opname wordt lokaal in het apparaatgeheugen opgeslagen en niets wordt automatisch verzonden. Deel het bestand alleen binnen het supportverzoek waarvoor je het hebt gemaakt.

Bij **Langer doorverwarmen** bevat de opname de stopgrens boven de gewenste temperatuur en de afkoeling voor een warme herstart. Deze instellingen staan samen met gekozen temperatuurbronnen en compressorbegrenzingen in een configuratiesnapshot. Het bestand bewaart de startsituatie en wijzigingen die bij volgende samples worden waargenomen; de sampleperiode is 10 seconden.

De cyclusstatus wordt afzonderlijk opgenomen, bijvoorbeeld doorverwarmen, comfortstop of wachten op warme herstart. Ook het basisvermogen, de doorverwarmvloer, de herstelcorrectie en de laatst berekende stop- en herstarttemperatuur worden bewaard. De ingestelde afkoeling is een temperatuurverschil in °C; de effectieve herstartgrens houdt ook rekening met de comfortondergrens. De regelstatus en berekende grenzen beschrijven de laatst gepubliceerde evaluatie en kunnen kort achterlopen op een zojuist gewijzigde instelling.

Bij sensorproblemen legt de recorder ook de ingestelde aanvoerbron, de lokale sensorkeuze, de werkelijk gebruikte aanvoerbron en de fallbackstatus vast. De afzonderlijke lokale, PT1000-, DS18B20-, CIC- en Home Assistant-aanvoermetingen worden samen met de kalibratiestatus en een eventuele PT1000-leesfout bewaard. Daarmee is bijvoorbeeld zichtbaar dat CIC is gekozen maar geen aanvoerwaarde levert, terwijl de lokale PT1000 wel meet. Ook de CIC-feedstatus, Home Assistant-geldigheid en aanvullende bronkeuzes voor koelen, dauwpunt en stooklijncorrectie staan in de opname. De al aanwezige kamer- en buitenbronkeuzes blijven onderdeel van de configuratiesnapshot. Ontbrekende sensoren blijven ontbrekend; een bronwissel of storing korter dan de sampleperiode kan tussen twee samples vallen.

Niet-beschikbare instellingen worden expliciet als ontbrekend vastgelegd. De configuratiesnapshot bevat geen wachtwoorden, tokens of live API-ingangwaarden. Dit diagnosebestand is bedoeld om het gedrag te verklaren; het wijzigen of herstellen van instellingen gebeurt via de normale bediening.

Vanuit de OpenHeatPumps-analyser kun je met een deep link terug naar de Systeemrecorder-popup: `http://<device-ip>/?view=settings&section=system&modal=systeemrecorder` (kort: `http://<device-ip>/#systeemrecorder`). De popup opent dan automatisch.

## Verder

- [Overzicht van de web-app](../web-app.md)
- [Problemen oplossen](../problemen-oplossen.md)
