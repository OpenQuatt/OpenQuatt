# Instellingen en meetwaarden

Deze pagina is bedoeld als praktische naslag. Niet om alles tegelijk te tunen, maar om sneller te zien welke instellingen en meetwaarden er echt toe doen.

## Begin met dit onderscheid

OpenQuatt heeft grofweg twee soorten instellingen:

### Runtime-instellingen

Dit zijn de instellingen die je tijdens normaal gebruik kunt aanpassen via Home Assistant of de webinterface.

Hier begin je bijna altijd mee als je iets wilt afstellen.

### Compile-time instellingen

Dit zijn firmware-instellingen die pas veranderen na opnieuw compileren en flashen.

Hier kom je meestal pas aan als:

- je hardware anders is;
- je een ontwikkelaar bent;
- of een runtime-instelling het probleem duidelijk niet kan oplossen.

Voor gewone gebruikers geldt dus meestal: eerst runtime, bijna nooit compile-time.

### Firmware-updates

Na een herstart wacht OpenQuatt met de eerste automatische firmwarecontrole tot
de netwerkverbinding vijf minuten stabiel is en er geen OTA-update actief is.
Daarna controleert de firmware iedere vier uur opnieuw. Dit uitstel is normaal
opstartgedrag en geen teken dat de updatefunctie niet werkt.

`Check Firmware Updates` voert wel direct een controle uit. Een echte
runtimewijziging van het firmwarekanaal of updatedoel controleert eveneens
direct; alleen de tijdens het opstarten herstelde keuze volgt de wachttijd.

Voor flowdiagnose zijn er wel twee compile-time constanten die je soms in discussies of issues terugziet:

- `oq_flow_mismatch_threshold_lph`
- `oq_flow_mismatch_hyst_lph`

Die bepalen wanneer OpenQuatt een flowafwijking serieus genoeg vindt. Voor normale gebruikers zijn dit zelden de eerste knoppen om aan te raken.

## Terugmelding aan een OpenTherm-thermostaat

OpenQuatt presenteert zich aan de thermostaat als een virtuele warmtebron. Het
vlammetje betekent **warmtebron actief**: een warmtepomp verwarmt, een
OpenTherm-ketel meldt een echte vlam (ook bij tapwater), of de R1-keteluitgang is
actief. Alleen watercirculatie, preflow/postflow en koeling geven geen
warmtepompvlammetje. Warmtepompactiviteit vereist een online buitenunit met een
geldige bedrijfsmodus en compressorfrequentie, maximaal
`oq_hp_water_temp_stale_s` oud (standaard 60 seconden).

De OpenTherm-velden voor capaciteit en modulatie beschrijven altijd het
**warmtepompdeel**, zowel met een R1- als een OT-ketelaansluiting:

- Maximale capaciteit: de som van de modelreferenties van de gedetecteerde
  buitenunits bij **A7/W35** (7 °C buiten, 35 °C aanvoer), telkens het hoogste
  beschikbare modelpunt. De OT-overdracht rondt
  deze waarde af op hele kW. Dit is een vaste referentie; actuele begrenzingen
  en weersomstandigheden wijzigen deze capaciteit niet.
- Minimale modulatie: het kleinste modelvermogen van één draaiende buitenunit
  bij A7/W35 als percentage van die gezamenlijke referentiecapaciteit.
- Actuele modulatie: het geschatte verwarmingsvermogen bij de gemeten
  compressorfrequenties, actuele buiten- en systeemaanvoertemperatuur, gedeeld
  door dezelfde referentiecapaciteit en begrensd op 0–100%. Dit gebruikt het
  vermogensmodel, niet een lineair percentage van het compressorlevel.
  Bij ontdooien geldt de bestaande `oq_defrost_power_factor`; het vlammetje
  blijft de actieve verwarmingscyclus aangeven.

In CM3 geeft het percentage uitsluitend het warmtepompdeel weer. In CM4 staat
het bij bevestigde stilstand van de warmtepompen op 0%, terwijl het vlammetje
ketelbedrijf kan tonen. De echte OT-ketelmodulatie en -capaciteit blijven als
`OTB - Relative Modulation` en `OTB - Maximum Boiler Capacity` beschikbaar in
OpenQuatt/Home Assistant.

Ontbrekende detectie, verouderde terugmelding of een onbruikbare
modelvoorspelling levert `DATA_INVALID` op voor de betreffende numerieke
waarde. Een bekende referentiecapaciteit blijft bij communicatieverlies
beschikbaar; de actuele modulatie wordt ongeldig en de warmtepompactiviteitsbits
vallen weg. Ontbrekende druk- en tapwatermetingen blijven ongeldig. De
thermostaat bepaalt zelf welke gegevens en pictogrammen hij toont.

