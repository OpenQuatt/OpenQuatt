# Bluetooth-sensoren

OpenQuatt ontvangt temperatuur en luchtvochtigheid rechtstreeks via Bluetooth Low Energy (BLE). Je kunt één sensor voor de kamertemperatuur kiezen en het dauwpunt in meerdere ruimtes bewaken.

Bij een nieuwe installatie staat de ontvangst uit. Na een update blijven de opgeslagen koppelingen en de stand van de ontvanger behouden.

## Ondersteunde Bluetooth-sensoren

**Controleer het model en de firmware.** Bij de Xiaomi LYWSD03MMC met originele firmware leest OpenQuatt de sensor via een korte Bluetooth-verbinding uit. Bij SwitchBot vraagt de controller tijdens het zoeken extra informatie op. Bij de overige sensoren luistert hij naar de metingen die ze zelf uitzenden.

| Sensor en firmware | Werkt met OpenQuatt? | Wat stel je in? |
| --- | --- | --- |
| Shelly [BLU H&T](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU/ht/) (SBHT-003C), [BLU H&T ZB](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/ht_ZB/) (SBHT-203C) en [BLU H&T Display ZB](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/ht_display/) (SBHT-103C) | **Ja, via BTHome v2** | De sensor moet onversleutelde Bluetooth-metingen uitzenden. Kies **Sensoren zoeken**. |
| [ThermoBeacon](https://www.home-assistant.io/integrations/thermobeacon/), waaronder SensorBlue **WS08** | **Als het [meetbericht](#sensoren-die-hun-meting-uitzenden) overeenkomt** | Kies **Sensoren zoeken**. De controller leest de actuele waarden rechtstreeks uit het Bluetooth-bericht. |
| ThermoPro **TP357**, **TP357S**, **TP358**, **TP358S**, **TP359** en **TP393** | **Ja, voor temperatuur en luchtvochtigheid** | Kies **Sensoren zoeken**. OpenQuatt ontvangt de [meetberichten](#sensoren-die-hun-meting-uitzenden) rechtstreeks, zonder Home Assistant. |
| SwitchBot **Meter**, **Meter Plus**, **Indoor/Outdoor Thermo-Hygrometer**, **Meter Pro** en **Meter Pro CO₂** | **Ja, voor temperatuur en luchtvochtigheid** | Kies **Sensoren zoeken**. Je hebt geen SwitchBot Hub nodig. |
| Xiaomi Mijia **LYWSD03MMC** met originele Xiaomi-firmware | **Ja, als de sensor uitlezen via Bluetooth toestaat** | Laat de originele firmware staan. Sluit apps die met de sensor verbonden zijn en kies **Sensoren zoeken**. |
| Xiaomi Mijia **LYWSD03MMC** met [PVVX-firmware](https://github.com/pvvx/ATC_MiThermometer) | **Ja, met het juiste uitzendformaat** | Kies **BTHome v2** zonder versleuteling. Oudere versies kunnen ook **ATC1441** of **PVVX Custom** aanbieden. |
| Xiaomi Mijia **LYWSD03MMC** met [ATC1441-firmware](https://github.com/atc1441/ATC_MiThermometer) | **Ja, in ATC-formaat** | Kies **Custom** in ATC1441. De optie **Mi Like** werkt niet. |
| Andere BLE-thermometers, bijvoorbeeld MHO-C401, MHO-C401N of Qingping CGDK2 met passende PVVX-firmware | **Afhankelijk van het bericht** | Controleer de [PVVX-modellijst](https://github.com/pvvx/ATC_MiThermometer) voor jouw hardwareversie en kies onversleuteld **BTHome v2**. Test de ontvangst voordat je de sensor voor de regeling kiest. |
| Andere sensoren met **BTHome v1** (ook wel **HA BLE**) of **BTHome v2** | **Als het [meetbericht](#sensoren-die-hun-meting-uitzenden) geschikt is** | Kies bij voorkeur onversleuteld **BTHome v2**. Als je van uitzendformaat wisselt, verwijder dan de oude koppeling en voeg de sensor opnieuw toe. |
| Versleutelde meetberichten en andere sensoren die een verbinding vereisen | **Nee** | OpenQuatt ontsleutelt geen meetberichten. Alleen bij de LYWSD03MMC maakt OpenQuatt een Bluetooth-verbinding. |

Voor **kamertemperatuur** volstaat een temperatuurmeting. Voor **dauwpuntbewaking** moeten temperatuur en relatieve luchtvochtigheid uit dezelfde meting komen. Kies bij sensoren die zelf metingen uitzenden bij voorkeur een interval van 30 tot 60 seconden.

De ondersteuning voor ThermoBeacon, ThermoPro, de drie Shelly-modellen en BTHome v1 is getest met voorbeeldberichten. Controleer op de definitieve plek of de metingen regelmatig binnenkomen voordat je de sensor voor de regeling gebruikt.

### Shelly BLU H&T

Deze drie modellen zenden elke minuut een meting uit. Een zoekronde duurt ook één minuut. Verschijnt de sensor niet meteen, kies dan opnieuw **Sensoren zoeken**. Bij de BLU H&T Display ZB bevat een losse knopmelding geen temperatuur. Wacht op de volgende meting.

### ThermoBeacon

De WS08 is ook verkrijgbaar onder andere merknamen. Het modelnummer alleen geeft geen zekerheid over het uitzendformaat. OpenQuatt gebruikt de actuele temperatuur en luchtvochtigheid. Berichten met historische minimum- en maximumwaarden tellen niet mee.

### ThermoPro

Controleer de Bluetooth-naam, bijvoorbeeld `TP359 (0C87)`. Kies de sensor voor de kamertemperatuur of vink **Gebruiken voor dauwpuntbewaking** aan. Je kunt beide functies tegelijk gebruiken. De TempSpike-vleesthermometers vallen buiten deze ondersteuning.

### Xiaomi LYWSD03MMC met originele firmware

Tijdens **Sensoren zoeken** probeert de controller ook verbinding te maken met LYWSD03MMC-sensoren in de buurt. Een sensor verschijnt na de eerste geldige uitlezing. OpenQuatt gebruikt hiervoor geen sleutel of Bluetooth-koppeling met een pincode. De controller kan de identiteit van de zender niet verifiëren. Controleer het adres en de meting voordat je een sensor aan de regeling toewijst.

Na het zoeken leest OpenQuatt alleen opgeslagen Xiaomi-sensoren uit. De controller wacht na een geslaagde meting twee minuten op de volgende uitleesronde. Daarna moet hij eerst weer een geschikt Bluetooth-bericht van die sensor ontvangen. Hij leest één sensor tegelijk uit. Tijdens de verbinding pauzeert het luisteren naar andere sensoren even.

Mislukt de verbinding, dan probeert OpenQuatt het vanzelf opnieuw. De vorige meting houdt haar oorspronkelijke tijdstip en vervalt na vijf minuten. Laat Bluetooth aan. Sluit een verbonden telefoonapp en controleer of de sensor dichter bij de controller wel regelmatig nieuwe metingen geeft.

De actieve uitlezing is getest met één fysieke LYWSD03MMC naast drie BTHome-sensoren. Het modelnummer alleen garandeert geen werking met elke hardware- en firmwareversie.

### SwitchBot

Tijdens **Sensoren zoeken** vraagt OpenQuatt extra informatie op bij Bluetooth-apparaten in de buurt. Zo herkent de controller het model. Hij maakt hiervoor geen verbinding met de SwitchBot. De sensor verschijnt zodra de controller ook een geldige meting ontvangt. Vergelijk het adres en de waarden met je eigen sensor voordat je hem toevoegt.

Na het zoeken luistert de controller naar de berichten van opgeslagen sensoren. Sommige oudere meters geven hun meting alleen op aanvraag door. Als er nog geen meting is of de laatste meting minstens 90 seconden oud is, scant de controller maximaal 15 seconden actief. Zo nodig herhaalt hij dat na 90 seconden. Tijdens een wifi-roamingscan luistert hij alleen.

Je kunt de temperatuur gebruiken als kamertemperatuur en de luchtvochtigheid samen met de temperatuur voor dauwpuntbewaking. Bij de Meter Pro CO₂ leest OpenQuatt de CO₂-waarde niet uit.

## Een sensor toevoegen

1. Open **Instellingen → Bronnen / integraties → Bluetooth-sensoren → Aanpassen**.
2. Zet **Bluetooth-ontvangst** aan en kies **Sensoren zoeken**. De controller zoekt één minuut.
3. Kies **Toevoegen** bij de gevonden sensor. Geef de sensor een herkenbare naam, bijvoorbeeld *Zolder*. Je kunt maximaal acht sensoren opslaan.
4. Controleer op de definitieve plek de temperatuur, de tijd sinds de laatste meting en de signaalsterkte in dBm. Een waarde van −65 dBm is sterker dan −85 dBm.

## Kamertemperatuur kiezen

Klik op de sensornaam naast de temperatuur of op **Sensor kiezen**. Wijs één sensor aan en kies daarna **Bluetooth** bij `Room Temperature Source` onder **Sensorselectie**. De ingestelde bron voor de gewenste kamertemperatuur blijft ongewijzigd.

## Dauwpunt bewaken

Vink bij elke gewenste sensor **Gebruiken voor dauwpuntbewaking** aan. Kies bij `Cooling Dew Point Source` voor **Bluetooth** om alleen deze sensoren te gebruiken. Bij **Auto** tellen toegewezen sensoren meteen mee naast Home Assistant, API-invoer en MQTT.

OpenQuatt gebruikt het hoogste geldige dauwpunt. De webapp toont welke ruimte die waarde levert en hoeveel meetparen geldig zijn. Als de sensor een losse temperatuur stuurt, kan het laatste meetpaar ouder zijn. De leeftijd van dat paar staat dan bij het dauwpunt.

- **Eén sensor valt uit.** Zolang er andere geldige meetparen zijn, gebruikt OpenQuatt het hoogste dauwpunt daarvan. De uitgevallen ruimte telt tijdelijk niet mee.
- **Alle toegewezen BLE-sensoren vallen uit.** Bij een verplicht dauwpunt blokkeert koeling ook in **Auto**, zelfs als een andere bron nog meet. Bij dauwpuntsbenadering blijft in **Auto** een hoger geldig extern dauwpunt met veiligheidsmarge de ondergrens bepalen.
- **Je zet de ontvangst uit.** De toewijzingen blijven bewaard. Daardoor kan de verplichte dauwpuntbewaking de koeling blijven blokkeren. Wil je geen Bluetooth-sensoren meer gebruiken, controleer dan eerst de andere bronnen en verwijder de toewijzingen.

## Herstart en back-up

Na een herstart wacht de controller op nieuwe metingen. De koppelingen en toegewezen ruimtes staan lokaal op de controller. De instellingenback-up bevat die toewijzingen niet. Controleer na het terugzetten de sensoren en kies Bluetooth zelf opnieuw als bron.

Bij het koppelen controleert OpenQuatt of de sensorgegevens zijn opgeslagen. De bronkeuze onder **Sensorselectie** is een aparte instelling. De webapp controleert daar de actieve keuze. Controleer die opnieuw als de stroom vlak na het wijzigen uitviel.

**Terug naar oudere firmware?** Controleer eerst welke kamertemperatuur en dauwpuntbewaking de regeling dan gebruikt. Verwijder vóór de installatie de koppelingen die de oudere versie nog niet ondersteunt, zoals BTHome v1, ThermoBeacon, ThermoPro, SwitchBot of Xiaomi met originele firmware. Anders kan die versie alle Bluetooth-instellingen als onleesbaar beschouwen. Oudere versies kunnen ook BTHome v2-metingen met extra velden overslaan.

## Problemen oplossen

**Sensor niet gevonden?** Controleer het uitzendformaat en zoek opnieuw. Als de sensor minder dan één keer per minuut uitzendt, kan de zoekronde te kort zijn.

**Geen actuele meting?** Een meting verloopt na vijf minuten. Controleer de batterij en de signaalsterkte. Kijk of de metingen terugkomen als je de sensor dichter bij de controller legt.

Zie je **Ontvangerfout**, dan kon de controller de Bluetooth-ontvanger niet starten of stoppen. De regeling gebruikt dan geen BLE-metingen. Herstart de controller en controleer de ontvangst.

Als je de ontvangst uitzet, stopt de controller met scannen en wist hij de metingen. Hij houdt het geheugen voor Bluetooth vast zodat je de ontvangst direct weer kunt aanzetten. Start je de controller opnieuw op met de ontvangst uit, dan komt dat geheugen vrij. Is er bij de eerste inschakeling te weinig aaneengesloten geheugen, dan probeert de controller het elke 30 seconden opnieuw.

**Opslaan mislukt?** Controleer de instellingen en probeer het opnieuw. Zie je **Bluetooth-instellingen onleesbaar**, herstart dan eerst de controller. Als onduidelijk is welke ruimtes bewaakt werden, kan **Auto** de koeling blokkeren.

Blijft de melding staan? Kies alleen **Alle Bluetooth-koppelingen wissen** als je de sensoren opnieuw wilt koppelen. Na bevestiging staan de ontvangst en alle Bluetooth-toewijzingen uit. **Koeling kan dan weer starten zonder dauwpuntbewaking via Bluetooth.** Controleer de kamerbron en de dauwpuntbewaking voordat je weer koelt.

## Technische eisen

De LYWSD03MMC moet een verbindbaar MiBeacon-bericht uitzenden vanaf een openbaar Bluetooth-adres (service `0xFE95`, product `0x055B`). OpenQuatt gebruikt dat bericht om het model te herkennen. Via GATT leest de controller daarna temperatuur, relatieve luchtvochtigheid en batterijspanning uit. Het statusbericht bevat de batterijspanning in `battery_mv`.

### Sensoren die hun meting uitzenden

De sensor moet met een stabiel Bluetooth-adres uitzenden. OpenQuatt herkent de volgende berichten in een gewone BLE-advertentie van maximaal 31 bytes.

| Formaat | Wat leest OpenQuatt? |
| --- | --- |
| [BTHome v2](https://bthome.io/format/) | Service `0xFCD2`, apparaatinfo `0x40` of `0x44`. Eén temperatuur (`0x02`, `0x45`, `0x57` of `0x58`) en eventueel één relatieve luchtvochtigheid (`0x03` of `0x2E`). De veldnummers moeten oplopen. |
| [BTHome v1](https://bthome.io/v1/) | Service `0x181C`. Eén temperatuur (`0x02`, signed 16-bit) en eventueel één relatieve luchtvochtigheid (`0x03` of `0x2E`). De volgorde is vrij. Het gegevenstype en de lengte van elk veld moeten kloppen. |
| ATC1441 | Service `0x181A` met 13 bytes na de service-ID. Het adres in het bericht moet overeenkomen met het zendadres. |
| PVVX Custom | Service `0x181A` met 15 bytes na de service-ID. Ook hier moet het adres overeenkomen. |
| [ThermoBeacon](https://github.com/Bluetooth-Devices/thermobeacon-ble/blob/main/src/thermobeacon_ble/parser.py) | Dezelfde advertentie bevat service-UUID `0xFFF0` en 20 bytes fabrikantgegevens, inclusief ID `0x0010`, `0x0011`, `0x0014`, `0x0015`, `0x0018`, `0x001B` of `0x0030`. Het adres in het bericht moet overeenkomen met het zendadres. De API geeft de batterijspanning in `battery_mv`. |
| [ThermoPro](https://github.com/Bluetooth-Devices/thermopro-ble/blob/main/src/thermopro_ble/parser.py) | Eén advertentie bevat de volledige modelnaam, eventueel met vier hexadecimale tekens tussen haakjes, en 6 of 7 bytes fabrikantgegevens. De eerste byte is `0xC2` of `0x82`. De volgende twee bytes geven de temperatuur in tienden van een graad Celsius (signed, little-endian), daarna volgt de relatieve luchtvochtigheid in procenten. De API gebruikt `thermopro`. |

Bij beide BTHome-versies mogen pakketnummer (`0x00`), batterij (`0x01`), luchtdruk (`0x04`), verlichtingssterkte (`0x05`), dauwpunt (`0x08`), spanning (`0x0C`), CO₂ (`0x12`), TVOC (`0x13`), lage batterij (`0x15`), lichtdetectie (`0x1E`) en knopdruk (`0x3A`) meekomen. Bij v2 mogen ook lichtniveau (`0x64`), apparaattype (`0xF0`) en firmwareversie (`0xF1`, `0xF2`) in het bericht staan.

OpenQuatt berekent het dauwpunt zelf uit het meetpaar. Het slaat onvolledige berichten en berichten met onbekende of dubbele velden over. Een herhaling met hetzelfde pakketnummer vernieuwt de meetleeftijd niet.

### SwitchBot-berichten

OpenQuatt herkent het [SwitchBot-model](https://github.com/OpenWonderLabs/SwitchBotAPI-BLE#device-types) aan de servicegegevens van `0xFD3D` of, bij oudere firmware, `0x0D00` (bytes `00 0D` in het bericht). Het antwoord op een scanverzoek en de meting mogen in aparte berichten van hetzelfde adres staan. Voor fabrikantgegevens van `0x0969` moet ook het adres in het bericht overeenkomen. Bij de Meter en Meter Plus kan de meting in de servicegegevens zelf staan.

## Verder lezen

- [Bronnen en integraties](bronnen.md)
- [Koeling en dauwpuntbewaking](../koelen-technisch.md)
