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

Leerdata kan worden teruggezet op een installatie met dezelfde opstelling en meetinstellingen. OpenQuatt kan ook het geleerde model terugzetten als de controller zelf nog geen model heeft. Lopende leermetingen worden na een herstart opnieuw opgebouwd. Het Meetarchief bevat meetblokken, weergegevens en zoninstraling voor zover die zijn vastgelegd. Een archief dat door een fabrieksreset is afgeschermd, blijft afgeschermd.

Na het toevoegen van records bij herstel gebruikt de betreffende archiefreeks formaat 2. Die reeks blijft formaat 2 gebruiken, ook nadat nieuwe metingen alle teruggezette records hebben overschreven. Na herstel van meetblokken of weergegevens kan oudere firmware zonder ondersteuning voor formaat 2 het hele Meetarchief niet openen. Bij herstel van alleen zoninstraling kan die firmware de zongegevens niet lezen. Die beperkingen gelden tot het archief volledig is gewist. De gegevens blijven bij teruggaan naar oudere firmware op de controller staan. Download vooraf een Meetarchief-back-up en gebruik firmware die formaat 2 kan lezen om de gegevens te bekijken of te exporteren.

Oudere instellingenback-ups blijven bruikbaar. De eerste gezamenlijke back-ups bewaren leerdata en Meetarchief als analysebestanden. Maak met de nieuwere firmware een nieuwe back-up om ook die onderdelen te kunnen terugzetten.

De backup bevat de instellingen die de web-app beheert, inclusief de vier warmtepompoffsets en iedere geldige aanvoeroffset die per bron is opgeslagen. De MQTT-configuratie wordt ook meegenomen, maar het MQTT-wachtwoord nooit. Bij restore vergelijkt OpenQuatt de backup met de huidige installatie, zodat je verschillen kunt controleren voordat je ze terugzet.

Externe invoerwaarden die je live aanlevert via MQTT of de API zijn geen instellingen en gaan niet mee in de backup. Dit geldt ook voor buitentemperatuur, kamertemperatuur, kamersetpoint, dauwpunt en toestemming voor verwarmen of koelen. De gekozen bronnen blijven wel bewaard, zodat na restore nieuwe invoer via dezelfde koppeling kan binnenkomen. Live API-invoerwaarden uit oudere backups worden overgeslagen en als niet-herstelde velden gemeld; ze worden niet opnieuw geldig gemaakt.

De kalibratiewaarden worden op dezelfde manier als de overige instellingen hersteld, vóór de opgeslagen aanvoerbron wordt geselecteerd. Kalibreer na restore opnieuw als de controller of een temperatuursensor fysiek is vervangen; een gewone bron- of CIC-URL-wijziging verwijdert een geldige kalibratie niet.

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

Na het kiezen van `dev` kun je de aangeboden dev-build ook installeren wanneer deze dezelfde basisversie heeft als de draaiende main-release (bijvoorbeeld `v0.49.1` → `v0.49.1-dev.780`). De web-app bevestigt de kanaalwissel pas wanneer het device de bedoelde dev-build en het dev-kanaal meldt.

Gebruik een dev-kanaal alleen als je bewust test en weet dat de firmware nog kan veranderen. Voor releasegebruik is het stabiele kanaal de route.

Draait het device op een nieuwere dev-versie dan de laatste main-release, dan biedt de OTA-modal na het kiezen van `main` een expliciete downgrade aan. Controleer de getoonde doelversie en bevestig bewust dat je teruggaat naar oudere firmware. Maak zo nodig eerst een instellingenbackup: instellingen blijven lokaal opgeslagen, maar functies en instellingen die alleen in de dev-build bestaan, zijn na de downgrade mogelijk niet meer beschikbaar.

Bij de Heatpump Controller Q kun je de opstelling (`Single` of `Duo`) en netwerkverbinding kiezen. De huidige Q-firmware bevat Wi-Fi en Ethernet: een verbindingswissel verandert de netwerkvoorkeur, terwijl een wissel tussen Single en Duo andere firmware installeert. Bij oudere firmware kunnen verbindingsvarianten nog afzonderlijke updates vereisen. Controleer bij Ethernet eerst of de netwerkkabel is aangesloten en bij Duo of de tweede warmtepomp bij deze controller hoort.

