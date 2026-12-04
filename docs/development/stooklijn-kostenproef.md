# Passief kostenadvies voor de stooklijn

## Advies op de Q-controller

**Instellingen → Tarieven en kosten → Kostenadvies stooklijn** leest de bestaande
stroom- en gasprijzen. Eén diagnostische tekstsensor levert de status, beide
kosten per kWh afgegeven warmte en de geschatte COP. Een vergelijking vervalt na
maximaal 12 seconden of eerder bij het einde van het tariefkwartier. De web-app
verbergt de oude bedragen ook bij een onderbroken verbinding.

De firmware leest het actuele stooklijnbedrijf, het effectieve aanvoerdoel en de
buitentemperatuur. Ze gebruikt de warmteafgifte als benadering van de last tijdens
een stabiel venster. Een meting omvat de aanvoer ná de ketel, de retour vóór HP1
en het debiet. Daardoor kan een venster met ketelwarmte ook bruikbaar zijn. Het
advies vraagt minstens 60 seconden zonder grote verandering in doel, aanvoer,
buitentemperatuur of warmteafgifte. Opstart, ontbrekende meetwaarden,
ontdooien, tapwater bij OpenTherm en wisseling van warmtebron onderbreken dat venster.

Het advies is beschikbaar als **Energiedrager ketel** op **Gas** staat.
Het ODU-model gebruikt de bekende frequenties van de beschikbare buitenunits.
Het vergelijkt bij dezelfde warmtelast en gebruikt Duo als beide Solo-bereiken
aantoonbaar tekortschieten. De schatting houdt rekening met de seriële
waterkring en gebruikt bij Duo een gelijke warmteverdeling. De kostenvergelijking
gebruikt de prijsbanden, een voorlopige marge van ±10% en 8,79 kWh ketelwarmte
per m³. De kaart is alleen-lezen. De Q-installatie heeft een bruikbare
aanvoermeting na de ketel en debietmeting nodig. R1 heeft hier geen advies.

## Offline replay

De offline replay leest synthetische scenario's en één tarieffixture en gebruikt
dezelfde kostenvergelijking als het firmwareadvies. De testscenario's leveren
zelf de haalbare last en modelgrenzen. De uitkomst verschijnt op stdout.

## Proef draaien

Voer dit uit vanaf de projectroot met een C++17-compiler. Op macOS gebruikt de opdracht de headers van de actieve Xcode-toolchain.

```sh
(
  set -eu
  build=$(mktemp -d)
  trap 'rm -rf "$build"' EXIT
  set --
  if [ "$(uname -s)" = Darwin ]; then
    set -- -isystem "$(xcrun --sdk macosx --show-sdk-path)/usr/include/c++/v1"
  fi
  c++ -std=c++17 -Wall -Wextra -Werror "$@" -I . scripts/stooklijn_cost_replay.cpp -o "$build/replay"
  "$build/replay" tests/fixtures/stooklijn_tariff_contract.tsv < tests/fixtures/stooklijn_cost_replay.tsv
)
```

In de fixture liggen buitentemperatuur (+7 °C), haalbare warmtevraag (3,5 kW) en tarieven (€ 0,32 per kWh stroom, € 0,090 per kWh ketelwarmte) vast. De V1-modeluitkomst is ongeveer € 0,068 per kWh warmte bij W35 en € 0,119 bij W55. Met de fictieve onzekerheidsmarge van ±10% blijft de richting in beide gevallen overeind. Bij W35 komt de warmtepomp goedkoper uit, bij W55 de ketel. De rij met een extern doel van 55 °C geeft dezelfde uitkomst als het lokale doel van 55 °C, ook met de ketel als waargenomen bron.

