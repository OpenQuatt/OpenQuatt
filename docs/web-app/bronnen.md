# Bronnen en integraties

Een bron levert een waarde aan OpenQuatt, bijvoorbeeld de kamertemperatuur. Het inschakelen van een verbinding en het kiezen van die verbinding als bron zijn twee afzonderlijke stappen.

## Een bron instellen en controleren

1. Open **Instellingen → Bronnen / integraties** en stel de benodigde verbinding in.
2. Open **Sensorselectie** en kies de bron voor het betreffende signaal.
3. Controleer of de getoonde waarde geldig en aannemelijk is. De gekozen waarde is wat de regeling daadwerkelijk gebruikt.
4. Verander één bron tegelijk. Zie je een terugval naar een andere bron, controleer dan de verbinding en de geldigheid van de aangeleverde waarde.

`Auto` kiest volgens de regels van het betreffende signaal; het betekent niet dat altijd dezelfde integratie voorrang heeft. Een dauwpuntbron gebruikt bijvoorbeeld de hoogste geldige waarde, terwijl buitentemperatuur de laagste geldige waarde gebruikt. Zie [Instellingen en meetwaarden](../instellingen-en-meetwaarden.md#5-bronselectie) voor de bronregels.

Bij **Sensorselectie → Watercircuit → Aanvoertemperatuur** verschijnt voor de lokale PT1000 de schakelaar **PT1000-fouten negeren**. Die onderdrukt alleen twee specifieke FORCE-openfouten; ze blijven geteld en als waarschuwing gelogd. Een onbetrouwbare temperatuur kan dan voor de regeling worden gebruikt: controleer eerst de sensor en bedrading. Een andere bron kiezen verandert de opgeslagen stand niet. Zie [Instellingen en meetwaarden](../instellingen-en-meetwaarden.md#5-bronselectie) voor de details.

## Bluetooth-sensoren

De Heatpump Controller Q **Single en Duo** kunnen temperatuur en luchtvochtigheid rechtstreeks via Bluetooth Low Energy (BLE) ontvangen. De ontvanger zit in de standaardfirmware. Bij een nieuwe installatie staat de ontvangst uit. Na een update blijven de opgeslagen koppelingen en de stand van de ontvanger behouden.

### Ondersteunde Bluetooth-sensoren

**Controleer het model én het uitzendformaat.** Twee identieke thermometers kunnen verschillende berichten uitzenden. OpenQuatt luistert naar de metingen die de sensor zelf uitzendt. Het maakt geen verbinding met de sensor.

| Sensor en firmware | Werkt met OpenQuatt? | Wat stel je in? |
| --- | --- | --- |
| Xiaomi Mijia **LYWSD03MMC** met originele Xiaomi-firmware | **Nee** | Het originele MiBeacon-formaat wordt niet ondersteund. |
| Xiaomi Mijia **LYWSD03MMC** met [PVVX-firmware](https://github.com/pvvx/ATC_MiThermometer) | **Ja, met het juiste uitzendformaat** | Kies **BTHome v2** zonder versleuteling. Oudere versies kunnen ook **ATC1441** of **PVVX Custom** aanbieden. |
| Xiaomi Mijia **LYWSD03MMC** met [ATC1441-firmware](https://github.com/atc1441/ATC_MiThermometer) | **Ja, in ATC-formaat** | Kies **Custom** in ATC1441. De optie **Mi Like** werkt niet. |
| Andere BLE-thermometers, bijvoorbeeld MHO-C401, MHO-C401N of Qingping CGDK2 met passende PVVX-firmware | **Afhankelijk van het bericht** | Controleer de [PVVX-modellijst](https://github.com/pvvx/ATC_MiThermometer) voor jouw hardwareversie en kies onversleuteld **BTHome v2**. Test de ontvangst voordat je de sensor voor de regeling kiest. |
| Versleutelde berichten, BTHome v1, Xiaomi MiBeacon of sensoren die je alleen via een actieve verbinding kunt uitlezen | **Nee** | OpenQuatt kan deze metingen niet uitlezen. |

De drie **uitzendformaten** zijn getest met voorbeeldberichten. Op de Q Duo-testcontroller is ook met drie fysieke BTHome-sensoren getest. De genoemde modellen zijn voorbeelden op basis van hun firmware. Niet elke hardwareversie is afzonderlijk getest.

Voor **kamertemperatuur** volstaat een temperatuurmeting. Voor **dauwpuntbewaking** moet de sensor temperatuur en relatieve luchtvochtigheid in hetzelfde bericht versturen. Kies bij voorkeur een nieuwe meting om de 30 tot 60 seconden. Bij onversleutelde berichten kan de controller de identiteit van de zender niet verifiëren.

#### Technische eisen voor andere sensoren

De sensor moet met een stabiel Bluetooth-adres uitzenden. OpenQuatt herkent de volgende berichten in een gewone BLE-advertentie van maximaal 31 bytes.

| Formaat | Wat leest OpenQuatt? |
| --- | --- |
| [BTHome v2](https://bthome.io/format/) | Service `0xFCD2`, apparaatinfo `0x40` of `0x44`. Eén temperatuur (`0x02`, `0x45`, `0x57` of `0x58`) en eventueel één relatieve luchtvochtigheid (`0x03` of `0x2E`). Ook pakketnummer (`0x00`), batterij (`0x01`) en spanning (`0x0C`) mogen meekomen. |
| ATC1441 | Service `0x181A` met 13 bytes na de service-ID. Het adres in het bericht moet overeenkomen met het zendadres. |
| PVVX Custom | Service `0x181A` met 15 bytes na de service-ID. Ook hier moet het adres overeenkomen. |

OpenQuatt slaat een BTHome-bericht over als het onbekende of dubbele velden bevat of de veldnummers niet oplopen. Een herhaling met hetzelfde pakketnummer vernieuwt de meetleeftijd niet.

### Een sensor toevoegen

1. Open **Instellingen → Bronnen / integraties → Bluetooth-sensoren → Aanpassen**.
2. Zet **Bluetooth-ontvangst** aan en kies **Sensoren zoeken**. De controller zoekt één minuut.
3. Kies **Toevoegen** bij de gevonden sensor. Geef de sensor een herkenbare naam, bijvoorbeeld *Zolder*. Je kunt maximaal acht sensoren opslaan.
4. Controleer op de definitieve plek de temperatuur, de tijd sinds de laatste meting en de signaalsterkte onder de naam. Een waarde van −65 dBm is sterker dan −85 dBm.

**Zie je de sensor niet?** Controleer het uitzendformaat en de batterij. Leg de sensor tijdelijk dichter bij de controller en zoek opnieuw. Bij een lange tijd tussen twee metingen kan een zoekronde voorbij zijn voordat de sensor iets uitzendt.

### Kamertemperatuur kiezen

Klik op de sensornaam naast de temperatuur of op **Sensor kiezen**. Wijs één sensor aan en kies daarna **Bluetooth** bij `Room Temperature Source` onder **Sensorselectie**. De ingestelde bron voor de gewenste kamertemperatuur blijft ongewijzigd.

### Dauwpunt bewaken

Vink bij elke gewenste sensor **Gebruiken voor dauwpuntbewaking** aan. Kies bij `Cooling Dew Point Source` voor **Bluetooth** om alleen deze sensoren te gebruiken. Bij **Auto** tellen toegewezen sensoren meteen mee naast Home Assistant, API-invoer en MQTT.

OpenQuatt gebruikt het hoogste geldige dauwpunt. De webapp toont welke ruimte die waarde levert en hoeveel meetparen geldig zijn. Als de sensor een losse temperatuur stuurt, kan het laatste meetpaar ouder zijn. De leeftijd van dat paar staat dan bij het dauwpunt.

- **Eén sensor valt uit.** Zolang er andere geldige meetparen zijn, gebruikt OpenQuatt het hoogste dauwpunt daarvan. De uitgevallen ruimte telt tijdelijk niet mee.
- **Alle toegewezen BLE-sensoren vallen uit.** Bij een verplicht dauwpunt blokkeert koeling ook in **Auto**, zelfs als een andere bron nog meet. Bij dauwpuntsbenadering blijft in **Auto** een hoger geldig extern dauwpunt met veiligheidsmarge de ondergrens bepalen.
- **Je zet de ontvangst uit.** De toewijzingen blijven bewaard. Daardoor kan de verplichte dauwpuntbewaking de koeling blijven blokkeren. Wil je geen Bluetooth-sensoren meer gebruiken, controleer dan eerst de andere bronnen en verwijder de toewijzingen.

### Herstart en back-up

Zie je **Ontvangerfout**, dan kon de controller de Bluetooth-ontvanger niet starten of stoppen. De regeling gebruikt dan geen BLE-metingen. Herstart de controller en controleer de ontvangst.

Een meting verloopt na vijf minuten. Na een herstart wacht de controller op nieuwe metingen. De koppelingen en toegewezen ruimtes staan lokaal op de controller. De instellingenback-up bevat die toewijzingen niet. Controleer na het terugzetten de sensoren en kies Bluetooth zelf opnieuw als bron.

## Open-Meteo als buitenbron

De standaardfirmware voor Heatpump Controller Q Single en Duo bevat de
Open-Meteo-buitenbron en Vooruitblik. Stel de locatie in en zet
weersverwachting aan bij [Vooruitblik](leren.md#vooruitblik).
Kies daarna **Auto** of **Open-Meteo** onder **Sensorselectie → Buitentemperatuur**.
Gebruik je al **Auto** en staat weersverwachting aan, dan telt Open-Meteo na
een geldige weeropvraag automatisch mee.

Gebruik je een eigen configuratie bovenop `single.yaml` of `duo.yaml`, verwijder
dan de extra weerinclude; de standaardconfiguratie bevat deze pakketten al.

De bron gebruikt de actuele kwartierwaarde van het KNMI-weermodel via
Open-Meteo. **Auto** neemt die mee bij de keuze van de laagste geldige waarde.
Bij gelijke waarden houdt de buitenbron die al vóór Open-Meteo in de
keuzevolgorde stond voorrang. Zodra het modeltijdstip meer dan 30 minuten oud
is, valt de waarde weg. In **Auto** kan OpenQuatt dan een andere geldige bron
gebruiken. Kies je uitsluitend **Open-Meteo**, dan is de buitentemperatuur
onbeschikbaar zolang de modelwaarde ontbreekt.

De regeling en het leren kunnen de gekozen modeltemperatuur gebruiken. De
antivriesbewaking en de koelbeveiliging zonder dauwpunt blijven hun
buitenreferentie uit de bestaande bronnen halen.

## Bronnen / integraties

Hier beheer je de directe gegevensbronnen en integraties:

- `OpenTherm`: zet de lokale OpenTherm-thermostaatkoppeling aan of uit;
- `MQTT inputbronnen`: configureer een broker voor externe MQTT-bronwaarden zoals dauwpunt, buiten- en kamerwaarden, het aanvoertarget en toestemmingssignalen, en zet ongebruikte topics uit;
- `API inputbronnen`: lever dezelfde externe bronwaarden via lokale HTTP-endpoints aan.

## Noodbedrijf via ijklijn

Werkt de flowmeter niet goed, ga dan naar **Instellingen → Bronnen / integraties → Sensorselectie → Flow → Bronkeuze**. Kies in **Flowpad** de optie **Noodbedrijf via ijklijn**.

De ijklijn stuurt de pomp aan. OpenQuatt vertaalt het bestaande flowsetpoint voor verwarmen of koelen naar iPWM. Het doel moet binnen het geijkte bereik vallen. Bij Duo krijgen beide pompen dezelfde opdracht. De minimumflowcontrole van de warmtepomp gebruikt in deze stand de geschatte flow zodra de pompaansturing en pompstatus bevestigd zijn. Bij Duo moeten beide pompen bevestigd zijn. Een draaiende pomp bevestigt geen werkelijke doorstroming. Er is een ijklijn nodig die met de huidige flowinstellingen is gemaakt via [Flowschatting](instellingen.md#flowschatting).

OpenQuatt schakelt het noodbedrijf alleen in op jouw verzoek. Na een herstart staat het uit. Buiten het geijkte bereik gebruikt OpenQuatt de gewone pompregeling en is de noodflow voor de minimumflowcontrole ongeldig. Kies dan een setpoint binnen het bereik of kies een ander flowpad. Bij ketelbedrijf gebruikt OpenQuatt de gemeten flow.

Tijdens het nadraaien van de pompen houdt OpenQuatt de lowflow-timer op nul zolang de pompen de actuele uitloopsnelheid bevestigen en de geschatte flow voldoende is. Voor een nieuwe compressorstart moeten de pompen de iPWM-opdracht voor het gevraagde flowsetpoint bevestigen.

## Overstappen van de CiC

De live JSON-feed van de CiC is vervallen. Sluit de sensoren en thermostaat aan volgens de [aansluithandleiding van de Heatpump Controller Q](../q-edition.md). Controleer daarna onder **Sensorselectie** of de gekozen bronnen meetwaarden leveren.

De koppeling **Quatt-app via CiC** is vervallen. OpenQuatt stuurt via `M2` geen buitenunitgegevens meer naar de CiC. Bij herstel van een oude back-up slaat OpenQuatt de vervallen CiC-schakelaars en het feed-adres over. Een oude CiC-bronkeuze wordt omgezet naar dezelfde vervangende bron als bij een firmware-update. Volg je warmtepomp in de [OpenQuatt-webapp](../web-app.md). Je kunt ook [eerdere dagtotalen uit CiC Insights overzetten](cic-historie.md).

Bij een firmware-update of herstel van een oude back-up wordt `CIC` vervangen door de lokale aanvoersensor, de ingestelde Q-flowbron of OpenTherm voor kamerwaarden en warmtetoestemming. Gebruikte je CiC voor flow op een V1-installatie, dan schakelt `Q Flow Source` automatisch over naar `Local` voor de flowmeter op de Heatpump Controller Q. Dit geldt ook voor Duo. Voor koeltoestemming wordt `CIC` vervangen door `Niet gebruiken` en behoudt `CIC or HA input` alleen Home Assistant. Controleer deze keuzes na de update. Na een downgrade kunnen eerdere bronkeuzes terugkomen. Dit geldt ook voor `Q Flow Source` omdat de vervangende firmware de eerdere instelling leest. Een OpenTherm-bron vraagt een aangesloten thermostaat die een geldig signaal levert.

## Optionele externe regeldoelen

Onder `Sensorselectie` in dezelfde groep kies je per signaal welke bron OpenQuatt gebruikt. Naast de kaarten voor buiten-, kamer- en aanvoerwaarden staat daar `Externe warmtevraag (Power House)`: een optionele externe vermogensvraag, alleen voor de Power House-strategie, standaard op `Niet gebruiken`. Zet je die op Home Assistant of API-invoer, dan vervangt jouw waarde uitsluitend de vermogensschatting van het huismodel; de kaart laat zien of Power House die externe waarde daadwerkelijk gebruikt of is teruggevallen op het model. Zie [Power House](../power-house.md).

Daarnaast staat er `Aanvoertarget (stooklijn)`: een optionele externe aanvoertemperatuur, alleen voor de stooklijnregeling, standaard op `Stooklijn`. Zet je die op OpenTherm-thermostaat, Home Assistant, API-invoer of MQTT, dan vervangt jouw waarde uitsluitend het berekende stooklijntarget; de kaart laat zien of de regeling dat externe target daadwerkelijk gebruikt of is teruggevallen op de stooklijn. Zie [Stooklijnregeling](../water-temperature-control.md#extern-aanvoertarget-optioneel).

## Warmtetoestemming

Voor `Warmtetoestemming` (`Heating Enable Source`) betekent `Niet gebruiken`: geen externe toestemmingsvoorwaarde; de strategie bepaalt zelf of warmte nodig is. Tijdens Quick Start vervangt een strategieswitch deze keuze automatisch door `Niet gebruiken` voor `Power House`, of door de gekoppelde en actieve thermostaatbron voor `Water Temperature Control`. Buiten Quick Start toont `Instellingen → Verwarmen` alleen een advies met knop en wordt de instelling niet stil overschreven. Afwijkende combinaties (zone-regeling, volledig weersafhankelijk) blijven mogelijk. De buitentemperatuur staat normaliter op `Auto` en gebruikt de buitenunit.

Dezelfde groep toont compacte diagnostiek voor OpenTherm, zoals linkstatus, kamertemperatuur, setpoint en ketelwaterdruk voor zover de aangesloten apparaten deze waarden leveren.

Laat dit met rust zolang OpenQuatt logisch werkt. Verander liever een instelling per keer en kijk daarna wat het systeem doet.


## Zo controleer je dat het gelukt is

Open **Overzicht** en vergelijk de gebruikte waarde met de bron. Controleer in **Sensorselectie** of de bedoelde bron actief is of dat OpenQuatt een fallback gebruikt. Bij een ontbrekende of verouderde waarde controleer je eerst de verbinding; zie ook [Problemen oplossen](../problemen-oplossen.md).

## Verder

- [Overzicht van de web-app](../web-app.md)
- [Problemen oplossen](../problemen-oplossen.md)