Als de verbinding voor de firmwaredownload niet kan worden geopend, probeert OpenQuatt dit eenmaal automatisch opnieuw. Mislukt ook die poging of wordt de installatie afgebroken, dan stopt de voortgang en kun je de setupwissel opnieuw starten.


## Doorverwarmen na herstart of korte OTA

Bij een geplande softwareherstart of korte, geslaagde OTA kan OpenQuatt een bestaande verwarmingscyclus per buitenunit overnemen. Dit geldt voor normaal verwarmen met een compatibele firmware die deze overdracht ondersteunt. Voor een geplande overdracht gebruiken een crash, rollback, gewijzigde hardware/topologie/minimale uit-tijd, koelen of actieve defrost/oil return het normale veilige opstartpad. De nieuwe firmware moet zijn normale imagebevestiging halen voordat zij de cyclus overneemt.

Voor geplande herstarts komt alleen een vooraf bevestigde lopende cyclus voor overname in aanmerking; ontbrekende stopgegevens gelden niet als bewijs van draaien. Tijdens het uitlezen blijven de bestaande pomp- en compressorinstellingen behouden. Binnen 45 seconden moeten actuele veiligheidsgegevens, voldoende flow en geldige toestemming voor verwarmen beschikbaar zijn. Daarnaast moet de bestaande incidentbewaking de verbinding vrijgeven; die controle duurt bij opstart minimaal 60 seconden. OpenQuatt mag tot maximaal 120 seconden vanaf de opstartfase wachten op die vrijgave, kamertemperatuur, setpoint en een geldige regeling. De deadline wordt niet verlengd. Een veiligheidsfout of expliciet ingetrokken toestemming beëindigt de overname direct. Bij mislukken volgt een stop met de normale minimale uit-tijd vanaf bevestigde stilstand.

De overname vereist verse flow van een lokale of ODU-flowmeter; bij alleen CIC-flow wordt het normale veilige opstartpad gebruikt. De overname vereist zowel een draaiende compressor als uitgelezen verwarmingsopdrachten op R3999 en R1999. Een al stoppende compressor wordt niet opnieuw gestart. Na overname begint de minimale draaitijd conservatief opnieuw en blijft de bestaande stand maximaal drie minuten behouden voor mogelijk gemiste defrost-/oil-return-naloop; veiligheidsgrenzen blijven leidend. Bij Duo rekent Power House met die werkelijk vastgehouden stand en de bestaande minimale draaitijd. Tijdens het overnemen start geen stilstaande buitenunit; daarna mag de tweede unit wel bijspringen als de warmtevraag extra capaciteit vereist.

Bij Duo leest de controller de opgeslagen keuze voor de toegestane buitenunits vóór de overnamecontrole. Een uitgesloten unit of onleesbare keuze blokkeert de overname. Tijdens compressornaloop stuurt de controller bij onbevestigde flow of flow onder de veiligheidsgrens iPWM 50 (sterkste circulatie). Na twee afzonderlijke, stabiele metingen van minstens 500 l/h hervat AUTO vanaf de teruggelezen pompstand. Bij een te hoge flow regelt AUTO meteen naar het ingestelde doel. De minimumflow blijft 400 l/h.

Bij een softwareherstart laat OpenQuatt de bestaande pompaansturing maximaal 20 seconden met rust terwijl het op verse compressor- en flowgegevens wacht. Dit geldt ook voor de herstartknop en een OTA zonder geldige cyclusoverdracht. Melden alle geconfigureerde buitenunits al vers standby en geen compressortoerental, zonder aanwijzing voor activiteit of een veiligheidsingreep, dan krijgt de stopbevestiging maximaal 30 seconden zonder de pompen op te jagen. Voor actieve of onbekende toestand blijft de normale grens van 20 seconden gelden. Bij een watchdogreset of crash geldt het normale opstartpad. Vervalt de overname, dan volgt de gewone compressorstop met minimale uit-tijd vanaf bevestigde stilstand. Bij voldoende verse flow kan AUTO tijdens de naloop verder vanaf de bevestigde teruggelezen pompstand. Zolang de flow aantoonbaar voldoende blijft, krijgt die teruglezing uiterlijk tot 45 seconden na de herstart. Bij te lage of onbevestigde flow, of als de pompstand uitblijft, geldt de bestaande terugval.


