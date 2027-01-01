# Verwarmingsregeling: van warmtevraag tot compressor

Deze pagina beschrijft de actieve regeling van Power House en Water Temperature
Control voor Q Single en Duo. Voor bediening en afstelling zie
[Power House](../power-house.md) en [Water Temperature Control](../water-temperature-control.md).
Voor koelen zie [Koelregeling](koelregeling.md); voor code-uitbreiding zie
[Heating Strategy Development](heating-strategy-development.md).

## Vraag, toestemming en uitvoering

Een strategie berekent wat wenselijk is. Supervisory bepaalt de bedrijfsstand;
request control en de actuator bewaken vervolgens wat uitvoerbaar is. Een
positieve vraag betekent daarom niet dat een compressor onmiddellijk start.

```mermaid
flowchart TD
  I[Gevalideerde geselecteerde bronnen] --> S[Power House of Water Temperature Control]
  S --> D[Strategie-dispatch: gewenste HP-levels]
  D --> R[Thermal request control]
  M[Supervisory: Control Mode en startvoorwaarden] --> R
  R --> A[Thermal actuator: laatste guards en HP-opdrachten]
  M --> A
  A --> H[Warmtepomp]
  H --> T[Verse Modbus-telemetrie en incidentstatus]
  T --> M
  T --> D
```

De blokken draaien op eigen ticks; dit is een afhankelijkheidsdiagram, geen
synchrone functieaanroep. Timers, bronvaliditeit en teruggelezen toestand tellen
mee bij iedere beslissing.

| Begrip | Betekenis |
| --- | --- |
| `oq_strategy_requested_power_w` | Gewenst thermisch vermogen in W na begrenzing bij Power House. |
| `oq_strategy_supply_target_temp` | Gewenste aanvoertemperatuur in °C bij stooklijnregeling. |
| `oq_demand_raw`, `oq_heating_demand_filtered` | Ruwe en gefilterde stooklijnvraag op de schaal `0..20`. |
| `oq_demand_filtered` | Genormaliseerde vraag van de actieve stooklijn- of koelregeling. |
| `oq_ph_request_hp1_level`, `oq_curve_dispatch_hp1_level` | Strategie-uitvoer voor de per-HP levelkeuze; HP2 heeft overeenkomstige velden. |
| `oq_actuator_hp1_req` | Na request guards vrijgegeven actuatorinput; nog geen fysieke bevestiging. |
| `hp1_last_applied_level` | Bookkeeping van toegepaste opdrachten; verse frequentie-/modustelemetrie bewijst daadwerkelijk draaien of stoppen. |

Power House zet deze drie stapvelden op nul. De sensoren `Demand raw` en
`Demand filtered` publiceren dan `NaN`.

De [frequentieruntime](../../openquatt/includes/control/oq_compressor_frequency_runtime.h)
en [ODU-levelmapping](../../openquatt/includes/odu/oq_odu_compressor_levels.h)
verbinden fysieke standen, bevestigde generatietabellen en frequentiegrenzen.
Een V2-standnummer en een stap op de demandschaal zijn niet uitwisselbaar.

## Power House: eerst watts, daarna een HP-combinatie

### Woninglijn en kamerfeedback

De handmatige woninglijn gebruikt `Tc` (`House cold temp`), `T0`
(`Maximum heating outdoor temperature`) en `Pr` (`Rated maximum house power`):

```text
H = Pr / (T0 - Tc)                         [W/K]
P_model = Pr × max(0, (T0 - Tout)/(T0 - Tc))
```

`Pr` is de vermogensreferentie voor de opbouw- en afbouwbegrenzing en voor het
elektrische wattplafond. Onder `Tc` kan de modelvraag boven `Pr` uitkomen.
De structurele `HouseLine` en de regelgrenzen in `PowerHouseEnvelope` hebben
aparte verantwoordelijkheden.

Een geldige externe warmtevraag kan het modeldeel vervangen. Kamerfeedback,
opbouw-/afbouwbegrenzing, waterlimieten en dispatch blijven daarna actief.
Bronselectie en korte cache-overbrugging worden door de runtime afgehandeld;
een externe waarde is geen rechtstreekse compressoropdracht.

De kamerfeedback gebruikt twee grenzen:

