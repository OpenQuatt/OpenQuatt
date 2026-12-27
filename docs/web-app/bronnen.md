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

In de experimentele BLE-build voor Heatpump Controller Q Duo staat onder
**Instellingen → Bronnen / integraties** het onderdeel **Bluetooth-sensoren**.
Kies **Aanpassen**, zet de ontvangst aan en zoek naar sensoren. OpenQuatt stelt
de uitgezonden Bluetooth-naam voor als die bij de meting is meegestuurd. Je
kunt zelf een herkenbare sensornaam kiezen. De proef ondersteunt de thermometeradvertenties van
onversleuteld BTHome v2, ATC1441 en PVVX Custom. Kies bij een LYWSD03MMC met
PVVX-firmware een van die advertentieformaten. De originele Xiaomi-firmware
gebruikt MiBeacon en wordt in deze proef niet ondersteund. Schakel voor NimBLE
`oq_include_ble_nimble: "true"` in bovenop `configs/heatpump_controller_q/duo.yaml`.
Voor een proef met Bluedroid gebruik je in plaats daarvan `oq_include_ble: "true"`.

Gevonden en gekoppelde sensoren staan in dezelfde meettabel. Onder de naam zie
je de laatst ontvangen signaalsterkte in dBm, zodra er een waarde beschikbaar is.

- **Kamertemperatuur.** Open de bronkeuze via de naam naast de temperatuur of
  via **Sensor kiezen**. Wijs één sensor aan en kies **Bluetooth** bij
  `Room Temperature Source` onder **Sensorselectie**. Temperatuur volstaat.
  Na opstarten of bij ontvangstverlies wacht OpenQuatt op een verse meting.
  Het setpoint blijft afkomstig van de afzonderlijk ingestelde bron.
- **Dauwpunt.** Vink per bewaakte ruimte de thermometer voor dauwpuntbewaking
  aan. Kies **Bluetooth** of **Auto** bij `Cooling Dew Point Source`. OpenQuatt gebruikt
  het hoogste actuele dauwpunt van de aangewezen sensoren als Bluetooth-waarde.
  Een sensor telt mee zolang het meetpaar van temperatuur en relatieve
  luchtvochtigheid geldig is. Bij uitval blijft OpenQuatt de hoogste geldige
  meting van de overige sensoren gebruiken. De interface toont hoeveel
  toegewezen sensoren nog een geldige meting leveren. Als alle toegewezen
  Bluetooth-sensoren wegvallen, bepaalt de koelbeveiligingsmodus de reactie.
  Bij **Auto** telt de toewijzing direct mee. Met een verplicht dauwpunt
  blokkeert koeling bij volledige uitval, ook als een andere bron nog meet.
  Bij dauwpuntsbenadering blijft een hoger geldig dauwpunt uit een andere
  bron in **Auto** de ondergrens bepalen, inclusief de veiligheidsmarge.

Koppelingen blijven lokaal op de controller opgeslagen. Na een herstart zijn
meetwaarden pas geldig zodra nieuwe advertenties binnenkomen. Een meting
verloopt na vijf minuten. Stel de sensor bij voorkeur in op een nieuwe meting
om de 30 tot 60 seconden, zodat er marge is als OpenQuatt een advertentie mist.
Laat voor dauwpuntbewaking temperatuur en relatieve luchtvochtigheid samen
uitzenden. Als een losse temperatuurmeting nieuwer is dan het laatste
meetpaar, staat de leeftijd van dat paar bij het dauwpunt. Bij BTHome met een packet ID vernieuwt een herhaling met hetzelfde
ID de meetleeftijd niet. Controleer de meetleeftijd en dekkingsstatus op de
definitieve plek van de sensor.
De instellingenbackup bevat in deze proef geen sensortoewijzingen. Kies
Bluetooth na het terugzetten van een back-up zelf opnieuw als bron.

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
