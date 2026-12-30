# Updates en backups

Maak vóór een grotere wijziging een instellingenbackup. Gebruik voor normaal gebruik het stabiele kanaal `main`; `dev` is voor bewust testen.

- [Backup maken en terugzetten](#backup-en-restore)
- [Firmware bijwerken](#updates)
- [Gegevens delen en privacy](privacy.md)

### Zo controleer je dat het gelukt is

Wacht tot de web-app na de update weer bereikbaar is. Controleer de draaiende firmwareversie en het releasekanaal in de firmware-updatefunctie en bekijk of de meetwaarden worden ververst. Lukt dat niet, begin bij [Problemen oplossen](../problemen-oplossen.md).

## Systeemrecorder voor support

Voor het bewaren van gegevens bij een storing zie [Diagnose en logboeken](diagnose.md#systeemrecorder-voor-support).

## Backup en restore

Maak een backup voordat je grotere wijzigingen doet of voordat je een factory-update uitvoert.

Met **Volledige back-up downloaden** bewaar je instellingen, beschikbare energiehistorie, leerdata en het Meetarchief in één JSON-bestand. Onder **Losse back-ups** kun je elk onderdeel apart downloaden. Laat de pagina open tijdens het ophalen van de energiehistorie en het Meetarchief. Bij veel gegevens kan dit enkele minuten duren. OpenQuatt haalt dicht gevulde Meetarchief-dagen in delen op en kan een tijdelijk mislukte leesactie opnieuw proberen. Als bestaande archiefrecords tijdens het ophalen veranderen, leest OpenQuatt het archief opnieuw vanaf het begin. Open het bestand bij **Back-up herstellen** en vink aan welke onderdelen je wilt terugzetten. Als OpenQuatt een afgeschermd Meetarchief weglaat, zie je dat bij de download en bij het herstellen van het bestand.

OpenQuatt vult ontbrekende historierecords aan zolang er vrije opslagruimte is. Bij gelijke tijdstippen blijven de records op de controller leidend. Als het Meetarchief tijdelijk bezig is, probeert de browser het resterende deel van het pakket opnieuw. Tijdens het herstellen zie je welk onderdeel actief is. Bij energiehistorie en het Meetarchief toont de voortgangsbalk hoeveel al is verwerkt. Het resultaat vermeldt welke historie volledig of gedeeltelijk is hersteld, met aantallen voor toegevoegde, bestaande en overgeslagen records. Na een onderbreking kun je hetzelfde bestand opnieuw kiezen.

De instellingenback-up bevat op ondersteunde controllers ook je tariefperiodes en bewaarde kostenaanpassingen. Kies bij een vervangende controller zowel **Instellingen** als **Energiehistorie** om ze samen te herstellen. Tariefperiodes vervangen de periodes op de doelcontroller. Een teruggezette kostenaanpassing is pas zichtbaar als de onderliggende metingen en geboekte kosten overeenkomen. Controleer de berekening opnieuw als die gegevens ontbreken of afwijken. Als je energiehistorie én instellingen kiest en het herstel van de energiehistorie onvolledig is, blijven de bestaande kostenaanpassingen op de doelcontroller behouden. Kies hetzelfde bestand opnieuw om het herstel te voltooien.

**Teruggaan naar oudere firmware.** Een bewaarde normaal/dal-herberekening gebruikt correctieformaat v4. Oudere firmware die alleen v3 ondersteunt, kan die correcties en de bijbehorende instellingenback-up niet lezen. Gebruik een back-up van vóór de eerste v4-correctie. Wil je recentere instellingen meenemen, draai dan op de nieuwe firmware alle normaal/dal-herberekeningen terug en download daarna een nieuwe back-up. Een eerder gedownload bestand blijft v4. De oorspronkelijke energie- en kostenboekingen blijven behouden.

Als Tarieven de opgeslagen periodes niet kan lezen, probeert de controller de opslag opnieuw te lezen. Bij een afgekeurde catalogus kun je via **Tariefperiodes opnieuw instellen** na bevestiging met een lege lijst verder. De controller gebruikt dan de reguliere tariefinstellingen. Historie en bewaarde kostenaanpassingen blijven staan.

Leerdata kan worden teruggezet op een installatie met dezelfde opstelling en meetinstellingen. OpenQuatt kan ook het geleerde model terugzetten als de controller zelf nog geen model heeft. Lopende leermetingen worden na een herstart opnieuw opgebouwd. Het Meetarchief bevat meetblokken, weergegevens en zoninstraling voor zover die zijn vastgelegd. Een archief dat door een fabrieksreset is afgeschermd, blijft afgeschermd.

Voor technisch herstel via de API kan `POST /openquatt/learning/restore-model` alleen het model **Opwarmen en afkoelen** vervangen. De aanvraag gebruikt de binaire inhoud van `learning.journal` uit een passende leerback-up. De controller bewaart de afgeronde dagmetingen en het meetcheckpoint van de lopende dag en controleert de meetinstellingen zoals bij gewoon leerdataherstel.

Als een eerder fout ingestelde klok het leerarchief ver in de toekomst heeft gezet, controleer dan eerst de datum en tijd van de controller. Zolang OpenQuatt op de klok wacht, download je met `GET /openquatt/learning/recover-clock` een bestand met beide flashkopieën. Bewaar dit bestand en stuur het als `application/octet-stream` met `POST` naar hetzelfde pad met de gebruikelijke sessie- en CSRF-controle. Geef met `?epoch=` de actuele UTC-tijd in Unix-seconden van je computer mee. De tijd op de controller mag maximaal twee minuten afwijken. Volg het resultaat met `GET` op hetzelfde pad en het ontvangen `ticket`.

OpenQuatt schrijft een nieuwe archiefversie met de bruikbare dagmetingen uit beide kopieën en het nieuwste bruikbare thermische model. Gegevens met een toekomstige tijd blijven in het gedownloade bestand. Als niets bruikbaar is, blijft het archief op de controller staan. Ook als de oudere kopie onder een andere meetkalibratie is opgeslagen, weigert OpenQuatt het klokherstel vóór het schrijven: bewaar dan het geëxporteerde bestand. Herstart de controller na een onderbroken schrijfactie en gebruik het oorspronkelijke bestand opnieuw. Een nieuwe dagmeting begint nadat het herstel is bevestigd.

Na het toevoegen van records bij herstel gebruikt de betreffende archiefreeks formaat 2. Die reeks blijft formaat 2 gebruiken, ook nadat nieuwe metingen alle teruggezette records hebben overschreven. Na herstel van meetblokken of weergegevens kan oudere firmware zonder ondersteuning voor formaat 2 het hele Meetarchief niet openen. Bij herstel van alleen zoninstraling kan die firmware de zongegevens niet lezen. Die beperkingen gelden tot het archief volledig is gewist. De gegevens blijven bij teruggaan naar oudere firmware op de controller staan. Download vooraf een Meetarchief-back-up en gebruik firmware die formaat 2 kan lezen om de gegevens te bekijken of te exporteren.

Oudere instellingenback-ups blijven bruikbaar. De eerste gezamenlijke back-ups bewaren leerdata en Meetarchief als analysebestanden. Maak met de nieuwere firmware een nieuwe back-up om ook die onderdelen te kunnen terugzetten.

De backup bevat de instellingen die de web-app beheert, inclusief de vier warmtepompoffsets en iedere geldige aanvoeroffset die per bron is opgeslagen. De MQTT-configuratie wordt ook meegenomen, maar het MQTT-wachtwoord nooit. Bij restore vergelijkt OpenQuatt de backup met de huidige installatie, zodat je verschillen kunt controleren voordat je ze terugzet.

Externe invoerwaarden die je live aanlevert via MQTT of de API zijn geen instellingen en gaan niet mee in de backup. Dit geldt ook voor buitentemperatuur, kamertemperatuur, kamersetpoint, dauwpunt en toestemming voor verwarmen of koelen. De gekozen bronnen blijven wel bewaard, zodat na restore nieuwe invoer via dezelfde koppeling kan binnenkomen. Live API-invoerwaarden uit oudere backups worden overgeslagen en als niet-herstelde velden gemeld; ze worden niet opnieuw geldig gemaakt.

De kalibratiewaarden worden op dezelfde manier als de overige instellingen hersteld, vóór de opgeslagen aanvoerbron wordt geselecteerd. Kalibreer na restore opnieuw als de controller of een temperatuursensor fysiek is vervangen; een gewone bronwissel verwijdert een geldige kalibratie niet.

Een backup is vooral handig bij:

- nieuwe release testen;
- overstap naar een nieuw bordje;
- factory-bin update;
- terugzetten na experimenteren met instellingen.

### Energiehistorie bewaren en herstellen

Kies onder **Losse back-ups** voor **Energiehistorie** om vóór de factory-bin-update je dagtotalen en uurgegevens te bewaren. Open dit bestand na de update via **Back-up herstellen**. Voor andere exportformaten en CIC-bestanden open je **Energiehistorie** onder **Gegevens bewaren** op **Instellingen → Systeem**. De import slaat al opgeslagen dagtotalen en dagen met uurgegevens over. Controleer de periode en de importmelding onder **Energiehistorie** en bekijk de dagtotalen onder **Verbruik → Resultaten**.

### Zo controleer je dat het gelukt is

Controleer dat het backupbestand is gedownload en bewaar het op een herkenbare plek. Controleer na terugzetten de installatiekeuzes en actieve sensorbronnen in de web-app. Vul het MQTT-wachtwoord opnieuw in als je MQTT gebruikt. Bij afwijkingen zie [Bronnen en integraties](bronnen.md).

## Updates

De web-app toont update-informatie via de firmware-updatefunctie. Normaal volg je het stabiele kanaal.

Gebruik je de ESPHome-integratie in Home Assistant? Werk Home Assistant eerst bij naar 2026.9.0 of nieuwer voordat je firmware met ESPHome 2026.12 installeert. Een oudere Home Assistant-versie verwijdert de bestaande entiteiten van de controller en maakt ze opnieuw aan. [ESPHome-release-informatie](https://esphome.io/blog/2026/12/16/esphome-2026-12/#home-assistant-compatibility)

Na het kiezen van `dev` kun je de aangeboden dev-build ook installeren wanneer deze dezelfde basisversie heeft als de draaiende main-release (bijvoorbeeld `v0.49.1` → `v0.49.1-dev.780`). De web-app bevestigt de kanaalwissel pas wanneer het device de bedoelde dev-build en het dev-kanaal meldt.

Gebruik een dev-kanaal alleen als je bewust test en weet dat de firmware nog kan veranderen. Voor releasegebruik is het stabiele kanaal de route.

### Terug naar een oudere versie

Vanuit een nieuwere dev-versie kan het kanaal `main` een downgrade aanbieden.
Controleer de doelversie en bevestig dat je wilt teruggaan.

Bewaar vóór de overstap naar firmware met ESPHome 2026.12 of nieuwer een JSON-back-up van je instellingen. Gebruik op de pagina voor back-ups **Losse back-ups → Instellingen**. Met dit bestand heb je de waarden die op de oudere firmware in gebruik waren.

1. Download via dezelfde route opnieuw een back-up vlak vóór een downgrade als je de tussentijdse wijzigingen wilt meenemen.
2. Controleer na de herstart het actieve debiet, de regelmodus en de tarieven. Vanaf ESPHome 2026.12 kan oudere firmware voor sommige instellingen een eerdere waarde of de standaardwaarde lezen.
3. Kies via **Back-up herstellen** het bestand met de waarden die je wilt terugzetten. Controleer welke velden de oudere versie heeft overgeslagen en lees de instellingen na de volgende herstart opnieuw uit. Oudere webapps kunnen de inkooptoeslagen afronden.

Maak vóór opnieuw upgraden ook een back-up van wijzigingen op de oudere versie.
Controleer de opstelling en netwerkvoorkeur afzonderlijk. Houd het MQTT-wachtwoord apart.

Voor een wissel tussen `Single` en `Duo` installeer je andere firmware. Onder **Connectiviteit** kun je zonder firmware-update kiezen tussen **Automatisch**, **Wi-Fi** en **Ethernet**. Sluit de netwerkkabel aan voordat je Ethernet kiest. Controleer bij een overstap naar Duo of de tweede warmtepomp bij deze controller hoort.

Als de verbinding voor de firmwaredownload niet kan worden geopend, probeert OpenQuatt dit eenmaal automatisch opnieuw. Mislukt ook die poging of wordt de installatie afgebroken, dan stopt de voortgang en kun je de setupwissel opnieuw starten.

## Doorverwarmen na herstart of OTA

Bij een geplande softwareherstart of een geslaagde OTA kan OpenQuatt per buitenunit een lopende verwarmingscyclus hervatten. Bij OTA komen alleen units in aanmerking die bij de start van de update aantoonbaar verwarmen. Een unit die pas tijdens de update start, valt buiten de overdracht. De overdracht vervalt bij gewijzigde hardware, topologie of minimale uit-tijd, bij koeling en bij een al actieve ontdooi- of olieretourcyclus. De nieuwe firmware moet de normale imagecontrole doorstaan.

Op de Q-controller kan OpenQuatt ook na een korte onderbreking van alleen de controllervoeding een nog draaiende buitenunit herkennen. De controller controleert dat opnieuw na een `POWERON`-reset. Een stilstaande unit volgt de gewone start met de minimale uit-tijd. Bij een brownout, crash of rollback gelden de gewone opstartbeveiligingen.

Binnen 60 seconden na het begin van de opstartcontrole moeten verse metingen de lopende cyclus en een veilige aanvoertemperatuur bevestigen. De flow volgens de gekozen bron moet minstens 400 l/h zijn. Bij een onveilige waarde, zoals een lagere flow of een te hoge aanvoertemperatuur, breekt OpenQuatt de overname direct af. Bij 0 Hz hervat OpenQuatt de verwarming niet. Begint tijdens de overdracht een ontdooi- of olieretourcyclus, dan wacht de controller bij geldige veiligheidsmetingen op verse bevestiging dat de compressor weer verwarmt. De controller controleert ook de verwarmingsopdrachten op R3999 en R1999. Alleen CIC-flow volstaat niet. Bij een gecombineerde Duo-flow zijn beide metingen nodig. Een uitgesloten unit, een onleesbare unitkeuze of een lopende stop verhindert overname van de betrokken unit.

De incidentbewaking heeft bij opstart minstens 60 seconden nodig om de verbinding vrij te geven. Normaal heeft OpenQuatt vanaf het begin van de opstartcontrole maximaal 120 seconden om de invoer te verzamelen en de gewone regeling per unit te bevestigen.

Na een geplande softwareherstart, een geslaagde OTA of een `POWERON`-reset op Q kan OpenQuatt wachten op ontbrekende gegevens van de gekozen OpenTherm-thermostaat. De veiligheidscontroles moeten nog steeds binnen 60 seconden slagen. Ontbreken na 120 seconden alleen nog OpenTherm-gegevens, dan krijgt OpenQuatt maximaal vijf minuten vanaf het begin van de opstartcontrole om de overname af te ronden. Komen die gegevens eerder terug, dan blijft de grens van 120 seconden gelden. Ontbrekende gegevens van Home Assistant, de API of MQTT geven geen extra tijd.

De gewone regeling begint met de gemeten compressorstand. De minimale draaitijd begint opnieuw. Bij de overname vraagt OpenQuatt na het schrijven van het compressorniveau meteen een extra uitlezing van R1999 aan. De volgende periodieke uitlezing kan tot 30 seconden op zich laten wachten. Zodra de buitenunit de gewone modus en het gevraagde niveau bevestigt, is de overdracht voor die unit klaar. Een stilstaande tweede unit kan daarna bijspringen. Valt de gewone warmtevraag weg tijdens een veilige ontdooi- of olieretourcyclus, dan kan de buitenunit die cyclus afronden. Een veiligheidsfout of expliciete stop heeft voorrang. Mislukt de overdracht, dan volgt de normale stop met minimale uit-tijd vanaf bevestigde stilstand.

Na elke opstart wacht OpenQuatt met pomp-uit tot actuele metingen van alle geconfigureerde buitenunits stilstand bevestigen. Dat geldt ook bij een afgewezen overdracht. Deze extra controle vervalt na 60 seconden. De overname zelf vraagt geen maximale pompstand. Tijdens compressornaloop kan de circulatiebeveiliging bij onbevestigde of onvoldoende flow wel iPWM 50 vragen. AUTO kan de regeling hervatten na bevestiging van de pompstand en twee afzonderlijke, stabiele metingen van minstens 500 l/h.

OpenQuatt bepaalt de Control Mode opnieuw. Bij een geplande overdracht kan Power House de laatste vermogensvraag, het comfortgeheugen en het bijbehorende setpoint eenmalig uit NVS herstellen. Dat vereist de bedoelde firmware, verse geldige invoer, een bevestigde cyclus en een ongewijzigd setpoint. Na een voedingsreset gebruikt de regeling dit geheugen niet. Langer doorverwarmen bepaalt zijn fase opnieuw uit de bevestigde cyclus en de actuele comfortstopgrens.

OpenQuatt wist het overdrachtsrecord vóór gebruik. Een aparte NVS-markering houdt per unit bij of er nog een poging loopt. Een tweede herstart tijdens die poging geeft de betrokken unit geen nieuw overnamevenster. Kan de controller bij opstart het record niet duurzaam verwerken of de nieuwe poging niet aantoonbaar vastleggen, dan vervalt de overname.

Bij een webupload krijgt de hoofdloop tussendoor tijd voor Modbus-metingen en veiligheidscontroles. OpenQuatt blokkeert de gewone aansturing van de betrokken units maximaal 45 seconden. De duur van de update bepaalt op zichzelf niet of de unit na de herstart mag doorgaan. OpenQuatt controleert de voorwaarden tijdens de upload en nogmaals vlak vóór de herstart. Een unit die afvalt, komt tijdens dezelfde update niet opnieuw in aanmerking. Bij een mislukte update vervalt de overdracht.

Tijdens een HTTP-download via **Installeren** of een native ESPHome-OTA blokkeert de hoofdloop. Daardoor zijn er tijdelijk geen Modbus-metingen of regelcontroles. De buitenunit kan dan zelf stoppen. Als de controller vóór de herstart alsnog een stop of ingetrokken toestemming vaststelt, vervalt de overdracht voor die unit. Na de herstart moet OpenQuatt met verse metingen vaststellen of de cyclus nog loopt. Bij stilstand geldt de gewone start met minimale uit-tijd. Een upgrade vanaf firmware zonder deze overdracht gebruikt eveneens het normale opstartpad.

De normale Modbus-reads dienen als keepalive. In één onderzochte ODU-firmwarebackup is de communicatie-watchdog nominaal circa 120 seconden. Ook reads resetten die watchdog, waardoor deze geen begrenzing voor de opstartfase biedt; OpenQuatt bewaakt daarvoor een eigen deadline. De fysieke stoptijd en andere ODU-firmwareversies zijn hiermee niet bevestigd.

## Systeem

Hier vind je beheerfuncties:

- Quick Start opnieuw openen;
- opslag voor Diagnose, Beslislog en Energie;
- firmware-updates en updatekanaal;
- web-login en API-beveiliging;
- de keuze voor gebruiksstatistieken;
- backup en restore;
- systeemstatus;
- logboek;
- herstarten.

## Gebruiksstatistieken en privacy

Zie [Gegevens delen en privacy](privacy.md) voor wat wordt gedeeld en hoe je dit aan- of uitzet.

## Verder

- [Overzicht van de web-app](../web-app.md)
- [Problemen oplossen](../problemen-oplossen.md)