```text
warme grens = setpoint + comfort above
koude correctiegrens = min(setpoint + comfort memory - comfort below, warme grens)
onder koude correctiegrens: P_room = reactie × (koude correctiegrens - kamer)
tussen beide grenzen:      P_room = 0
boven warme grens:         P_room = reactie × (warme grens - kamer)
```

`comfort memory` bouwt bij aanhoudende achterstand langzaam op en neemt bij
herstel af. Daardoor kan dezelfde kamertemperatuur afhankelijk van de
voorgeschiedenis een andere vraag geven. Het gebruikerssetpoint verandert niet.
Het maximum komt uit `memory_max_c` (0,08–1,0 °C). De directe warme correctie
begint boven `setpoint + comfort above`.

Voorbeeld zonder comfort memory of verdere begrenzing: modelvraag 2.400 W,
setpoint 21 °C, ondermarge 0,2 K en reactie 3.000 W/K geven bij 20,7 °C een
correctie van 300 W en samen 2.700 W. Bij 21,0 °C is de directe correctie nul;
de modelvraag blijft bestaan. Het setpoint bereiken is geen zelfstandige stop.

### Begrenzen, starten en lage vraag

Na boot kent Power House een eenmalige input-wachtfase van maximaal 120 s.
Geldige inputs maken eerder rekenen mogelijk; de fase is geen verplichte
startvertraging of compressorvrijgave. Een strategy-reset begint deze bootgrace
niet opnieuw.

De som van feedforward en kamerfeedback wordt begrensd door de
installatie-envelope en de ingestelde opbouw-/afbouwtijd. De waterlimitfactor
verlaagt de vraag. Power House past daarna het wattplafond uit `request_limit_w`
toe. De dispatcher kiest een toegestane HP-combinatie op basis van die wattvraag.
De effectieve vraag staat in `oq_strategy_requested_power_w`.

Bij een volle elektrische cap kan de vraag voor dispatch en tekortberekening
boven `Pr` blijven. Een lagere cap geeft een wattplafond. Bij een plafond van 0 W
is de warmtevraag nul.

Bij een bevestigde kamer- of setpointverhogingsvraag kan startondersteuning het
laagste geschikte vermogen vragen terwijl de gewone wattsvraag nog oploopt.
Kamerherstel kan die minimumondersteuning tot het setpoint voortzetten.
Flow-, water-, incident- en minimum-uit-tijdguards blijven gelden.

**Langer doorverwarmen** is een aparte toestandmachine die altijd actief is. Een
reeds bevestigde verwarmingsrun kan bij lage vraag minimumvermogen blijven vragen
tot zijn comfortstopgrens. Een stilstaande warmtepomp wordt niet gestart.
Waterbegrenzing kan de minimumondersteuning intrekken; een latere herstartintentie
blijft afhankelijk van de gemeenschappelijke startvoorwaarden. Na een comfortstop
en na een gewone stopperiode geldt dezelfde herstarttemperatuur.

**Passief leren** observeert meetdata en past actieve model- of regelparameters
niet automatisch aan. De [learning-roadmap](power-house-autotuning-development.md)
is geen beschrijving van een reeds actieve adaptive regelaar.

### Warmte inhalen na ontdooien

Bij Single en Duo schakelt **Power House - Defrost recovery** deze
proefregeling in. De schakelaar staat bij een schone installatie uit en
bewaart je keuze bij een herstart. In CM2 berekent Power House het waterzijdige
vermogen met de flow die de gewone verwarmingsregeling gebruikt. Bij Single
gebruikt het de inlaat en uitlaat van HP1. Bij Duo gebruikt het de inlaat van
HP1 en de uitlaat van HP2, zodat de bijdrage van beide units meetelt.

Vanaf een volledige ontdooicyclus tot 30 seconden na het vrijvallen van de
ontdooimelding en vierwegklep telt het netto verschil met de gewone warmtevraag
mee, ook als de kamer op of boven het setpoint zit. De berekening vereist
verse, gelijktijdige watertemperaturen en voldoende flow volgens de gewone
minimumgrens. Bij onbruikbare metingen vervallen het
saldo en de eventuele extra opdracht bij de volgende regeltick.

