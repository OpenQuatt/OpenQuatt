# Heatpump Controller Q-edition aansluiten en in gebruik nemen

Van nieuwe controller naar een werkende OpenQuatt-installatie. De Heatpump Controller Q-edition (HCQ) wordt standaard geleverd met `Single` voorgeïnstalleerd. Je brengt hem eerst online; de web-app begeleidt je daarna bij de juiste configuratie voor jouw opstelling en netwerkverbinding.

## De hoofdroute in vier stappen

1. Maak de CiC en Quatt-buitenunit(s) spanningsloos, verplaats de kabels en voer de eindcontrole uit.
2. Voed de HCQ, schakel de Quatt-buitenunit(s) weer in en stel Wi-Fi in.
3. Open `openquatt.local` en controleer de basisverbinding.
4. Kies in **Quick Start → Configuratie en software-update** de juiste configuratie. Controleer de stabiele software of behoud, als de gekozen build al actief is, de huidige software zonder OTA. Rond daarna Quick Start af.

Daarna werkt OpenQuatt zelfstandig via de web-app. Home Assistant is een optionele vervolgstap voor dashboards en automatisering.

## 1. Controller aansluiten

Schakel eerst de CiC uit en maak alle Quatt-buitenunits spanningsloos, bijvoorbeeld met de werkschakelaar. Maak daarna een foto van de complete aansluitstrook en label de kabels voordat je iets losmaakt.

> [!WARNING]
> Twijfel je over de bedrading of aansluitingen? Stop dan en laat dit door een vakbekwaam installateur uitvoeren.

> [!IMPORTANT]
> De aansluitingen `M1` en `M2` hebben beiden drie connectoren. Sluit enkel de `A` en de `B` aan om storingen te voorkomen. Laat de bovenste aansluiting dus leeg.

De HCQ neemt de signaalkabels van de CiC over. Sluit dezelfde kabel nooit tegelijk op de CiC en de HCQ aan.

### Interactief aansluiten: één stap tegelijk

Gebruik de foto van je eigen CiC als uitgangspunt. De stappenhulp toont steeds één grote stap. Kies een stap bovenaan of gebruik **Vorige** en **Volgende**. Bij stap 4 laat je de ketelkabel nog op de CiC zitten. Vergelijk de aansluiting met de twee voorbeelden en kies OpenTherm of aan/uit. Daarna toont de hulp alleen het bijbehorende aansluitschema.

![Kabels stap voor stap verplaatsen van Quatt CiC naar Heatpump Controller Q-edition](assets/q-edition-kabels-stappen.svg)

### Welke kabel gaat waarheen?

Draadkleuren in de schema's en stappenhulp zijn illustratief. De klemmarkeringen en functies zijn altijd leidend.

| Van de CiC | Naar de HCQ | Zo sluit je aan |
|---|---|---|
| Buitenunit(s) · Modbus `A/G/B` | `M1` · `GND/A/B` | Let goed op de juiste volgorde: `A → A` (rood) en `B → B` (blauw). De groene ader `G` wordt **niet** aangesloten. |
| Kamerthermostaat · OpenTherm | `OTT` | Neem de twee aders over. |
| CV-ketel · OpenTherm | `OTB` | Neem de twee aders over. Sluit OTB alleen aan op de digitale OpenTherm-klemmen van de ketel; gebruik voor een aan/uit-kamerthermostaatingang R1. |
| CV-ketel · aan/uit | `R1` · `COM + NO` | Gebruik R1 voor een aan/uit-kamerthermostaatingang (bijv. RT, RT24 of TA). Het CV-aan/uit-contact van de CiC zit onder een apart afdekkapje. Op R1 blijft de bovenste klem `NC` vrij; gebruik de middelste klem `COM` en de onderste klem `NO`. |
| Quatt flowmeter / PT1000 | `Q` | Steek de bestaande Quatt-sensorstekker over. |
| **Optioneel:** vrijgekomen buitenunit-Modbus `A/G/B` op de CiC | `M2` · `GND/A/B` | Gebruik een aparte RS485-kabel: `A → A`, `B → B`. Ook hier wordt de `G` **niet** aangesloten. |

> [!NOTE]
> Bij de OpenTherm-verbindingen (`OTT` en `OTB`) en het aan/uit-contact (`R1`: `COM` + `NO`) maakt de polariteit of volgorde van de twee aders niet uit. Gebruik wel de genoemde aansluitklemmen.