Bij een spanningsdip van alleen de Heatpump Controller Q kan een buitenunit nog verwarmen. Na een koude start of brown-out leest OpenQuatt daarom eerst de actuele toestand uit, zonder een opgeslagen software- of OTA-overdracht te gebruiken. Staan de buitenunits al stil, dan volgt de normale startcyclus zonder extra pompnaloop vanwege de herstart.

Alleen een aantoonbaar nog draaiende verwarmingscyclus met voldoende actuele flow en verse systeemaanvoertemperatuur komt voor overname in aanmerking. De gewone beveiligingen blijven actief. Als geselecteerde OpenTherm-gegevens nog ontbreken, kan OpenQuatt de bestaande pomp- en compressorstand tot maximaal vijf minuten na opstart laten staan. Het start geen stilstaande buitenunit en verhoogt in die tijd de compressorstand niet. Verse warmtevraag geeft de normale regeling weer de controle. Bij ingetrokken warmtevraag, verlies van debiet of een veiligheidsingreep, of als de wachttijd verloopt, volgt de gewone stop met naloop en de minimale uit-tijd. Een niet-bevestigde of al gestopte compressor krijgt geen vijf minuten. Een nieuw stroomdipje binnen dezelfde onbesliste overname geeft geen nieuwe wachttijd: dan volgt de normale stop. OpenQuatt onthoudt daarvoor alleen dát een koude overname nog niet was afgerond, geen warmtevraag of pompstand.

OpenQuatt bepaalt de Control Mode opnieuw uit de actuele gegevens; de vorige CM wordt niet teruggezet. Voor Power House gaan alleen de laatst berekende vermogensvraag, het comfortgeheugen en het bijbehorende setpoint eenmalig mee in het bestaande overdrachtsrecord in NVS. Dit voorkomt dat een cyclus boven setpoint zijn vraag verliest doordat de regeling opnieuw met leeg geheugen begint. Herstel vereist het exact bedoelde firmware-image, verse geldige invoer, een volledig gecontroleerde lopende cyclus en een ongewijzigd setpoint. Een gewijzigd setpoint of koude start gebruikt die herinnering niet. Het geplande overdrachtsrecord wordt vóór gebruik duurzaam gewist en schrijft alleen bij een geplande herstart of geslaagde OTA. De aparte markering bij een spanningsdip wordt eenmalig gezet en na de beslissing gewist. Er wordt niet periodiek geschreven. De actuele begrenzingen en toestemming blijven gelden. Langer doorverwarmen bepaalt zijn fase opnieuw uit de bevestigde lopende cyclus en de actuele comfortstopgrens.

Bij een webupload of een download via **Installeren** komt de lopende cyclus alleen in aanmerking voor overname als de transfer korter dan 90 seconden duurt. Modbus en de veiligheidscontroles blijven actief; tijdens een download blijft ook OpenTherm actief. Tussen opeenvolgende veiligheidscontroles moet minder dan 5 seconden zitten. Vlak vóór de herstart controleert OpenQuatt de voorwaarden opnieuw. Bij een te lange transfer, ontbrekende meetwaarden, een handmatige stop of een andere verloren voorwaarde kan de update nog slagen, maar vervalt de overname. Tijdens een actieve update worden aparte opdrachten voor **Restart** en **Safe mode** geweigerd. De beveiligingen en handmatige stop blijven werken.

Bij native ESPHome-OTA (upload via ESPHome zelf) blijft de grens voor overname 45 seconden. Die transfer blokkeert de hoofdloop tijdelijk; dan zijn er geen nieuwe Modbus-polls of regelcontroles. De grens bepaalt of de draaiende cyclus kan worden overgenomen, niet of de firmware-update slaagt. Bij een erg lange onderbreking kan de communicatiewatchdog van de buitenunit zelf ingrijpen. Een upgrade vanaf firmware zonder deze overdracht gebruikt het gewone opstartpad.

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