Bij bevestigde verwarming onder het setpoint kan de dispatcher al draaiende
units maximaal 1.000 W thermisch extra laten leveren binnen de bestaande
limieten. Is de kamer op of boven het setpoint, dan wacht Power House met
inhalen. Het saldo daalt ook tijdens het wachten met gemeten warmte boven
de gewone vraag. Een volgende ontdooicyclus kan het inhalen tijdelijk
pauzeren. Het saldo is begrensd op 400 Wh en vervalt uiterlijk 30 minuten na
het begin van de eerste cyclus. Het vervalt ook bij ongeldige metingen,
een gewijzigd setpoint, een herstart of als de kamer het setpoint weer
bereikt nadat Power House extra vermogen heeft gevraagd. Het saldo in Wh en de extra berekende dispatch in W zijn als
diagnostische ESPHome-entiteiten beschikbaar. In de webapp vind je de
schakelaar **Warmte inhalen na ontdooien** onder **Instellingen → Verwarmen →
Power House**. Je kunt de schakelaar ook bedienen via Home Assistant en de
lokale ESPHome REST-API.
Voor een aangepaste opname kan een ontwikkelaar de entiteiten met
`POST /openquatt/debug-recording/configure` aan de selectie toevoegen wanneer
de Systeemrecorder stilstaat.

### Single/Duo en het waterzijdige model

De dispatcher vergelijkt toegestane single- en duo-kandidaten. Elektrisch
ingangsvermogen, thermische dekking, beschikbare HP's, runtimebalans en
wisselhysterese bepalen samen de keuze. Een kleine berekende winst veroorzaakt
niet direct een topologiewissel. Single-kandidaten in een Duo dragen het
standbyverbruik van de stilstaande unit: het basisverbruik van de vermogensschatter
plus het vermogen dat haar pomp zelf rapporteert, zonder compressor, ventilator,
bodemplaat- of carterverwarming. Elke unit krijgt die waarde in beide topologieën
op dezelfde manier, zodat een wissel de vergeleken kosten niet verandert. Zonder
pompvermogen, zoals bij een start vanuit stilstand, telt niets mee. Het verbruik
weegt ook in de keuze tussen HP1 en HP2 als single; de soft/peak-controle rekent
zonder. De V1/V1.5-kaart heeft onder
Quatts 35 °C-punt twee aanvoerpunten (25 en 30 °C) die op vlootdata zijn gefit:
de COP-rijen zijn nieuw, de P_th-rijen herhalen 35 °C. Per cel daalt de COP niet
richting lagere aanvoer (25 ≥ 30 ≥ 35 °C). Vanaf 35 °C is de kaart ongewijzigd.

Bij geldige flow en inlaattemperatuur voorspelt het model de waterketen
HP1 → HP2: de uitlaat van HP1 wordt de inlaat voor HP2. Bij ontbrekende
watermetingen bestaat een terugvalpad, waaronder de eigen verse uitlaattemperatuur
van een draaiende ODU. Defrost beïnvloedt de beschikbare capaciteit; extra
compensatie volgt alleen wanneer de combinatie anders tekortschiet. Een tekort
is input voor supervisory, geen directe ketel- of HP-write.

## Water Temperature Control: eerst een aanvoerdoel

1. Filter de geselecteerde buitentemperatuur en interpoleer tussen de zes
   stooklijnpunten. Bij ontbrekende buitenwaarde bestaat een ingestelde fallback.
2. Pas de stooklijnmodifier en de profielgebonden kamertrim toe en begrens het
   lokale doel. Een geldig extern aanvoertarget vervangt dit resultaat; daarop
   komt geen tweede kamertrim.
3. De ESPHome PID vergelijkt doel en geselecteerde systeemaanvoer. `Kp` reageert
   direct, `Ki` verwerkt langdurige afwijking en `Kd` de verandering. Ongeldige
   proceswaarde/doelwaarde leidt tot nulvraag en reset van de integrator.
4. De demandlogica bepaalt warmte-intentie, fase en herstartvrijgave. `HEAT`,
   `COAST` en `OFF` zijn geen Control Modes; `RECOVERY` en `MAINTAIN` beschrijven
   het fijnere regelgedrag. Rond het doel hoeft de vraag niet direct nul te worden.
   Een waterzijdige stop kan een profielgebonden herstartblokkade activeren;
   kamerwarmte heeft een eigen stop-/hervatvoorwaarde.
5. De dispatcher kiest frequentietoegestane levels met het actuele
   vermogensmodel. Bij Duo wordt eerst één HP benut; de tweede volgt pas als
   single-capaciteit en aanvoerafwijking dat onder de hysterese rechtvaardigen.
   Levelwijzigingen en topologiewissels worden begrensd.