## Welke runtime-instellingen zijn het belangrijkst?

### 1. Basisbediening en begrenzing

Deze groep bepaalt hoeveel ruimte OpenQuatt krijgt:

- `OpenQuatt Enabled`
- `Manual Cooling Enable`
- `Cooling Enable Source`
- `Silent Mode Override`
- `Day max frequency`
- `Silent max frequency`
- `Electrical current limit`
- `Silent start time`
- `Silent end time`
- `Silent schedule 2 start time`
- `Silent schedule 2 end time`
- `Silent schedule 1 days`
- `Silent schedule 2 days`
- `CM Override`

Gebruik deze groep vooral om gedrag te begrenzen of te verklaren, niet om fijn te tunen.

In de web-app heten de stille uren `Zuinige uren`. `Silent start time` en `Silent end time` vormen schema 1, de `Silent schedule 2`-tijden schema 2. `Silent schedule 1 days` en `Silent schedule 2 days` zijn dagmaskers van 0 tot 127 (1 = maandag, 2 = dinsdag, 4 = woensdag … 64 = zondag); een dag die in beide maskers staat, gebruikt beide vensters en is actief zodra een van de twee actief is. De standaard (127 en 0) is elke dag schema 1. Een nacht hoort bij de dag waarop hij begint: een venster van 23:00 tot 09:00 dat op zaterdag staat, loopt dus door tot zondag 09:00, ook als zondag een ander of geen schema heeft.

`Electrical current limit` begrenst als `Maximale gezamenlijke netstroom` het gezamenlijke elektrische ingangsvermogen van de buitenunits. Standaard blijft de bestaande grens actief: 16 A voor Single en voor Duo V1/V1.5, 20 A voor Duo V2. Een hogere waarde is alleen mogelijk tot de absolute OpenQuatt-bovengrens, afgeleid van de gepubliceerde maximale stroom per buitenunit (2 × 10 A voor V1/V1.5, dus 20 A; 2 × 13 A voor V2, dus 26 A), en alleen wanneer beide buitenunits betrouwbaar als die familie zijn gedetecteerd. De officiële Quatt Duo-specificatie (16 A respectievelijk 20 A) blijft de standaard; gebruik daarboven vereist een daarvoor geschikte volledige elektrische installatie. Zonder bevestigde detectie blijft de installatieafhankelijke standaard (16 of 20 A) het plafond. Een hogere waarde toont direct een waarschuwing en vraagt een expliciete bevestiging. `Standaardwaarde herstellen` zet de actuele standaardwaarde opnieuw in. Power House gebruikt de grens voorspellend én via gemeten feedback; stooklijn en koelen alleen via gemeten feedback. Het is een softwarematige regelgrens en geen vervanging voor zekeringen, aardlekbeveiliging of load balancing; korte overschrijdingen door meetvertraging zijn niet volledig uit te sluiten.

### 2. Verwarmingsstrategie

Deze groep bepaalt hoe OpenQuatt verwarmingsvraag opbouwt.

Belangrijke keuze:

- `Heating Control Mode`

Daarna hangt het ervan af welke strategie je gebruikt.

Voor `Power House` zijn vooral belangrijk:

- `House cold temp`
- `Rated maximum house power`
- `Maximum heating outdoor temperature`
- `Power House temperature reaction`
- `Power House comfort below setpoint`
- `Power House comfort above setpoint`
- `Power House demand rise time`
- `Power House demand fall time`

Voor `Water Temperature Control` zijn vooral belangrijk:

- `Curve Tsupply @ -20/-10/0/5/10/15°C`
- `Curve Fallback Tsupply (No Outside Temp)`
- `Heating Curve PID Kp/Ki/Kd`

De stooklijneditor toont de zes opgeslagen punten in één grafiek. De schuiven maken een rechte basislijn; slepen of invoeren verfijnt losse punten in diezelfde grafiek. Met **Stooklijn opslaan** verstuurt de webinterface de uiteindelijke zes punten in één verzoek. De controller valideert ze samen en werkt ze in één hoofdloopstap bij. De zes punten blijven afzonderlijk opgeslagen voor herstart; een stroomuitval tijdens het opslaan kan daardoor een gedeeltelijk bijgewerkte curve achterlaten.

Voor beide strategieën blijft belangrijk:

