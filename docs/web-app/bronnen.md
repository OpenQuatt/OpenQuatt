# Bronnen en integraties

Een bron levert een waarde aan OpenQuatt, bijvoorbeeld de kamertemperatuur. Het inschakelen van een verbinding en het kiezen van die verbinding als bron zijn twee afzonderlijke stappen.

## Een bron instellen en controleren

1. Open **Instellingen → Bronnen / integraties** en stel de benodigde verbinding in.
2. Open **Sensorselectie** en kies de bron voor het betreffende signaal.
3. Controleer of de getoonde waarde geldig en aannemelijk is. De gekozen waarde is wat de regeling daadwerkelijk gebruikt.
4. Verander één bron tegelijk. Zie je een terugval naar een andere bron, controleer dan de verbinding en de geldigheid van de aangeleverde waarde.

`Auto` kiest volgens de regels van het betreffende signaal; het betekent niet dat altijd dezelfde integratie voorrang heeft. Een dauwpuntbron gebruikt bijvoorbeeld de hoogste geldige waarde, terwijl buitentemperatuur de laagste geldige waarde gebruikt. Zie [Instellingen en meetwaarden](../instellingen-en-meetwaarden.md#5-bronselectie) voor de bronregels.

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

Koppelingen blijven lokaal op de controller opgeslagen. Na een herstart zijn
meetwaarden pas geldig zodra nieuwe advertenties binnenkomen. Een meting
verloopt na vijf minuten. Stel de sensor bij voorkeur in op een nieuwe meting
om de 30 tot 60 seconden, zodat er marge is als OpenQuatt een advertentie mist.
Laat voor dauwpuntbewaking temperatuur en relatieve luchtvochtigheid samen
uitzenden. Bij BTHome met een packet ID vernieuwt een herhaling met hetzelfde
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
- `CiC JSON-feed inlezen`: haalt gegevens uit de CiC op via je lokale netwerk; open `Adres aanpassen` onder deze schakelaar om het feed-adres in te stellen;
- `MQTT inputbronnen`: configureer een broker voor externe MQTT-bronwaarden zoals dauwpunt, buiten- en kamerwaarden, het aanvoertarget en toestemmingssignalen, en zet ongebruikte topics uit;
- `API inputbronnen`: lever dezelfde externe bronwaarden via lokale HTTP-endpoints aan;
- `Quatt-app via CiC`: geeft alleen buitenunitgegevens via de Modbusverbinding op M2 door aan de CiC, zodat de Quatt-app kan meekijken.

## CiC: kies de functie die je echt nodig hebt

De CiC is de originele Quatt-controller. Je kunt hem op twee manieren blijven gebruiken:

| Als je dit wilt | Schakel in | Wat gebeurt er? | Niet nodig voor |
|---|---|---|---|
| CiC-waarden als bron gebruiken | `CiC JSON-feed inlezen` | OpenQuatt leest de lokale JSON-feed van de CiC. Daaruit kunnen onder meer setpoint, kamerwaarden, aanvoertemperatuur en flow beschikbaar komen. | De Quatt-app behouden. |
| Buitenunitgegevens in de Quatt-app blijven bekijken | `Quatt-app via CiC` | OpenQuatt geeft via Modbus op M2 alleen buitenunitgegevens door aan de CiC. Thermostaatgegevens gaan niet mee. | CiC-waarden als bron gebruiken. |

Je kunt één functie inschakelen, beide combineren, of beide uit laten. Gebruik je geen CiC meer, laat beide schakelaars uit.

Voor **CiC JSON-feed inlezen** open je **Adres aanpassen** en vul je het lokale feed-adres van je CiC in, bijvoorbeeld `http://<ip-adres>:<poort>/beta/feed/data.json`. Zet deze schakelaar alleen aan als je ook werkelijk één of meer CiC-bronnen kiest onder **Sensorselectie**. De infoknop naast iedere verbinding geeft extra uitleg.

Voor **Quatt-app via CiC** verbind je `M2` met een aparte RS485-kabel met de vrijgekomen Modbuspoort van de CiC. Dit is alleen beschikbaar op de Heatpump Controller Q. Deze Modbusverbinding geeft uitsluitend buitenunitgegevens door; thermostaatgegevens zoals kamertemperatuur en kamer-setpoint gaan niet naar de CiC. OpenQuatt blijft de warmtepomp regelen; besturingscommando's via deze M2-koppeling worden niet overgenomen. De CiC heeft zijn eigen voeding en netwerkverbinding nodig om gegevens aan Quatt door te geven. Deze functie heette eerder **CiC-compatibiliteit**. Zie voor de aansluiting [Q-edition aansluiten](../q-edition.md#welke-kabel-gaat-waarheen).

## Optionele externe regeldoelen

Onder `Sensorselectie` in dezelfde groep kies je per signaal welke bron OpenQuatt gebruikt. Naast de kaarten voor buiten-, kamer- en aanvoerwaarden staat daar `Externe warmtevraag (Power House)`: een optionele externe vermogensvraag, alleen voor de Power House-strategie, standaard op `Niet gebruiken`. Zet je die op Home Assistant of API-invoer, dan vervangt jouw waarde uitsluitend de vermogensschatting van het huismodel; de kaart laat zien of Power House die externe waarde daadwerkelijk gebruikt of is teruggevallen op het model. Zie [Power House](../power-house.md).

Daarnaast staat er `Aanvoertarget (stooklijn)`: een optionele externe aanvoertemperatuur, alleen voor de stooklijnregeling, standaard op `Stooklijn`. Zet je die op OpenTherm-thermostaat, Home Assistant, API-invoer of MQTT, dan vervangt jouw waarde uitsluitend het berekende stooklijntarget; de kaart laat zien of de regeling dat externe target daadwerkelijk gebruikt of is teruggevallen op de stooklijn. Zie [Stooklijnregeling](../water-temperature-control.md#extern-aanvoertarget-optioneel).

## Warmtetoestemming

Voor `Warmtetoestemming` (`Heating Enable Source`) betekent `Niet gebruiken`: geen externe toestemmingsvoorwaarde; de strategie bepaalt zelf of warmte nodig is. Tijdens Quick Start vervangt een strategieswitch deze keuze automatisch door `Niet gebruiken` voor `Power House`, of door de gekoppelde en actieve thermostaatbron voor `Water Temperature Control`. Buiten Quick Start toont `Instellingen → Verwarmen` alleen een advies met knop en wordt de instelling niet stil overschreven. Afwijkende combinaties (zone-regeling, volledig weersafhankelijk) blijven mogelijk. De buitentemperatuur staat normaliter op `Auto` en gebruikt de buitenunit.

Dezelfde groep toont compacte diagnostiek voor OpenTherm en CIC, zoals linkstatus, JSON-feedstatus, kamertemperatuur, setpoint, flow en waterdruk voor zover de aangesloten apparaten deze waarden leveren.

Laat dit met rust zolang OpenQuatt logisch werkt. Verander liever een instelling per keer en kijk daarna wat het systeem doet.


## Zo controleer je dat het gelukt is

Open **Overzicht** en vergelijk de gebruikte waarde met de bron. Controleer in **Sensorselectie** of de bedoelde bron actief is of dat OpenQuatt een fallback gebruikt. Bij een ontbrekende of verouderde waarde controleer je eerst de verbinding; zie ook [Problemen oplossen](../problemen-oplossen.md).

## Verder

- [Overzicht van de web-app](../web-app.md)
- [Problemen oplossen](../problemen-oplossen.md)