Interpolatievoorbeeld: tussen 35 °C aanvoer bij 0 °C buiten en 32,5 °C bij
5 °C buiten ligt het basisdoel bij 2,5 °C op 33,75 °C. Een modifier van +1 K
maakt daar 34,75 °C van vóór kamertrim en limieten. De PID vertaalt het verschil
met de gemeten aanvoer naar vraag; het temperatuurdoel is geen compressorlevel.

## Gemeenschappelijke start-, stop- en ketenbeveiligingen

| Stand | Automatische rol |
| --- | --- |
| CM0 | Stand-by. |
| CM1 | Voor-/nacirculatie; een verstreken timer alleen geeft geen compressorvrijgave. |
| CM2 / CM3 | Verwarmen met HP's, bij CM3 met toegestane ketelondersteuning. |
| CM4 | Handmatig gekozen aanvullende warmtebron of ketelterugval bij een fout. De automatische HP-requests zijn nul. |
| CM5 | Koelen via de afzonderlijke koelstrategie. |
| CM98 / CM100 | Vorstcirculatie / service; eigen voorwaarden en service-eigenaars. |

Bij verwarmen overlapt de 30 s CM1-preflow flowopbouw, vraagbevestiging en
koude-watercontrole. Verse watermetingen en overige startvoorwaarden blijven
nodig nadat de timer verstreken is. Een queued Modbus-read bewijst geen verse
waterwaarde. Verlies van flow/vraag, OTA of service kan de probe annuleren;
een laat antwoord mag geen nieuwe circulatiesessie vrijgeven.