- `Maximum water temperature`
- **Doorlopen bij restwarmte na tapwater** staat standaard uit. In Power House
  kan een draaiende warmtepomp op Heatpump Controller Q zo kort doorlopen bij
  een aanvoerpiek door ketelrestwarmte. Voor beide keteltypen volgt OpenQuatt
  de geselecteerde aanvoermeting. Bij OpenTherm moet de ketel ook melden dat
  het tapwaterbedrijf voorbij is en de vlam uit is. PT1000, DS18B20, CIC en
  Home Assistant kunnen de aanvoermeting leveren. De warmtepomp kan tijdens
  de vrijgave doorlopen als de systeemaanvoer kort boven de ingestelde maximale
  watertemperatuur komt.
  De beveiliging bewaakt dan het water in de buitenunit en de harde aanvoergrens.
  Schakel dit alleen in als je cv-circuit korte aanvoerpieken veilig verdraagt.
  De controller bewaart de keuze bij een herstart. Een instellingenbackup neemt
  de keuze niet mee naar een andere installatie.

Voor koeling zijn vooral belangrijk:

- `Cooling Enable Source`
- `Cooling schedule start time`
- `Cooling schedule end time`
- `Cooling schedule 2 start time`
- `Cooling schedule 2 end time`
- `Cooling schedule 1 days`
- `Cooling schedule 2 days`
- `Cooling Minimum Supply Temp`
- `Cooling Demand Max`
- `Cooling Restart Mode`
- `Cooling Restart Delta`
- `Cooling Minimum Off Time`
- `Cooling Room Request Required`
- `Cooling Request On Delta`
- `Cooling Request Off Delta`
- `Cooling Safety Margin`

Met `Cooling Restart Mode` kies je tussen herstart op watertemperatuur en herstart na een minimale uit-tijd. In de eerste modus bepaalt `Cooling Restart Delta` hoeveel de aanvoer na een waterzijdige stop moet opwarmen. In de tweede modus bepaalt `Cooling Minimum Off Time` hoe lang een werkelijk gestopte koelcyclus uit blijft; bij Duo blokkeert die tijd beide warmtepompen. Los daarvan bewaakt OpenQuatt altijd de vaste minimale uit-tijd per compressor (4 minuten). Een compressor start dus pas wanneer zowel de gekozen koelherstartvoorwaarde als zijn eigen minimale uit-tijd is vrijgegeven. De normale dauwpunt-, flow- en veiligheidsgrenzen blijven in beide modi actief.

Kies `Schedule` bij `Cooling Enable Source` om de koeltoestemming lokaal tot een weekschema te beperken. Het begin is inbegrepen en het einde niet (`[start,end)`). Een begintijd die later is dan de eindtijd loopt over middernacht; gelijke tijden schakelen het venster uit. De standaard is daarom veilig `00:00-00:00`.

In de web-app heet dit `Weekschema koelen`. Het werkt net als de zuinige uren: `Cooling schedule start time` en `Cooling schedule end time` vormen schema 1, de `Cooling schedule 2`-tijden schema 2. `Cooling schedule 1 days` en `Cooling schedule 2 days` zijn dagmaskers van 0 tot 127 (1 = maandag, 2 = dinsdag, 4 = woensdag … 64 = zondag); een dag die in beide maskers staat, gebruikt beide vensters en is actief zodra een van de twee actief is. De standaard (127 en 0) is elke dag schema 1, dus precies het eerdere dagelijkse venster. Een nacht hoort bij de dag waarop hij begint: een venster van 21:00 tot 02:00 dat alleen op zaterdag staat, loopt door tot zondag 02:00, ook als zondag geen schema heeft. De tijden van schema 2 zijn alleen nodig zodra schema 2 een dag heeft; ontbreken ze dan, dan is de bron ongeldig en blijft koeltoestemming uit.

Het schema is een toestemmingsbron, geen aparte koelstrategie of veiligheidsoverride. `Cooling Room Request Required` staat standaard aan, zodat binnen het venster ook een geldige kamerkoelvraag nodig blijft. Alleen wanneer je die instelling bewust uitzet, wordt het actieve venster zelf de vraag. Dauwpunt-, minimale aanvoer-, flow- en overige beveiligingen blijven altijd gelden.

De controller beoordeelt het schema met zijn lokale, via SNTP gesynchroniseerde klok. Na een offline herstart is de bron ongeldig en blijft koeltoestemming via `Schedule` uit totdat de tijd geldig is; na synchronisatie loopt de lokale klok op de controller door. Bij het sluiten van het venster gebruikt OpenQuatt de normale gecontroleerde overgang. Een nog geldige minimale compressortijd kan de compressor kort voorbij de eindtijd laten lopen, tenzij een harde veiligheidsingreep direct stoppen vereist; daarna kan de pomp nog de normale postflow uitvoeren.

`Manual Cooling Enable` omzeilt de gekozen toestemmingsbron, ook `Schedule`, maar geen enkele koelbeveiliging en ook `OpenQuatt Enabled` niet. De stand wordt met `RESTORE_DEFAULT_OFF` opgeslagen: na een herstart keert een eerder opgeslagen ingeschakelde stand terug; uit is alleen de standaard wanneer nog geen stand is opgeslagen.

### 3. Duo en looptijdgedrag

