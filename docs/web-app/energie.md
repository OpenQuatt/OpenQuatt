# Energie en resultaten

Gebruik **Energie** om actuele prestaties te bekijken en **Resultaten** om perioden te vergelijken. Beide staan onder **Verbruik**.

| Waarde | Betekenis |
| --- | --- |
| Elektrisch vermogen (W) | Hoeveel elektriciteit de warmtepomp op dit moment gebruikt |
| Thermisch vermogen (W) | Hoeveel warmte de warmtepomp op dit moment levert |
| Energie (kWh) | Verbruik of geleverde warmte over een periode |
| COP | Verhouding tussen geleverde warmte en elektrisch verbruik bij verwarmen |
| EER | Vergelijkbare verhouding bij koelen |

De actuele COP toont `—` in CM1 (voorloop/naloop), tijdens opstart en ontdooien, of als bedrijfstelemetrie ontbreekt of verouderd is. Buiten CM1 verschijnt COP zodra de compressor bij verwarmen draait en de gemeten warmteafgifte positief is. Negatief thermisch vermogen blijft zichtbaar en telt mee in de netto energiebalans.

Vergelijk dezelfde periode en let op verschillen in buitentemperatuur en gebruik. Eén kort moment vertelt weinig over de prestaties van een hele dag.

## Resultaten

`Resultaten`, onder `Verbruik`, bundelt opgeslagen resultaten en historie. Gebruik dit scherm om prestaties over een langere periode te vergelijken. Voor een snelle diagnose van het actuele regelgedrag is `Diagnose` geschikter.

COP is geleverde warmte gedeeld door **elektrisch verwarmen**; EER is geleverde koeling gedeeld door **elektrisch koelen**. Beide verbruikstellers bevatten ook pomp, voorloop/naloop en standby. Standby volgt de laatst gebruikte verwarmings- of koelmodus, ook na een herstart. Een nieuwe installatie begint bij verwarmen totdat de eerste koelsessie start.

Handmatig verwarmen of koelen in CM100 bepaalt hetzelfde energiedoel; service zonder gekozen thermische modus behoudt het vorige doel.

De bestaande ESPHome-tellers voor totaal, verwarmen en koelen blijven behouden. De nieuwe toerekening geldt vanaf de update; opgeslagen tellerstanden worden niet aangepast. Dag- en cumulatieve COP/EER kunnen daardoor bij bestaande metingen nog afwijken van de herberekende Resultaten. In de grafiektooltip staan alleen elektrisch verwarmen en elektrisch koelen.

Voor COP in Resultaten wordt elektrisch verwarmen berekend als totaal min koelen, ook voor opgeslagen historie. Hiermee telt eerder niet-toegerekende pomp/standby mee zonder de opgeslagen gegevens te wijzigen. Achteraf is niet betrouwbaar te bepalen welk deel daarvan bij koelen hoorde.

Wil je eerdere dagtotalen uit de Quatt-app meenemen? Zie [CiC-historie overzetten](cic-historie.md) voor de download en importstappen.

### Vaste tarieven gebruiken

Ga naar **Instellingen → Tarieven en kosten**. Vul je prijs per kWh en, indien van toepassing, per m³ in, inclusief btw en belastingen. Kies voor die energiedragers **Vast** als tariefbron. Op een controller zonder dynamische tarieven gebruik je de schakelaars voor vaste tarieven. Een tarief van nul is ook geldig. Bij **Laagste kosten** tellen de actuele prijzen mee voor de keuze van de warmtebron. Eerder geboekte kosten blijven gelijk.

