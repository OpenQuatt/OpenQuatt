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

### Stroomkosten in Energiehistorie

Open **Energie** of **Resultaten** en kies **€** bij **Energiehistorie** om stroomkosten over de gekozen periode te
bekijken. Bij een eigen tarief berekent OpenQuatt bedragen uit het geregistreerde
elektrische verbruik. Over een kwartiergrens verdeelt het een meetinterval naar
verstreken tijd. Als de historie voor de gekozen periode één eenduidig tarief laat zien,
staat de prijs per kWh bij **Stroomkosten**. Bij verschillende tarieven zie je het
verbruiksgewogen gemiddelde. Oudere dagrecords bevatten soms alleen het bedrag.
OpenQuatt kan dan het gemiddelde berekenen bij volledige dekking en kan uit dat
bedrag de oorspronkelijke tariefbron niet afleiden. De dagweergave toont waar
beschikbaar ook de gebruikte tarieven.

Ontbreekt een kwartierprijs of is het verbruik tijdens een onderbreking alleen
achteraf uit een tellerstand te herstellen, dan blijft dat deel ongeprijsd. Bij
onvolledige dekking toont OpenQuatt het bekende bedrag zonder gemiddelde
stroomprijs. De indicatieve dynamische prijzen staan alleen in de
tariefgrafiek. Bedragen die je achteraf met een vast tarief hebt ingevuld,
herken je aan **Geschat met vast tarief**.

Stroomkosten horen bij de lokale energiehistorie in flash. De download en
import nemen de kWh-metingen mee. De geregistreerde stroomtarieven en
stroomkosten vallen buiten dit exportformaat.

### Geschat ketelverbruik en ketelkosten

Open **Instellingen → Tarieven en kosten → Historie → Historische prijzen toepassen**.
Kies een afgesloten periode en vul de oude stroomprijs, gasprijs of beide in,
inclusief btw en heffingen. Bekijk het voorbeeld per energiebron en kies
**Prijzen toepassen**. OpenQuatt vult alleen geschikte dagrecords aan
waarvoor het betreffende bedrag ontbreekt.

Voor gas deelt OpenQuatt opgeslagen ketelwarmte door 8,79 kWh/m³. Bij een
elektrische ketel is alleen het stroomprijsveld beschikbaar. De afzonderlijke
e-cv-schatting gebruikt diezelfde prijs en rekent met 100% omzetting naar
warmte. Zonder bruikbare ketelwarmte slaat OpenQuatt die dag over.

Volg na bevestiging **Bekijk verbruik en kosten** en kies **€** bij
**Energiehistorie**. De kaart **Gaskosten** toont het geschatte bedrag en
volume. De grafiek toont stroom in amber en **Gas (geschat)** in rood.
Bij een dag met gaskosten gebruikt de grafiek het dagtotaal. Tik, wijs of
gebruik Tab om de bedragen per bron af te lezen. Zonder gasschatting staat
er een streepje bij **Gaskosten** en toont **Totale kosten** de beschikbare
stroomkosten. Een opgeslagen gasschatting van nul staat als € 0,00. In de
**kWh**-weergave staat het geschatte gasvolume bij de ketelwarmte.

Per dag bewaart OpenQuatt één keteltype.
Omvat de gekozen periode een ketelwissel, dan kun je **Ketelhistorie bij
ketelwissel** openen voor de afzonderlijke tijdvakken. De e-cv-schatting
staat apart van de gewone stroomkosten. OpenQuatt meet het stroomverbruik
van de warmtepompen in dit archief. Oudere geïmporteerde stroommetingen
kunnen een andere herkomst hebben.

De schatting bewaart per dag de gebruikte ketelwarmte, het tarief en het
keteltype. Een wijziging van het keteltype geldt voor volgende
berekeningen. Op ondersteunde Q-controllers heeft de afzonderlijke
opslagruimte 2.048 plaatsen. De download van daghistorie neemt de
ketelschattingen mee. Een controller met dezelfde opslagondersteuning kan
ze terugzetten. Dagen met een ander opgeslagen keteltype en dagen met beide
keteltypes in het importbestand worden overgeslagen. **Energiehistorie
wissen** wist ook deze schattingen.

Bij een overstap vanaf de eerste #1048-testfirmware blijven de energiegegevens
en opgeslagen stroomkosten leesbaar. Die testversie bewaarde gasbedragen in
dezelfde records. Het nieuwe ketelarchief neemt die eerdere gasbedragen en
gasprijzen niet over. Gebruik **Historische prijzen toepassen** om op basis
van de opgeslagen ketelwarmte opnieuw een gasschatting te maken.

## Verder

- [Overzicht van de web-app](../web-app.md)
- [Problemen oplossen](../problemen-oplossen.md)