Deze groep speelt vooral mee als je twee warmtepompen gebruikt of onrustig compressorgedrag ziet.

Belangrijke instellingen:

- `Minimum runtime`
- `Dual HP Enable Hold`
- `Dual HP Disable Hold`

In Home Assistant zijn de entiteiten voor de twee Duo-wachttijden standaard uitgeschakeld.
De vraagdrempels liggen vast in de stooklijnregeling. Zie [Duo bij Water Temperature Control](water-temperature-control.md#duo).

Raak deze groep pas aan nadat de strategie zelf logisch voelt.

### 4. Flow en pomp

Deze groep bepaalt hoe de circulatiepomp wordt aangestuurd.

Het ODU-bit `R2121.b13` (`DC water pump failure`) is uitsluitend technische diagnostiek. Sommige pomp-/ODU-combinaties melden dit bit ook bij normale stilstand; de ODU-generatie identificeert het pomptype niet betrouwbaar. Daarom veroorzaakt dit bit op zichzelf geen storingsmelding, startblokkade, compressorstop, ketelfallback of herstelwachttijd. De bestaande flowbeveiliging en overige beveiligingen blijven gelden.

Belangrijke instellingen:

- `Flow Setpoint`
- `Cooling Flow Setpoint`
- `Flow Control Mode`
- `Manual iPWM`
- `Flow PI Kp`
- `Flow PI Ki`
- `Flow Delta T Target`, `Flow Delta T Minimum Flow`, `Flow Delta T Maximum Flow`, `Flow Delta T Step Interval`, `Flow Delta T Max Step`, `Flow Delta T Deadband` (alleen bij `Flow Control Mode` = `Delta T`)

`Flow Setpoint` geldt voor verwarmen en normaal automatisch bedrijf. `Cooling Flow Setpoint` geldt alleen tijdens koelen, zodat koeling een eigen hydraulisch werkpunt kan hebben zonder de verwarmingsflow te veranderen.

De standaard minimumflow voor compressorbedrijf is 400 L/h; precies 400 L/h voldoet aan de flowgrens. Een bestaand opgeslagen flowsetpoint onder 400 L/h wordt bij een update niet automatisch verhoogd en kan daardoor warmteproductie blokkeren. Controleer beide flowsetpoints en de werkelijk gemeten flow.

**ΔT-regeling.** Met `Flow Control Mode` op `Delta T` beweegt de verwarmingsflow mee met de warmtevraag. OpenQuatt stelt het flowsetpoint rustig bij, standaard eens per 5 minuten (`Flow Delta T Step Interval`, 2–30 minuten) met hooguit 50 L/h per stap (`Flow Delta T Max Step`), en negeert afwijkingen binnen `Flow Delta T Deadband` (standaard 0,3 °C), zodat het temperatuurverschil over elke draaiende warmtepomp naar `Flow Delta T Target` gaat (standaard 3 °C), binnen `Flow Delta T Minimum Flow` en `Flow Delta T Maximum Flow`. Bij een Duo telt het gemiddelde verschil per draaiende warmtepomp. Het geldt alleen tijdens verwarmen met de warmtepomp (CM2); koelen houdt `Cooling Flow Setpoint`. `Flow Setpoint` blijft het start- en terugvaldebiet: daar begint de pomp, en daarheen gaat hij terug bij een flowstoring of ontbrekende temperaturen. Bij ontdooien houdt de regeling de flow die hij had, maar nooit minder dan `Flow Setpoint`: minder water koelt de warmtewisselaar verder af en vertraagt het ontdooien. Dat blijft zo tot 10 minuten na het ontdooien; daarna begint de regeling opnieuw vanaf die flow. Na elke stap telt de eerste minuut niet mee, omdat de temperaturen dan nog naar de nieuwe flow toe bewegen. Haalt de pomp op volle kracht het gevraagde debiet niet, dan vraagt de regeling niet meer dan de pomp levert; loopt de flow alleen achter terwijl de pomp nog ruimte heeft, dan wacht de regeling met verder verhogen. Bij `Manual PWM`, vorstbeveiliging, stilstand of een servicetaak stopt de regeling; daarna begint hij opnieuw met stabiliseren. Tijdens een olieretourcyclus blijft de flow staan waar hij staat en worden de metingen van die cyclus en de 2 minuten erna niet gebruikt. Het maximum ligt nooit onder `Flow Setpoint` en nooit onder het standaarddebiet van de Quatt-versie die bij de installatie is gekozen (`Quatt Hybrid version`: 800 L/h, V2 1000 L/h); het minimum ligt altijd minstens 50 L/h boven de minimumflow voor compressorbedrijf. Instellingen die elkaar tegenspreken worden binnen die grenzen gecorrigeerd. Grijpt de watertemperatuurbeveiliging in, dan gaat de flow eerst naar het maximum; knijpt de beveiliging na vijf minuten op maximumflow nog steeds vermogen af, dan gaat `Flow Delta T Warning` aan. `Flow Delta T Status` laat zien wat de regeling doet en waarom, met het verschil per warmtepomp. De ketelvermogenstest in CM100 vraagt nog steeds `Flow Setpoint`.

Bij een stop naar CM0 of CM98 blijft de pompuitloop in CM1 actief tot de compressor aantoonbaar stilstaat. Bij bevestigd communicatieverlies begrenst OpenQuatt de uitloop voor die buitenunit tot 60 seconden vanaf het vaststellen van het verlies. Een latere verse frequentiemeting die aantoont dat de compressor nog draait, start die termijn opnieuw. De stopbewaking blijft actief. Bij te weinig of ontbrekende flow tijdens de uitloop stuurt OpenQuatt de pomp harder aan.

Bij een normale stop met een gezonde verbinding heeft de compressor 90 seconden om stilstand te melden. Bij het verstrijken van die termijn wacht OpenQuatt nog op de tweede nulmeting als de eerste minder dan 15 seconden oud is. Herstart en ketelvrijgave wachten op bevestigde stilstand.

CM98 gebruikt een vaste pompstand van iPWM 800 voor vorstcirculatie. Na CM98 gebruikt AUTO de laatst bekende goede iPWM voor verwarmen of koelen. Is die waarde ongeldig of gelijk aan de vorststand, dan gebruikt AUTO iPWM 440. Als een verwarmingscyclus doorloopt na een herstart, kan AUTO bij voldoende debiet de teruggemelde pompstand overnemen. AUTO slaat de vorststand over. Bij een Duo moeten beide pompstanden daarvoor overeenkomen.

Gebruik deze groep voorzichtig. Bij verkeerde bronwaarden of hydraulische problemen maak je hier snel meer ruis dan winst.

### 5. Bronselectie

Deze groep is vaak belangrijker dan gebruikers denken.

Belangrijke keuzes:

- `Water Supply Source`
- `Flow Source`
- `Outside Temperature Source`
- `Room Temperature Source`
- `Room Setpoint Source`
- `Heating Enable Source`
- `Cooling Enable Source`
- `Cooling Dew Point Source`
- `External Heat Demand Source`
- `Heating Supply Target Source`
- `Heating Curve Modifier Source`

En indirect alles wat bepaalt waar buiten-, kamer- en waterwaarden vandaan komen.

#### Strategie-afhankelijke aanbevelingen

De betekenis van dezelfde bron verschilt per verwarmingsstrategie:

| Instelling | Power House | Water Temperature Control |
|---|---|---|
| Kamertemperatuur | Vereist / sterk aanbevolen | Aanbevolen (comfortcorrectie) |
| Kamer-setpoint | Vereist / sterk aanbevolen | Aanbevolen |
| Buitentemperatuur | Vereist | Vereist (fallback 40 °C) |
| Aanvoertemperatuur | Nodig voor begrenzing | Vereist als PID-proceswaarde |
| Flow | Vereist | Vereist |
| Warmtetoestemming (`Heating Enable Source`) | Meestal `Niet gebruiken` | Meestal externe thermostaat/zonevraag |
| Externe warmtevraag | Optioneel (`HA`/`API`) | Niet van toepassing |
| Extern aanvoertarget | Niet van toepassing | Optioneel (`OT`/`HA`/`API`/`MQTT`) |
| Stooklijn-offset | Niet van toepassing | Optioneel (`HA`/`API`/`MQTT`, −5…+5 °C aanvoercorrectie) |

Tijdens Quick Start vervangt een strategieswitch de warmtetoestemming automatisch: `Heating Enable Source = Niet gebruiken` bij `Power House` (OpenQuatt bepaalt zelf de vraag), of de eerder gekozen, gekoppelde en actieve thermostaatbron bij `Water Temperature Control` (`OT thermostat` op Q-edition, anders `CIC`/`HA input`). Een uitgeschakelde of niet-geconfigureerde bron wordt niet automatisch als harde gate gekozen. Buiten Quick Start overschrijft de web-app een bestaande keuze niet stil; daar verschijnt alleen een advies met een knop om het over te nemen. Afwijkende combinaties blijven bewust mogelijk (bijv. Power House met zone-gate, stooklijn volledig weersafhankelijk).

Voor `Outside Temperature Source` is `Auto` meestal de verstandigste keuze. OpenQuatt kiest dan zelf een geldige bron (normaliter de buitenunit) en blijft minder gevoelig voor een buitenmeting die tijdelijk niet betrouwbaar is.

Kies je expliciet `MQTT`, houd er dan rekening mee dat de MQTT-buitentemperatuur na een (her)start pas geldig is zodra OpenQuatt een nieuwe live publicatie ontvangt. Tot die tijd kan de regeling naar `CM98` (antivriescirculatie) gaan. De wachttijd hangt af van het publicatie-interval van de zender.

Voor `Heating Enable Source` betekent `Niet gebruiken` / `Disabled`: geen externe warmtetoestemming gebruiken; de actieve verwarmingsstrategie mag zelf warmtevraag opbouwen. Dit staat dus niet voor verwarming uitschakelen. Bij `Power House` is dit meestal gewenst; bij `Water Temperature Control` met kamerthermostaat is meestal de gekoppelde thermostaatbron gewenst (`OT thermostat`, `CIC` of `HA input`). Zie [Power House](power-house.md) en [Water Temperature Control](water-temperature-control.md).

Voor `Cooling Dew Point Source` is `Auto` meestal ook de veiligste keuze. OpenQuatt gebruikt dan de hoogste geldige dauwpuntwaarde van Home Assistant, API-invoer en MQTT. Kies `Home Assistant`, `API input` of `MQTT` alleen als je die bron expliciet wilt vereisen.

Voor `External Heat Demand Source` is `Disabled` de standaard, en voor de meeste installaties ook de juiste keuze. Kies je `HA input` of `API input`, dan neemt een externe voorspelling de vermogensschatting van het huismodel in `Power House` over. De rest van de regeling blijft ongewijzigd, en bij een wegvallende of verouderde bron valt `Power House` terug op het eigen huismodel. Zie [Power House](power-house.md).

Voor `Heating Supply Target Source` is `Heating curve` de standaard, en voor de meeste installaties ook de juiste keuze. Kies je `OT thermostat`, `HA input`, `API input` of `MQTT`, dan neemt een externe regelaar het aanvoerdoel van de stooklijn over, inclusief kamertrim. Limieten, PID en Duo-dispatch blijven van OpenQuatt, en bij een wegvallende of verouderde bron valt de regeling terug op de eigen stooklijn. Zie [Water Temperature Control](water-temperature-control.md#extern-aanvoertarget-optioneel).

Voor alle bestaande live Home Assistant-bronnen (buiten-, water-, kamer- en dauwpunttemperatuur, externe warmtevraag en extern aanvoertarget) bewaakt OpenQuatt één centrale heartbeat: `sensor.openquatt_ha_ingress_heartbeat` uit het `dynamic-sources`-pakket, waarvan de state zelf ongeveer elke minuut verandert. Een constante waarde blijft daardoor bruikbaar zolang die heartbeat binnenkomt; blijft hij te lang uit, dan wordt de waarde ongeldig (per bron 10–30 minuten, zie de betreffende strategiepagina's). Zolang deze firmware na een (her)start nog nooit een heartbeat heeft ontvangen — bijvoorbeeld met een ouder pakket of eigen proxy-entiteiten zonder heartbeat — geldt voor deze bestaande bronnen de oude geldigheidscontrole, zodat een update bestaande HA-ingress nooit plotseling afwijst. De nieuwe `Heating Curve Modifier Source` is hiervan uitgezonderd en vereist altijd een verse heartbeat. Kamer-setpoint, `Heating Enable` en `Cooling Enable` zijn stateful en verlopen nooit op een constante waarde. Voor diagnose zijn er `HA Ingress Age` (seconden sinds de laatste heartbeat) en `HA Ingress Fresh`. Zolang deze boot nog nooit een heartbeat heeft gezien, blijven beide diagnostics `unknown`: dat betekent legacy-modus voor de bestaande bronnen, niet automatisch een verbroken HA-verbinding.

De temperatuurkalibratie neemt ook de actieve aanvoertemperatuurbron mee. OpenQuatt bewaart daarvoor vier afzonderlijke offsets: voor de lokale PT1000, lokale DS18B20, CIC-feed en Home Assistant-invoer. Bij een bronwissel activeert OpenQuatt automatisch de eerder opgeslagen correctie voor die bron. De CIC-correctie blijft geldig na een gewijzigde feed-URL; na een andere Home Assistant-entiteit blijft die correctie uitgeschakeld totdat je de HA-invoer opnieuw kalibreert. Een tijdelijke automatische fallback naar de water-uitmeting van de warmtepomp gebruikt geen aanvoercorrectie en wist geen opgeslagen kalibratie.

De instellingenbackup bevat de vier warmtepompoffsets en iedere geldige brongebonden aanvoercorrectie. Voor Home Assistant bewaart de backup ook een anonieme bronfingerprint, zodat een offset niet aan een andere HA-entiteit wordt gekoppeld; de firmware reconstrueert de checksum zelf. Kalibreer opnieuw wanneer de controller of temperatuursensor fysiek is vervangen of wanneer je een andere Home Assistant-invoer gebruikt.

### 6. Hulprelais R2 (alleen Heatpump Controller Q-edition)

Deze groep bestaat alleen op hardware met een tweede relais (R2) en staat standaard uit.

Belangrijke instellingen:

- `Aux Relay Function`
- `Aux Relay Wait For Supply Temp`
- `Aux Relay Heating Start Temp`
- `Aux Relay Cooling Start Temp`
- `Aux Relay Temp Hysteresis`
- `Aux Relay Run-on`
- `Aux Relay Run-on Time`

Met `Aux Relay Function` volgt R2 de effectieve warmte- of koelvraag van OpenQuatt, bijvoorbeeld om een fancoil, pomp of klep mee te schakelen. Met de schakelaar `Aux Relay Wait For Supply Temp` wacht R2 daarnaast tot het aanvoerwater warm of koud genoeg is; de hysterese voorkomt snel aan/uit schakelen rond de grens. Kies `Externe bediening` om R2 zelf te schakelen via bijvoorbeeld Home Assistant of de REST-API; in de automatische functies worden externe schakelcommando's genegeerd. Zonder vraag, met de functie op `Niet gebruiken`, of zonder geldige aanvoertemperatuur (als de schakelaar aan staat) blijft R2 uit. De actuele toestand en reden zie je onder **Instellingen → Installatie → Hulprelais (R2)**.

Met `Aux Relay Run-on` (nadraaien) blijft R2 na afloop van de vraag nog even aan, bijvoorbeeld zodat een fancoil of luchtverwarmer de restwarmte benut. Bij `Vaste tijd` blijft R2 `Aux Relay Run-on Time` aan (de regeling loopt per 5 seconden). Bij `Tot aanvoertemperatuur` schakelt R2 eerder uit op dezelfde grens waarop `Aux Relay Wait For Supply Temp` R2 uitschakelt: na warmtevraag zodra het aanvoerwater tot `Aux Relay Heating Start Temp` min `Aux Relay Temp Hysteresis` is afgekoeld, na koelvraag zodra het tot `Aux Relay Cooling Start Temp` plus de hysterese is opgewarmd. `Aux Relay Run-on Time` is dan de maximale nadraaitijd. De aanvoertemperatuur wordt bij de warmtepomp gemeten: circuleert er na de vraag geen water meer, dan volgt die meting de fancoil slechts beperkt. Nadraaien start alleen als R2 door de vraag aan stond. Komt dezelfde vraag tijdens het nadraaien terug, dan blijft R2 aan. Het nadraaien stopt direct bij een andere functie, bij `Tot aanvoertemperatuur` ook zonder geldige aanvoertemperatuur, en loopt na een herstart niet door. Met `Niet gebruiken` gaat R2 uit; met `Externe bediening` behoudt R2 zijn huidige stand tot je hem zelf schakelt. Zet je een instellingenbackup terug van vóór deze functie, dan staat nadraaien daarna op `Niet gebruiken`, net als in de firmware waarmee die backup is gemaakt.

## Welke meetwaarden wil je meestal zien?

### Geleidelijk opwarmen na nachtverlaging

Optioneel en standaard uit, alleen voor Power House, voor thermostaten en bronnen met een
geldige kamertemperatuur en setpoint. De thermostaat blijft het einddoel bepalen.
Instellingen en actuele voortgang staan in **Instellingen → Verwarmen** en zijn ook
beschikbaar via Home Assistant/API:

- `Controlled warmup enabled`;
- `Controlled warmup trigger`, `Controlled warmup step`, `Controlled warmup step time`;
- `Controlled warmup active`, `Controlled warmup intermediate target`;
- `Controlled warmup boost`, `Controlled warmup effective target`.

Zie [Geleidelijk opwarmen](web-app/instellingen.md#geleidelijk-opwarmen-na-nachtverlaging)
voor de werking, standaardwaarden en beperkingen. De maximale boost is
vast 0,5 °C en de maximale duur 8 uur; de stooklijn gebruikt deze functie niet.

### Voor comfort en strategie

Begin bijna altijd met:

- `Room Temperature (Selected)`
- `Room Setpoint (Selected)`
- `Outside Temperature (Selected)`
- `Heating Control Mode`

### Voor aanvoer en begrenzing

Controleer daarna:

- `Water Supply Temp (Selected)`
- `Water Supply Temperature Calibration Status`
- `Maximum water temperature`
- `Heating Curve Supply Target` als je stooklijn gebruikt

### Voor flow en systeemgedrag

Kijk bij twijfel ook naar:

- `flow_rate_selected`
- actieve `Control Mode`
- pompstand of flowregeling

### Voor energie en belasting

Alleen als het probleem daar lijkt te zitten:

- opgenomen vermogen;
- power cap;
- gedrag rond stille uren of begrenzing.

### Voor het compressorprofiel

`Compressor Level Profile` toont `V2 F0-F10` zodra een V2 old model is herkend en beide frequentietabellen geldig zijn ingelezen. Dit model heeft fysieke compressorstanden F0 tot en met F10. Een V2 new model kan met geldige uitbreidingstabellen `V2 F0-F20` tonen, of een afzonderlijk verwarmings- of koelprofiel. `Unknown / F0-F10 safe` betekent dat nog geen bevestigd V2-profiel met geldige tabellen beschikbaar is; ook V1 en V1.5 gebruiken dit bestaande label. Het profiel is diagnostiek; de standbegrenzing en frequentiemapping gebruiken de ingelezen tabellen.

### Voor compressorpendelen

OpenQuatt geeft per compressor maximaal zes startopdrachten per voortschrijdend uur vrij. Een zevende start wacht totdat de oudste van die zes starts een uur geleden is, én alle bestaande startvoorwaarden zijn vrijgegeven. De minimale draaitijd (standaard 300 s) en minimale uit-tijd (standaard 240 s) blijven gelden. Verdwijnt de vraag tijdens het wachten, dan volgt geen start. De begrenzer geldt ook bij handmatige HP-bediening; stops blijven mogelijk.

De begrenzer telt vrijgegeven opdrachten van stand 0 naar een actieve stand. Een mislukte start telt conservatief mee; modulatie en herhaalde actieve opdrachten tellen niet opnieuw. De beslislog meldt een geblokkeerde start met de reden `start_stop_rate_high`; handmatige HP-bediening toont de resterende wachttijd. De uurhistorie wordt bij een controllerherstart gewist. De bestaande stilstandbeveiliging blijft gelden, maar er is geen uurgrens over reboots heen of voor autonome herstarts binnen de ODU.

De diagnostische pendelwaarschuwingen zijn in Home Assistant standaard
uitgeschakeld. Schakel `Compressor cycling warning` in om één samengesteld
signaal te krijgen zodra minimaal één actuele pendelwaarschuwing actief is. De
oorzaak blijft na inschakelen van de bijbehorende detailentiteiten afzonderlijk
zichtbaar via:

- `Compressor cycling warning 2h`;
- `Compressor cycling warning 72h`;
- `Alternating compressor starts warning` bij een duo-installatie.

De signalen kunnen gelijktijdig actief zijn en worden weer inactief zodra de
bijbehorende actuele conditie is hersteld. Een eerder gedetecteerde maar alleen
nog gelatchte melding houdt `Compressor cycling warning` niet actief.

De tellers voor gemeten compressorstarts van de afgelopen 2, 6, 24 en 72 uur
gebruiken PSRAM. Als OpenQuatt daarvoor geen geheugen kan reserveren, tonen
deze tellers een onbekende waarde en verschijnt een foutmelding in het log.
De waarschuwingen voor de vensters van 2 en 72 uur kunnen dan geen alarm
afleiden. De waarschuwing voor afwisselende starts bij Duo en de begrenzer
voor startopdrachten blijven actief.

## Wanneer zit je waarschijnlijk in de verkeerde laag?

Gebruik deze vuistregels:

- kamercomfort niet goed -> kijk eerst naar strategie en bronkeuze;
- aanvoer volgt doel niet -> kijk eerst naar stooklijn of PID;
- systeem blijft hangen of schakelt vreemd -> kijk eerst naar `Control Mode`, flow en begrenzingen;
- probleem blijft terugkomen ondanks goede runtime-afstelling -> pas dan aan compile-time denken.

## Wat hoef je meestal niet meteen te veranderen?

Voor de meeste gebruikers zijn dit geen eerste knoppen:

- compile-time constanten;
- details van de afstelling van de flowregeling;
- lage-level optimizer- of guardrailinstellingen;
- meerdere groepen instellingen tegelijk.

Als je te veel tegelijk wijzigt, wordt het juist moeilijker om te begrijpen wat er verandert.

## Veilige manier van aanpassen

1. Controleer eerst of de gebruikte meetwaarden logisch zijn.
2. Verander één groep tegelijk.
3. Beoordeel het effect over tijd en bij verschillend weer.
4. Pas pas daarna een tweede groep aan.
5. Ga alleen naar compile-time als runtime echt niet genoeg blijkt.

## Verder lezen

- Web-app gebruiken: [Web-app gebruiken](web-app.md)
- [Verwarmen en comfort](dagelijks/verwarmen.md)
- [Power House](power-house.md)
- [Water Temperature Control](water-temperature-control.md)
- [Regelgedrag van OpenQuatt](regelgedrag-van-openquatt.md)
- [Problemen oplossen](problemen-oplossen.md)
