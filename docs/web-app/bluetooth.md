# Bluetooth-sensoren

OpenQuatt ontvangt temperatuur en luchtvochtigheid rechtstreeks via Bluetooth Low Energy (BLE). Je kunt één sensor voor de kamertemperatuur kiezen en het dauwpunt in meerdere ruimtes bewaken.

Bij een nieuwe installatie staat de ontvangst uit. Na een update blijven de opgeslagen koppelingen en de stand van de ontvanger behouden.

## Ondersteunde Bluetooth-sensoren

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

## Problemen oplossen

**Sensor niet gevonden?** Controleer het uitzendformaat en zoek opnieuw. Als de sensor minder dan één keer per minuut uitzendt, kan de zoekronde te kort zijn.

**Geen actuele meting?** Een meting verloopt na vijf minuten. Controleer de batterij en de signaalsterkte. Kijk of de metingen terugkomen als je de sensor dichter bij de controller legt.

Zie je **Ontvangerfout**, dan kon de controller de Bluetooth-ontvanger niet starten of stoppen. De regeling gebruikt dan geen BLE-metingen. Herstart de controller en controleer de ontvangst.

Als je de ontvangst uitzet, stopt de controller met scannen en wist hij de metingen. Hij houdt het geheugen voor Bluetooth vast zodat je de ontvangst direct weer kunt aanzetten. Start je de controller opnieuw op met de ontvangst uit, dan komt dat geheugen vrij. Is er bij de eerste inschakeling te weinig aaneengesloten geheugen, dan probeert de controller het elke 30 seconden opnieuw.

**Opslaan mislukt?** Controleer de instellingen en probeer het opnieuw. Zie je **Bluetooth-instellingen onleesbaar**, herstart dan eerst de controller. Als onduidelijk is welke ruimtes bewaakt werden, kan **Auto** de koeling blokkeren.

Blijft de melding staan? Kies alleen **Alle Bluetooth-koppelingen wissen** als je de sensoren opnieuw wilt koppelen. Na bevestiging staan de ontvangst en alle Bluetooth-toewijzingen uit. **Koeling kan dan weer starten zonder dauwpuntbewaking via Bluetooth.** Controleer de kamerbron en de dauwpuntbewaking voordat je weer koelt.

## Technische eisen voor andere sensoren

De sensor moet met een stabiel Bluetooth-adres uitzenden. OpenQuatt herkent de volgende berichten in een gewone BLE-advertentie van maximaal 31 bytes.

| Formaat | Wat leest OpenQuatt? |
| --- | --- |
| [BTHome v2](https://bthome.io/format/) | Service `0xFCD2`, apparaatinfo `0x40` of `0x44`. Eén temperatuur (`0x02`, `0x45`, `0x57` of `0x58`) en eventueel één relatieve luchtvochtigheid (`0x03` of `0x2E`). Ook pakketnummer (`0x00`), batterij (`0x01`) en spanning (`0x0C`) mogen meekomen. |
| ATC1441 | Service `0x181A` met 13 bytes na de service-ID. Het adres in het bericht moet overeenkomen met het zendadres. |
| PVVX Custom | Service `0x181A` met 15 bytes na de service-ID. Ook hier moet het adres overeenkomen. |

OpenQuatt slaat een BTHome-bericht over als het onbekende of dubbele velden bevat of de veldnummers niet oplopen. Een herhaling met hetzelfde pakketnummer vernieuwt de meetleeftijd niet.

## Verder lezen

- [Bronnen en integraties](bronnen.md)
- [Koeling en dauwpuntbewaking](../koelen-technisch.md)