Per HP geldt standaard 240 s minimum-uit-tijd vanaf bevestigde stilstand.
Een normale stop kan worden uitgesteld door minimumlooptijd (productieondergrens
300 s); een harde veiligheidsstop heeft voorrang. De actuator begrenst ook
nieuwe startopdrachten tot zes per 60 minuten per compressor. Die RAM-historie
vervalt bij reboot; minimum-uit-tijd en het gecontroleerde herstartrecord
hebben een afzonderlijk contract, beschreven in [System Overview](system-overview.md#31-boot-and-first-run-timing).

De waterbewaking onderscheidt vermogenslimitfactor, ketelinhibit, trip en
hard trip. Standaard begint de zachte band 3 K onder `Maximum water temperature`;
de tripgrens ligt 5 K erboven. CM3 kent een eigen hard-tripbevestiging. Bij
`NaN` bewaart deze helper bestaande tripstate; ontbrekende proceswaarden moeten
daarnaast door hun consumenten worden afgehandeld. Een ontbrekende meting is
geen bewezen veilige temperatuur.

Op Heatpump Controller Q kan **Doorlopen bij restwarmte na tapwater**
een Power House-run door een korte aanvoerpiek heen helpen. De systeemaanvoer
moet de ingestelde maximumtemperatuur bereiken, ten minste 5 K warmer zijn
dan het ODU-water en er moet voldoende doorstroming zijn.

Voor beide keteltypen moet een nieuwe systeemmeting minstens 15 K boven het
gefilterde aanvoerniveau liggen. De filtertijd is 15 s. Binnen 30 s moet de
aanvoer minstens 5 K vanaf de piek dalen, en daarna opnieuw per 30 s zolang de
vrijgave loopt. De vrijgave eindigt uiterlijk 90 s na de gemeten stijging.
Bij OpenTherm moet bij het begin in de laatste 30 s tapwaterbedrijf zijn
gemeld. Zowel bij het begin als tijdens het doorlopen moet een verse ketelstatus
bevestigen dat tapwaterbedrijf en de vlam uit zijn.

De vrijgave eindigt eerder zodra de systeemaanvoer terug is op of onder
de zachte grens.

De ketelbegrenzing volgt de geselecteerde systeemaanvoer. De lokale PT1000,
DS18B20 en Home Assistant kunnen de meting leveren. Voor lokale bronnen
mag de ontvangst maximaal 7,5 s oud zijn en voor Home Assistant maximaal
15 s. Een externe bron moet ook bij een gelijkblijvende temperatuur verse
waarden aanleveren. Na een bronwissel kan de vrijgave doorgaan met een verse,
geldige meting van de nieuwe bron. Het meetverschil tussen de twee bronnen
telt niet mee als afkoeling. Bij een vastgehouden waarde of ODU-fallback eindigt
de vrijgave.

De warmtepomp regelt tijdelijk terug
op de hoogste verse in- of uitlaattemperatuur van de draaiende units. De
vrijgave eindigt zodra dit water de ingestelde maximumtemperatuur of 55 °C
bereikt, of als de systeemaanvoer 70 °C bereikt. Bij 70 °C vervalt de vrijgave
voor die puls en bepaalt de ingestelde waterbegrenzing of een stop nodig is.
Een te hete of ontbrekende ODU-meting tijdens de puls vergrendelt alleen de
betrokken buitenunit. Die vergrendeling vervalt na verse, afgekoelde metingen van
die unit. Zodra een verse systeemmeting de afkoeling bevestigt, gelden bij
een volgende normale run weer de gewone versheidsregels voor de systeemaanvoer.
De gezonde unit kan dan opnieuw starten, ook als de andere offline blijft. De ketel kan via CM4
overnemen zodra een verse systeemmeting en de normale fallbackvoorwaarden dat
toestaan.

CM3-ketelassistentie en CM4-foutfallback hebben aparte ingangsvoorwaarden.
Een tekort, ontdooicyclus of positieve strategy-status is op zichzelf geen
ketelvrijgave. Zie [de keten van ketelopdracht tot uitgang](system-overview.md#81-transport-neutral-command-target-fulfilling-output).

### Handmatige bronkeuze

De keuze **Alleen aanvullend** vraagt CM4 aan via de bestaande supervisor.
Voor deze keuze is stilstand bevestigd met actuele Modbus-metingen van iedere
buitenunit, ook wanneer een unit niet mag starten. Een ontbrekende
stopbevestiging kan niet via de foutterugvalroute alsnog deze keuze vrijgeven.
De uitgang controleert de keuze, flow, aanvoermeting en bron opnieuw. **Automatisch**
trekt de CM4-opdracht in en geeft de normale opstartvoorwaarden weer vrij.

## Diagnose: volg dezelfde beslisketen

| Waarneming | Controleer eerst |
| --- | --- |
| Geen warmtevraag | Bronvaliditeit, warmtetoestemming, actieve strategie en strategy-output. |
| Positieve vraag, nog geen start | CM1, flow, verse watercontrole, incidentstatus, minimum-uit-tijd en startlimiet. |
| Vraag hoger dan afgifte | Water-/stroomlimiet, toegestane frequenties, HP-beschikbaarheid en voorspelde capaciteit. |
| Setpoint bereikt, HP blijft draaien | Modelvraag, comfort memory, kamerherstel, langer doorverwarmen en minimumlooptijd. |
| Aanvoer boven doel, HP blijft kort draaien | Curvefase, stopbevestiging, minimale looptijd en harde guards afzonderlijk. |

Gebruik de [beslislog](control-replay-firmware.md) voor reden en overgang; een
actuele waarde verklaart niet altijd een eerder genomen stopbesluit.

## Bronnen en regressiegrenzen

- [Power House-vraag](../../openquatt/includes/control/oq_power_house_demand_logic.h),
  [runtime](../../openquatt/includes/control/oq_power_house_runtime.h) en
  [dispatch](../../openquatt/includes/control/oq_power_house_dispatch_logic.h).
- [Stooklijnlogica](../../openquatt/includes/control/oq_heating_curve_logic.h) en
  [runtime](../../openquatt/includes/control/oq_heating_curve_runtime.h).
- [Request runtime](../../openquatt/includes/control/oq_thermal_request_runtime.h),
  [actuator runtime](../../openquatt/includes/control/oq_thermal_actuator_runtime.h) en
  [watergrenzen](../../openquatt/includes/control/oq_thermal_limits_logic.h).
- [Warmte-intentie](../../tests/host/heat_intent_logic_test.cpp),
  [Power House-vraag](../../tests/host/power_house/oq_power_house_demand_logic_test.cpp),
  [run extension](../../tests/host/power_house/oq_power_house_run_extension_logic_test.cpp),
  [curveherstart](../../tests/host/heating_curve_restart_logic_test.cpp) en
  [frequentiedispatch](../../tests/host/heating_frequency_dispatch_test.cpp).

Code en YAML blijven de bron voor exacte grenzen en defaults. Hosttests bewijzen
beslislogica; fysieke timing, warmteafgifte en gecombineerde belasting vereisen
aparte HIL-validatie. Runresultaten horen bij de betreffende PR.