De fabrikant vermeldt bij +7 °C voor de huidige Quatt Hybrid een nominale COP van 4,9 bij W35 en 3,0 bij W55, bij respectievelijk 5,4 en 4,8 kW enkelvoudig verwarmingsvermogen. Die cijfers dienen als modelankers. Voor de richting bij gelijke last gebruikt de replay de OpenQuatt-modellen op 3,5 kW. Validatie bij gelijke last vergt aparte veldmetingen. [Quatt-specificaties, tabellen op p. 6 en 10](https://support.quatt.io/nl/articles/6121833-wat-zijn-de-specificaties-van-een-quatt-warmtepomp)

De prijsverschuivingsproef van Quatt Warmteanalyse behandelt aanvoer als COP-factor en houdt de totale gevraagde warmte gelijk. Daar gaat het om een verschuiving in de tijd. Deze replay vergelijkt warmtebronnen in één bedrijfspunt. [Quatt Warmteanalyse](https://github.com/Appesteijn/stooklijn#price-shift-shadow-measurement)

## Invoer en model

| Invoer | Betekenis |
| --- | --- |
| `case`, `actual_source` | Een uniek label in de fixture en de waargenomen bron (`heat_pump`, `boiler` of `hybrid`). De waargenomen bron bepaalt alleen hoe je resultaten groepeert. |
| `regime`, `evidence` | Alleen `maintain` en een stabiel plateau tijdens herstel (`recovery_steady`) komen in aanmerking. Met `synthetic_ready` verklaart de fixture de invoer actueel en onderling consistent, de afgifte haalbaar bij het gekozen doel en de ketel toereikend. Voor iedere andere bewijsstatus volgt `low_confidence`. |
| `target_source`, `effective_target_c` | De lokaal of extern gekozen aanvoer (`local` of `external`) na bronkeuze en begrenzing. Gebruik voor latere metingen de geldige strategie-uitvoer `oq_strategy_supply_target_temp` en de bijbehorende bronstatus uit dezelfde tick. |
| `outside_c`, `load_w` | Geldige buitentemperatuur in °C en haalbare, gevraagde ruimteverwarming in W voor hetzelfde venster. Een PID-fractie, compressorstand of tijdens ketelbedrijf gemeten warmtepompvermogen geeft die last niet. |
| `odu1`, `odu2` | ODU-familie per positie in de waterkring (`V1`, `V1.5`, `V2-old`, `V2-new`). Gebruik `none` voor een afwezige tweede ODU. |
| `odu1_last_ref_level`, `odu2_last_ref_level`, `flow_lph` | Beschikbare bovengrens per ODU als index 1–10 op de referentie-as van het model. Dit zijn modelpunten, bij V2 dus geen fysieke EEPROM-levels. Voorbeeld: V2-index 7 begrenst de synthetische proef op 72 Hz. Voor een Duo-vergelijking is een representatief debiet in l/h nodig voor de situatie met twee draaiende warmtepompen. Gebruik `-` voor de grens van een afwezige ODU of voor ontbrekend debiet. |
| `tariff_profile`, `evaluated_at_epoch`, `relative_cost_error` | Verwijzing naar één tariefprofiel voor meerdere scenario's, het evaluatietijdstip in UTC-epochseconden en een fictieve relatieve foutmarge voor beide warmtebronnen, strikt tussen 0 en 1. |

### Tariefcontract

De tarieffixture bevat per profiel één stroombron en één gasprijs in €/m³. Voor `fixed` gebruikt de replay het vaste importtarief. Voor `dynamic` levert de fixture de marktprijs in €/kWh vóór btw, een tijdstip in het betreffende kwartier (`price_epoch`) en eventuele contractkosten in €/kWh. De replay gebruikt voor beide bronnen dezelfde `ResolvedPrice` en prijsberekening als [Tarieven en kosten](../web-app/instellingen.md#tarieven-en-kosten). Er zijn geen aparte tariefinstellingen voor de stooklijn.

Een dynamisch tarief geldt vanaf de start van het kwartier tot vlak vóór het einde. Bij een uitgeschakelde bron, een ontbrekende prijs of een verlopen kwartier verschijnt geen advies. Een dynamische schatting krijgt alleen een richting als het prijscontract een begrensde prijsband heeft. De replay verbreedt die band met de modelonzekerheid. De ketelprijs gebruikt voor deze synthetische proef één omrekenfactor van 8,79 kWh nuttige warmte per m³. Ketelrendement en hulpenergie per regime blijven onderdeel van de veldtoets.

### ODU-keuze en onzekerheid

Het model interpoleert elektrisch vermogen tussen aansluitende, beschikbare punten rondom de gevraagde warmte. V1/V1.5 gebruikt de legacy-kaart, met een expliciete grens tegen het afklemmen van invoer buiten de kaart. Bij aanvoer beneden 35 °C en buitenlucht beneden +2 °C bevat die kaart geëxtrapoleerde waarden en stopt de replay. V2 gebruikt zijn eigen kaart en slaat gemaskeerde punten niet over bij het maken van een interpolatie-interval.

Eén ODU krijgt in het model voorrang als die de volledige vraag kan leveren. Als beide dat kunnen, omvat de kostenband beide mogelijke Solo-keuzes. De getoonde puntschatting gebruikt dan ODU1. Duo volgt alleen als de volledige vraag boven het volledig ondersteunde Solo-bereik van beide ODU’s ligt. De proef verdeelt de warmte gelijk en gebruikt in serie voor ODU1 een lager uitlaatdoel dan voor ODU2, afgeleid uit het debiet en de warmtebijdrage van ODU2. De gelijkmatige verdeling en de referentiegrenzen moeten per installatie worden getoetst.

Een richting verschijnt alleen als de kostenbanden strikt uiteenliggen. Bij ontbrekende of onzekere invoer, een ongeschikt regime, geen haalbaar modelpunt of overlappende banden staat `-` bij `lower_cost_source`. Bij overlap blijven de modeluitkomsten zichtbaar voor beoordeling. Gebruik de uitvoer alleen na een succesvolle afsluiting van de opdracht.

## Criteria voor lokale veldvalidatie

Deze criteria zijn voorgesteld voor de vervolgstap. De synthetische proef test de rekenroute en de afwijzingen. Veldvalidatie blijft lokaal en gebruikt geen geforceerde schakeling.

1. Leg per venster dezelfde tijdsbasis vast voor buitentemperatuur, effectief doel en doelbron, totaal afgegeven ruimtewarmte, debiet, elektriciteit, ketelinzet, ODU-families, feitelijk aantal actieve ODU’s en geldige marginale tarieven. Neem bij ketelbedrijf de warmte afgeleverd aan het afgiftesysteem als referentie. Voor gemengd bedrijf moet de bijdrage van elke bron herleidbaar zijn om het rendement te toetsen. Keur ontbrekende, oude of tegenstrijdige bronwaarden af.
2. Splits stabiel onderhouden en stabiel herstel, lokale en externe doelen, ketel-, warmtepomp- en gemengd bedrijf, en Solo en Duo per ODU-familie. Beoordeel opstart, pendelen, ontdooien, tapwater, vermogensbegrenzing en bronovergangen apart. Daar hoort in deze versie steeds geen advies uit te komen.
3. Gebruik voor elke combinatie waarin advies beoogd is minstens twintig onafhankelijke vensters van een kwartier, verspreid over minstens vijf dagen buiten de kalibratieperiode. Toets de tegenfeitelijke keuze bij ketelbedrijf met vergelijkbare warmtepompvensters en omgekeerd. Voor een match gelden voorlopig maximaal 1 K verschil buiten, 2 K verschil in effectief aanvoerdoel en 10% verschil in geleverde warmte. Voor W35 en W55 zijn aparte matches nodig bij overlappende last en buitentemperatuur. Geef per combinatie aan hoeveel vensters en matches bruikbaar zijn.
4. Vergelijk vraag en aanvoer met de gemeten warmte en aanvoer tijdens gekwalificeerde vensters. Voorgestelde grenzen zijn maximaal 10% mediane absolute relatieve fout voor de warmtevraag en het stroomverbruik van de warmtepomp, maximaal 20% op het 90e percentiel, maximaal 2 K afwijking voor de gemiddelde aanvoer en minimaal 90% juiste Solo/Duo-classificatie. Bepaal de kostenbanden uit de fout in het voorspelde verbruik, het ketelrendement, de meetonzekerheid en de tarieven. Leg de banden vast vóór beoordeling op de gereserveerde dagen.
5. Rapporteer per combinatie hoeveel richtingen verschijnen, hoeveel wegvallen en waarom. Tel een richting als bevestigd als de onafhankelijke meetkosten, inclusief onzekerheid door de match, voldoende uiteenliggen. Rapporteer onbesliste matches apart. Voor een uitspraak over bruikbaarheid moet minstens de helft van de gekwalificeerde, gematchte vensters een bevestigde richting opleveren, zonder aangetoonde verkeerde richting in de gereserveerde vensters. Bij onvoldoende bewijs blijft de combinatie zonder advies.

Veldvalidatie van de last bij ketelbedrijf, de werkelijke Solo/Duo-keuze en het
ketelrendement staat open. De firmware gebruikt de vaste gasprijs uit het
basiscontract. Externe prijsbronnen vallen onder het afzonderlijke tariefwerkspoor.