> [!WARNING]
> Een alternatieve B10-flowmeter kan niet rechtstreeks op `Q` worden aangesloten. Voor deze vervanging moet de kabel worden aangepast met een BC547-transistor en een weerstand van 4,7 kΩ. Volg hiervoor de [aansluithandleiding en pinbezetting](hcq-io-overzicht.md#alternatieve-b10-flowmeter-aansluiten).

> [!IMPORTANT]
> Kies voor de CV-ketel óf `OTB` óf `R1`; gebruik beide routes niet tegelijk.

> [!TIP]
> De Modbusverbinding tussen `M2` en de CiC is optioneel. Activeer daarna **Quatt-app via CiC** onder **Instellingen → Bronnen / integraties** om buitenunitgegevens in de Quatt-app te blijven bekijken. Deze functie staat standaard uit en geeft alleen buitenunitgegevens door, geen thermostaatgegevens. OpenQuatt blijft regelen. Dit staat los van **CiC JSON-feed inlezen**, waarmee OpenQuatt juist gegevens uit de CiC leest.

### M1, M2 en de optionele aansluitingen

- **M1** is de primaire Modbuspoort voor de Quatt-buitenunit(s). Deze verbinding is nodig voor de normale regeling.
- **M2** is de optionele Modbuspoort voor Quatt-app via CiC. Verbind M2 alleen met de vrijgekomen Modbuspoort van de CiC als de Quatt-app moet blijven meekijken. M2 is niet nodig voor CiC JSON-feed inlezen.
- **R2** is een tweede potentiaalvrij wisselrelais met `NC`, `COM` en `NO`. R2 kan optioneel als hulprelais worden ingesteld via **Instellingen → Installatie → Hulprelais (R2)**, bijvoorbeeld om een fancoil, pomp of klep te laten volgen op de warmte- of koelvraag van OpenQuatt, eventueel met nadraaien na afloop van de vraag. Standaard staat deze functie uit en blijft R2 onbekrachtigd. Sluit apparatuur die moet inschakelen bij een actief relais aan op `COM` + `NO`; heb je geen hulpuitgang nodig, laat deze aansluiting dan vrij.
- **T** is een 1-Wire-aansluiting voor een optionele Dallas/DS18B20-temperatuursensor: `+3.3V`, `GND` en `DATA`.

### Aansluitingen op de HCQ

Onderstaand referentiebeeld toont de fysieke positie en functie van alle aansluitingen. De aansluitingen staan op de behuizing aangeduid als `Q`, `R1`, `R2`, `T`, `M1`, `M2`, `OTT` en `OTB`.

> [!IMPORTANT]
> Bij `M1` en `M2` wordt de `GND` niet aangesloten.

[![Referentiebeeld met alle aansluitingen van de Heatpump Controller Q-edition](assets/hcq-aansluitingen-referentie.png)](assets/hcq-aansluitingen-referentie.png)

[Open het referentiebeeld op volledige grootte](assets/hcq-aansluitingen-referentie.png)

Voor de technische functie per aansluiting en de GPIO-koppeling zie [HCQ aansluitingen en technische I/O](hcq-io-overzicht.md).

### Na het overzetten

Controleer in de laatste aansluitstap nog eenmaal `M1`, de gekozen ketelroute, de eventuele `M2`-verbinding en alle stekkers. Sluit daarna de USB-voeding aan op de USB-poort van de HCQ. Schakel vervolgens de Quatt-buitenunit(s) weer in, bijvoorbeeld met de werkschakelaar.

Laat de USB-poort bereikbaar. Je hebt deze later ook nodig voor Wi-Fi provisioning, een firmwarewissel of herstel.

## 2. Wi-Fi instellen

De huidige Q-firmware ondersteunt Wi-Fi en Ethernet. Voor Wi-Fi zijn er twee instelroutes. Op een computer is provisioning via USB meestal het handigst. Op een telefoon of tablet staat de route via het OpenQuatt access point daarom als eerste.

Wil je de HCQ uiteindelijk via Ethernet gebruiken? Sluit de netwerkkabel vóór het opstarten aan. Stel ook Wi-Fi in als je die als herstelroute wilt gebruiken. In Quick Start kies je `Single` of `Duo` en de gewenste verbinding. Wi-Fi en Ethernet zitten in dezelfde Q-firmware.

### Route A: via USB

Deze route schrijft alleen de Wi-Fi-gegevens naar de controller en flasht geen nieuwe firmware.

1. Sluit de HCQ met een USB-datakabel aan op je computer.
2. Open de provisioningtool met de knop hieronder.
3. Klik op **Configureer Wi-Fi** en kies de USB-poort van de controller.
4. Vul de netwerknaam en het wachtwoord in.
5. Wacht tot de controller verbinding heeft en open daarna `http://openquatt.local`.

[Configureer Wi-Fi via USB](install/index.html#wifi-provision-panel)

Gebruik deze route ook als alleen de netwerknaam of het Wi-Fi-wachtwoord is gewijzigd.

### Route B: via het OpenQuatt access point

Kan de controller geen verbinding maken met het ingestelde Wi-Fi-netwerk, dan kan de controller een eigen instelnetwerk (access point) openen:

- netwerknaam: `OpenQuatt`;
- wachtwoord: `openquatt`.

1. Open de Wi-Fi-instellingen van je telefoon, tablet of computer.
2. Verbind met het netwerk `OpenQuatt`.
3. Vul het wachtwoord `openquatt` in.
4. Wacht tot de captive portal opent en kies daar je eigen Wi-Fi-netwerk.
5. Vul het Wi-Fi-wachtwoord in en laat de controller verbinden.
6. Verbind je telefoon of computer weer met je normale netwerk.
7. Open `http://openquatt.local`.

Verschijnt de captive portal niet? Blijf verbonden met `OpenQuatt` en open handmatig [http://192.168.4.1/](http://192.168.4.1/) in je browser.

> [!NOTE]
> Het access point is een tijdelijke configuratieroute en niet bedoeld als normale netwerkverbinding. Ook bij gebruik van Ethernet kan het instelnetwerk beschikbaar zijn. Zonder opgeslagen Wi-Fi-gegevens blijft het open totdat nieuwe gegevens werken en opgeslagen zijn.

## 3. OpenQuatt voor het eerst openen

Open na de netwerkverbinding:

```text
http://openquatt.local
```

Werkt deze naam niet, zoek dan het IP-adres van OpenQuatt in je router en open `http://<ip-adres>`.

Controleer voordat je verdergaat:

- de controller blijft online;
- de firmwareversie wordt getoond;
- ten minste de basisgegevens van de eerste warmtepomp worden bijgewerkt.

Gebruik je een Duo-opstelling, of wijkt de gewenste setup af van de voorgeïnstalleerde `Single` + `Wi-Fi`-build? Controleer de tweede warmtepomp en alle meetwaarden pas volledig nadat je in de volgende stap de juiste setup hebt gekozen.

Zie [Web-app gebruiken](web-app.md) voor bediening, updates, backups en beveiliging.

## 4. Quick Start afronden

Quick Start verschijnt zolang de basisinstellingen nog niet zijn afgerond. De eerste stap heet in de web-app **Configuratie en software-update**. De gemarkeerde kaart toont welke configuratie nu actief is; bij levering is dat normaal `Single`.

Kies hier direct de combinatie die bij je installatie hoort:

- `Single` voor één warmtepomp;
- `Duo` voor twee warmtepompen.

Sluit bij Ethernet eerst de netwerkkabel aan. Kies alleen `Duo` als de installatie daadwerkelijk twee warmtepompen heeft.

Na bevestiging kun je OpenQuatt de nieuwste stabiele release voor de gekozen configuratie laten controleren. Alleen als de softwareversie of configuratie afwijkt, installeert OpenQuatt de juiste stabiele release en start de controller opnieuw op. Een aanwezige dev- of testbuild wordt daarmee vervangen. Is de gekozen build al actief, dan kun je in plaats daarvan **Huidige software behouden en doorgaan** kiezen; Quick Start gaat dan zonder OTA of herstart verder en het actieve releasekanaal blijft ongewijzigd. Zijn versie en configuratie al correct, dan gaat Quick Start eveneens zonder OTA verder. **Bestaande OpenQuatt-instellingen blijven bij een software-update of configuratiewissel behouden.** Je hoeft bij de eerste ingebruikname dus niet via **Instellingen → Systeem → Updates** te wisselen. Open na een herstart zo nodig opnieuw `http://openquatt.local` en ga verder met Quick Start.

Daarna geef je aan welke Quatt Hybrid en installatie je hebt. V1, V1.5 en V2 beschrijven de generatie van de warmtepomp en staan los van de keuze voor `Single` of `Duo`.

- Kies `V1` bij model `AMM4`: flowmeter bij de CV-ketel en vorstbeveiligingsklep buiten de buitenunit. Dit geldt ook voor een gemengde V1/V1.5 Duo.
- Kies `V1.5` bij model `AMM4-V1.5`: flowmeter in de buitenunit en onder de CV-ketel alleen een kleine clip-on temperatuursensor.
- Kies `V2` bij model `AMH6` of `AMH6-2`: flowmeter in de buitenunit en onder de CV-ketel alleen een kleine clip-on temperatuursensor.

Volg de route die de web-app voor jouw installatie toont. De basisstappen zijn:

1. **Configuratie en software-update:** `Single` of `Duo`; controleer de stabiele main-release of behoud de huidige software zonder OTA als de gekozen build al actief is.
2. **Kies je Quatt Hybrid:** V1, V1.5 of V2.
3. **Flowmeting configureren:** controleer en activeer de juiste flowbron.
4. **Thermostaatgegevens configureren:** kies waar kamertemperatuur en kamer-setpoint vandaan komen.
5. **Aanvullende warmtebron:** leg vast of een warmtebron is aangesloten, of deze hybride mag meeverwarmen bij een vermogenstekort en of deze mag overnemen wanneer geen warmtepomp beschikbaar is.
6. **Kies de verwarmingsstrategie:** kies hoe OpenQuatt de verwarming regelt.
7. **Werk de regeling uit:** stel Power House of de stooklijn verder in.
8. **Flowregeling en afstelling:** leg vast hoe de pomp geregeld moet worden en welke waarden daarbij horen.
9. **Watertemperatuur beveiligen:** controleer de normale bovengrens en de tripgrens.
10. **Stille uren en niveaus:** stel het stille venster en de compressorlimieten voor dag en nacht in.
11. **Gebruiksstatistieken:** controleer of OpenQuatt beperkte technische systeemstatus, aan/uit-statussen van functies en configuratiekeuzes zoals Quatt Hybrid-versie, verwarmingsstrategie, flowbron en regelbronnen mag delen; tijdens een nieuwe Quick Start staat dit standaard aan en kan het hier worden uitgezet. Gemeten of ingestelde temperaturen, wifi-gegevens, gebruikersnamen en wachtwoorden worden nooit meegestuurd.
12. **Prestatiemetingen:** kies of OpenQuatt stabiele verwarmingsmetingen mag delen voor validatie van het prestatiemodel; tijdens een nieuwe Quick Start staat dit standaard uit en kan het hier worden aangezet.
13. **Bevestigen en afronden:** controleer je keuzes en markeer Quick Start als voltooid.

Bij een koude verwarmingsstart circuleert OpenQuatt eerst water en controleert daarna de uitgaande temperatuur van iedere aangesloten ODU. Onder `5 °C` blijven de compressoren uit; met `Overnemen wanneer de warmtepomp niet beschikbaar is` kan de aanvullende warmtebron voorverwarmen. Tussen `5 en 12 °C` starten de warmtepompen zelfstandig; met `Hybride verwarmen bij vermogenstekort` helpt de aanvullende warmtebron tijdelijk mee. Vanaf `12 °C` geldt de normale warmteregeling. Een algemene startgrens van `18 °C` wordt niet toegepast.

## Je installatie is klaar wanneer

- `openquatt.local` stabiel bereikbaar is;
- Quick Start volledig is afgerond;
- de warmtepompgegevens worden bijgewerkt;
- aanvoertemperatuur, flow en buitentemperatuur aannemelijke waarden tonen.

Vanaf dit punt kun je OpenQuatt zelfstandig via de web-app gebruiken. Home Assistant en het dashboard zijn optionele vervolgstappen.

## Passief leren voor Power House

Op Heatpump Controller Q Single en Duo kan Power House optioneel **passief leren**. Je vindt dit in de web-app onder [**Leren**](web-app/leren.md).

Na inschakelen verzamelt OpenQuatt alleen geschikte verwarmingsperioden en schat het warmteverlies van de woning en een bijbehorende woninglijn. De verzamelde leerdata blijft na een herstart of software-update bewaard, en de gekozen aan/uit-stand blijft behouden. **Passief leren staat standaard aan**; bewust uitschakelen blijft ook na een herstart of update behouden.

De functie is observerend: een geleerd model wordt niet automatisch toegepast en verandert geen warmtevraag, compressorregeling of ketelaansturing. De web-app toont de verzamelstatus, blokkaderedenen, meetpunten en - zodra er voldoende bruikbare data is - een voorlopige geleerde lijn. Via **Leerdata wissen** kan de opgeslagen leerhistorie expliciet worden verwijderd.

De kwaliteit van het model hangt af van voldoende geschikte metingen over verschillende buitentemperaturen. Een beschikbare schatting is daarom diagnostische informatie en geen garantie op energiebesparing.

## Configuratie later wijzigen

Heb je Quick Start al afgerond en verandert de installatie later, dan kun je de opstelling of netwerkvoorkeur alsnog via de web-app wijzigen. Maak voor de zekerheid eerst een backup; de bestaande OpenQuatt-instellingen blijven tijdens de update of wissel behouden.

Open in de web-app **Instellingen → Systeem** en kies bij **Updates** voor **Openen**. Onder **Geavanceerd** vind je, wanneer beschikbaar, **Opstelling wisselen**.

- Gebruik **Opstelling wisselen** om tussen `Single` en `Duo` te wisselen.
- Wijzig V1, V1.5 of V2 onder **Instellingen → Installatie**; daarvoor is geen firmwarewissel nodig.
- Gebruik voor alleen een andere Wi-Fi-netwerknaam of een ander wachtwoord opnieuw **Configureer Wi-Fi via USB** of het OpenQuatt access point.

> [!IMPORTANT]
> Wi-Fi en Ethernet gebruiken dezelfde Q-firmware. Kies je netwerkvoorkeur bij **Connectiviteit**. Sluit de Ethernetkabel aan voordat je Ethernet kiest. Voor een wissel tussen Single en Duo installeer je andere firmware. Gebruik je nog een oude netwerkbuild? Lees dan [hoe je overstapt](web-app/onderhoud.md#overstappen-vanaf-een-oude-netwerkbuild).

## Optioneel: toevoegen aan Home Assistant

OpenQuatt werkt nu zelfstandig via de web-app. Wil je Home Assistant gebruiken voor monitoring, dashboards en automatisering? Begin bij [OpenQuatt in Home Assistant](dashboard/README.md) en volg [OpenQuatt koppelen](dashboard/koppelen.md).

> [!IMPORTANT]
> Bij de eerste koppeling geldt een venster van 10 minuten na het opstarten. Is dat verlopen, zet de controller één keer kort uit en weer aan voordat je koppelt. Volg de handleiding om OpenQuatt te koppelen. Daar lees je ook hoe de verbinding wordt beveiligd en wanneer je een area kunt selecteren.

## Als het niet lukt

- **Geen USB-poort zichtbaar:** controleer of je een USB-datakabel gebruikt en probeer een andere USB-poort.
- **Instabiel of onverklaarbaar gedrag:** een USB-voedingsadapter van onvoldoende kwaliteit of vermogen kan vreemde storingen veroorzaken. Probeer een andere, betrouwbare voedingsadapter.
- **Geen captive portal:** controleer dat je met `OpenQuatt` bent verbonden en open zo nodig `http://192.168.4.1`.
- **`openquatt.local` opent niet:** zoek het IP-adres in je router.
- **Geen warmtepompdata:** controleer voeding, communicatiebedrading en of `Single` of `Duo` klopt.
- **Niet gevonden in Home Assistant:** controleer eerst of de web-app lokaal bereikbaar is.

Ben je het wachtwoord vergeten of wil je Home Assistant of Wi-Fi herstellen? Volg [Herstelpagina gebruiken](web-app/herstel.md#herstelpagina-gebruiken).

Ga voor verdere diagnose naar [Problemen oplossen](problemen-oplossen.md). Gebruik [Handmatige installatie](handmatige-installatie.md) alleen als de normale installer niet werkt.