Bij **Stroom → Vast** kun je kiezen tussen **Enkeltarief** en **Dubbeltarief**. Vul bij dubbeltarief het normaal- en daltarief en de begin- en einduren van je contract in (hele uren). Bij **23 → 7** geldt het daltarief vanaf 23.00 uur tot 07.00 uur lokale tijd. Kies de Nederlandse variant als je contract ook daluren kent in weekenden en op de [gebruikelijke feestdagen bij Liander](https://www.liander.nl/tarieven/enkeltarief-of-dubbeltarief). Zijn de begin- en einduren gelijk, dan worden er geen stroomkosten geboekt totdat je verschillende uren instelt. Ontbreekt het daltarief, dan blijft verbruik in de daluren ongeprijsd. Bestaande instellingen blijven op enkeltarief. Eerder geboekte kosten en historische dagen worden niet aangepast.

Kies onder **Installatie → Aanvullende warmtebron** of je ketel op gas of elektriciteit werkt. OpenQuatt schat gas op basis van ongeveer 8,79 kWh nuttige warmte per m³. Bij elektrische bijverwarming zonder eigen ingangsmeting gebruikt OpenQuatt 1 kWh elektriciteit per kWh nuttige warmte. Daarvoor moet de warmte van die bron in het cv-circuit meetbaar zijn. Het gaat om gebruikskosten van de verwarming en koeling die OpenQuatt meet, niet om de volledige energierekening of apart tapwaterverbruik.

**Resultaten** toont stroom, gas en het totaal van de geregistreerde kosten. Een streepje betekent dat er voor die bron geen bedrag bekend is. De energie-export neemt geregistreerde bedragen en het bekende ongeprijsde verbruik mee. Bewaar zo'n export vóór een terugrol: oudere firmware kan de energiedata lezen, maar registreert en exporteert geen kosten.

### Dynamische tarieven gebruiken

Op een Q-controller kun je onder **Instellingen → Tarieven en kosten** voor stroom en gas afzonderlijk **Uit**, **Vast** of **Dynamisch** kiezen. OpenQuatt gebruikt de Nederlandse EnergyZero-prijsreeks voor stroom per kwartier en voor gas per dag. Vul de inkoopvergoeding van je eigen contract in, inclusief btw. De getoonde bedragen zijn een schatting van de variabele kosten, niet je volledige energierekening.

Stroom kan dynamisch zijn terwijl gas vast staat, of omgekeerd. Bij een tijdelijk ontbrekende dynamische prijs kan de kostenboeking de laatst bekende prijs uit dezelfde tariefperiode gebruiken. Dat is een schatting. Voor **Laagste kosten** is een actuele prijs nodig. Een nieuw tarief wijzigt geen eerder geboekte kosten. Rond de jaarwisseling kunnen de Nederlandse energiebelasting (middernacht) en de gasmarktprijs (06:00) op verschillende momenten wijzigen.

Kies bovenaan **Resultaten → Energiehistorie** tussen **kWh** en **€**. De kostenweergave stapelt stroom en gas per periode. Bij ontbrekende kosten telt Verbruik een bekend vast tarief mee zodra het archief genoeg informatie bevat over het ontbrekende volume. Voor gas kan dat een al bewaard geschat gasvolume zijn. Ook een aanvulling op de eerste dag van een ongepland tarief is een schatting, omdat de prijs die dag na middernacht kan zijn gewijzigd. De aanvulling geldt voor dag- en periodetotalen. Uurboekingen en export blijven oorspronkelijk. Bij **Dag** zie je het dagbedrag en de geboekte kosten per uur. Bij een gewone herstart binnen hetzelfde uur blijft ook het nog niet afgeronde bedrag bewaard. De export toont uurkosten afgerond op € 0,001. Een streepje betekent dat voor dat uur geen bedrag beschikbaar is. Een gemeten nulbedrag verschijnt als € 0,00. Als een deel van het dagbedrag geen betrouwbaar uur heeft, vermeldt de grafiek dat afzonderlijk. Onder **Instellingen → Tarieven en kosten** toont de kwartiergrafiek juist de stroomprijs per kWh, vandaag en voor morgen zodra die bekend is.

### Een tarief toepassen op eerder verbruik

Open **Instellingen → Tarieven en kosten → Ontbrekende prijzen en correcties**. Bij **Verbruik zonder prijs** zie je alle afgesloten meetdagen waarvoor je kosten kunt aanvullen. Per periode staat hoeveel kWh of m³ nog geen prijs heeft.

- Bij een bestaand tarief kies je **Bekijk aanvulling** voor een vast tarief, **Bekijk opties** voor normaal/dal of **Tarief zelf invoeren** bij ontbrekende dynamische prijzen.
- Kies anders **Tarief toevoegen**. De datums en de energiedrager zijn al ingevuld. Met **Opslaan en verder** bewaar je alleen het tarief. Je bevestigt de aanvulling apart.

Dagen met nulverbruik mogen binnen een periode vallen. Een ontbrekende meetdag, een jaarwisseling of een tariefwissel begint een nieuwe periode. Dagen met onvoldoende betrouwbare gegevens over het verbruik kun je hier niet aanvullen.

Wil je eerder geboekte kosten aanpassen? Bewerk de afgesloten periode bij **Instellingen → Tarieven en kosten** om de gevolgen te bekijken. Selecteer maximaal 366 afgesloten dagen tot en met gisteren.

Stel dat je 10 kWh hebt verbruikt. Voor 6 kWh is al € 1,44 geboekt. Je kiest een vast tarief van € 0,30 per kWh.

- **Alleen ontbrekende prijzen aanvullen** behoudt de € 1,44 en voegt voor de overige 4 kWh € 1,20 toe. Het totaal wordt € 2,64.
- **Alle prijzen vervangen** rekent de hele 10 kWh opnieuw door. Het totaal wordt € 3,00.

Kies **Berekening bekijken**. Controleer het verbruik met en zonder prijs, het tarief en het nieuwe bedrag. Pas na bevestiging zie je het resultaat in de dagtotalen en de periodegrafieken in **Verbruik**. Bij een geboekt gemiddelde zie je de oorspronkelijke kosten gedeeld door het geprijsde verbruik, voor zover dat bekend is. De uurweergave en de export houden de oorspronkelijke bedragen.

Bij **Normaal/dal** kun je hele dagen zonder prijs aanvullen of eerder geboekte kosten expliciet herberekenen. OpenQuatt gebruikt gemeten uurverbruik als de uurmetingen volledig zijn en aansluiten op het dagverbruik. Voor andere dagen kun je een schatting kiezen op basis van gelijkmatig verbruik over de normaal- en daluren. Een opgeslagen uurberekening blijft gekoppeld aan de uurgegevens. Als die uit het archief verdwijnen, controleer je de periode opnieuw. Bij **Dynamisch** kun je voor een schatting zelf een gemiddelde prijs invullen, inclusief btw, belastingen en inkoopvergoeding. Ken je dat gemiddelde niet, ga dan terug. Bij ontbrekende meetgegevens zie je alleen de beschikbare deelbedragen.

Via **Ontbrekende prijzen en correcties → Bewaarde kostenaanpassingen → Bekijk berekening → Toepassing terugdraaien** verwijder je de bevestigde kostenaanpassing. Verbruik toont daarna de oorspronkelijke boekingen, zo nodig aangevuld met een bekend vast tarief. Je opgeslagen tarieven blijven staan.

## Energie

`Energie` geeft inzicht in vermogen en rendement. Gebruik dit vooral om richting te krijgen, niet als gecertificeerde energiemeter.

Voorbeelden:

- elektrisch vermogen van de warmtepomp;
- thermisch vermogen;
- COP bij verwarmen;
- EER bij koelen, als koeling actief en ondersteund is;
- dag- en totaalwaarden wanneer die entiteiten beschikbaar zijn.

### Elektrisch vermogen

Het elektrische vermogen is een schatting op basis van spanning, stroom en
ventilatorsnelheid. De circulatiepomp telt mee vanaf 4 W geldige pompfeedback
wanneer het pomprelais actief is. V1.x en V2 gebruiken de laatst ontvangen
meetwaarden en vullen ontbrekende waarden met nul in. Tot de buitenunit
is herkend toont het elektrisch vermogen 0 W. De vermogensbegrenzing,
energietellers, overzichtstrend en COP/EER gebruiken voor V2 een geldige
meting.

Ingeschakelde verwarmingen voegen per buitenunit het volgende toe:

| Buitenunit | Bodemplaat-/afvoerverwarming | Carterverwarming |
| --- | ---: | ---: |
| V1 / V1.5 | 150,06 W | 40 W |
| V2, oud en nieuw model | 280 W (2 × 140 W) | 33,62 W |

V2 heeft twee parallel geschakelde heaters achter hetzelfde relais. De
aanduiding `Bottom plate heater` geldt daar voor beide elementen samen.
Zie [Bodemplaatverwarming](../bodemplaatverwarming.md) voor de aansturing.

Oudere OpenQuatt-versies telden bij V2 slechts 140 W voor deze heatergroep.
De correctie verhoogt het geschatte verbruik met 140 W per buitenunit zolang
de heaters actief zijn; bij dezelfde warmteafgifte wordt de COP daardoor lager.
De extra 140 W wordt niet achteraf aan opgeslagen energie toegevoegd.

## Verder

- [Overzicht van de web-app](../web-app.md)
- [Problemen oplossen](../problemen-oplossen.md)

![Geboekte stroomkosten per uur op de Q Duo-testcontroller](images/energiehistorie-uurkosten.png)
