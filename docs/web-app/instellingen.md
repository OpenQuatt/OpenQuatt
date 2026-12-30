# Instellingen aanpassen

Open **Instellingen** in de web-app en kies de groep die bij je vraag past. Voor normaal comfortgebruik zijn vooral **Verwarmen** en **Koelen** relevant. Installatiekeuzes en servicetaken gebruik je bij de inrichting, een wijziging of gericht onderzoek.

## Instellingen

| Wat wil je aanpassen? | Groep |
| --- | --- |
| Buitenunits, flowregeling of aanvullende warmtebron | [Installatie](#installatie) |
| Vaste stroom- en gastarieven | [Tarieven en kosten](#tarieven-en-kosten) |
| Verwarmingsstrategie, comfort, stooklijn of huismodel | [Verwarmen](#verwarmen) |
| Koelvenster, koelvraag of dauwpuntbeveiliging | [Koelen](#koelen) |
| Een Quatt Chill koppelen en instellen | [Chill](#chill) |
| Sensoren en externe invoer | [Bronnen / integraties](#bronnen-integraties) |
| Web-login, Home Assistant-beveiliging of de OpenQuatt Cloud | [Toegang & Cloud](#toegang-cloud) |
| Ontluchten, testen, kalibreren of buitenunitinstellingen | [Service](#service) |
| Updates of opslag | [Systeem](#systeem) |
| Een backup maken of terugzetten | [Backup](#backup) |
| Terugzien welke instellingen zijn gewijzigd | [Wijzigingen](#wijzigingen) |
| Kiezen welke gegevens je vrijwillig deelt | [Gegevens delen](#gegevens-delen) |

Verander één instelling tegelijk en controleer het effect. Bij onverklaarbaar gedrag begin je bij [Problemen oplossen](../problemen-oplossen.md).

Een wijziging wordt direct opgeslagen. Daarna toont een melding de oude en de nieuwe waarde, met de knop **Ongedaan maken** om de vorige waarde terug te zetten en **Bekijk in logboek** voor het [wijzigingslogboek](#wijzigingen). Meldingen stapelen tot drie. Houd de muis op de stapel om ze onder elkaar te zien; elke melding sluit je los met het kruisje. Wijzigingen op **Leren** krijgen dezelfde meldingen. Op een touchscreen verschuift een schuifregelaar alleen als je het bolletje versleept; een tik op de baan tijdens het scrollen verandert niets.

### Installatie

Hier staan basiskeuzes zoals Quatt Hybrid-versie, flowregeling, een aanvullende warmtebron, stille uren, watergrenzen en compressorinstellingen.

Bij een Duo staat **Warmtepompen in bedrijf** direct onder **Quatt Hybrid-versie**. Hier kies je welke units OpenQuatt mag aansturen. In **Auto (Duo)** kiest OpenQuatt zelf welke warmtepompen nodig zijn. Met **Alleen HP1** of **Alleen HP2** kan uitsluitend die unit verwarmen of koelen. De andere compressor mag geen nieuwe cyclus starten. OpenQuatt laat een lopende ontdooi- of olieterugvoercyclus afronden zolang de beveiligingen dat toelaten. De status toont of OpenQuatt stilstand kan bevestigen.

De keuze blijft na een herstart actief en wordt lokaal bewaard buiten de instellingenback-up. Als OpenQuatt de opgeslagen keuze niet kan vaststellen, blokkeert het beide warmtepompen en verschijnt een opslagmelding. Een ingestelde ketelterugval kan dan verwarmen zodra de bestaande beveiligingen dat toelaten. De ingestelde flowbron blijft in alle bedrijfsmodi leidend. Is de gekozen flowmeter niet beschikbaar, selecteer dan een beschikbare flowbron; de bedrijfskeuze wisselt deze niet automatisch. Als de primaire aanvoermeting wegvalt, gebruikt OpenQuatt waar mogelijk de wateruitlaat van de gekozen unit. Zet de keuze terug op **Auto (Duo)** zodra beide warmtepompen weer beschikbaar zijn.

Onder **Compressorinstellingen** kies je per warmtepomp één frequentiebereik voor verwarmen en koelen. Bij **Altijd** geldt de uitsluiting doorlopend. **Alleen tijdens stille uren** volgt het ingestelde venster en het handmatig aan- of uitzetten van de stille modus. Bij een ongeldige klok wacht het venster op tijdsynchronisatie. Met **Uit** bewaar je het bereik voor later.

Sleep het bolletje vanaf **Uit** naar de bovengrens. Sleep daarna het bolletje dat bij **Uit** staat naar de ondergrens. De uitsluiting kan pas actief worden als beide grenzen zijn ingesteld. Sleep een grens terug naar **Uit** op de schuifregelaar om het hele bereik te wissen.

De kaart toont welke frequenties OpenQuatt overslaat. Onder **Beschikbare standen** zie je per tijdvak hoeveel compressorstanden overblijven na toepassing van de frequentielimiet en het uitgesloten bereik. Als de uitsluiting de laatste bruikbare stand wegneemt, vraagt de web-app om bevestiging.

Bij **Stille uren** kies je voor **Uit**, **Aan** (altijd actief) of **Schema** (volgt de ingestelde start- en eindtijd). Dezelfde keuze staat op het overzicht bij **Stille modus**. Met **Uit** of buiten het tijdvenster bij **Schema** vervalt de stille limiet van de buitenunit en gebruikt OpenQuatt de daglimiet.

Onder de frequentiesliders zie je voor verwarmen en koelen de hoogste stand binnen de ingestelde Hz-limiet. De schuif voor stille uren toont ook de limiet van de buitenunit als OpenQuatt die kan afleiden uit de firmwareversie en de frequentietabel. De getoonde stand houdt rekening met beide limieten. Bij een Duo verschijnen de buitenunits apart als hun tabellen of limieten verschillen.

Bij **Quatt Hybrid-versie** staat de ingestelde generatie boven de uitgelezen generatie en firmwareversie per buitenunit. Via **Aanpassen** kun je de buitenunits opnieuw laten detecteren.

Bij twee V1-buitenunits toont het technische schema voor beide dezelfde systeemflow. Zie je twee keer 446 L/h, dan is de totale flow 446 L/h. Bij een gemengde Duo toont de V1.5 of V2 de eigen meting, ook als die 0 L/h is. Een streepje betekent dat de meting ontbreekt.

#### Vorstcirculatie

Bij **Flowregeling → Geavanceerde flow-afstelling** stel je **Vorstcirculatie start onder** in (5–15 °C, standaard 5 °C). OpenQuatt start CM98 normaal onder die buitentemperatuur en stopt 1 °C hoger. Na een herstart kan de circulatie ook binnen die 1 °C-band starten. Kies je 15 °C, dan stopt de vorstcirculatie bij 16 °C. De instelling blijft bewaard na een herstart. Ze verandert de beveiliging bij ontbrekende buitentemperatuur en de grens voor opstarten met koud water niet.

#### Elektrische ingangsgrens

Bij `Elektrische ingangsgrens` stel je met `Maximale gezamenlijke netstroom` de gezamenlijke stroomgrens van de buitenunits in. De standaard blijft 16 A voor Single en Duo V1/V1.5 en 20 A voor Duo V2 (de officiële Quatt Duo-specificatie); de kaart toont het indicatieve vermogen bij 230 V als benadering. Hoger instellen kan tot de absolute OpenQuatt-bovengrens (20 respectievelijk 26 A, afgeleid van 2 × de gepubliceerde maximale stroom per buitenunit) en alleen bij betrouwbaar gedetecteerde buitenunits van dezelfde familie. Een waarde boven de standaard waarschuwt direct en vraagt een expliciete bevestiging met oude en nieuwe waarde; alleen een zwaardere installatieautomaat plaatsen is niet voldoende. `Standaardwaarde herstellen` zet de actuele standaardwaarde opnieuw in. Ook een backup met een grens boven de standaard vermeldt dit expliciet bij het herstellen. Power House houdt er vooraf en via gemeten vermogen rekening mee; stooklijn en koelen alleen via gemeten vermogen. Deze instelling is een softwarematige regelgrens, geen elektrische beveiliging; korte stroompieken boven de ingestelde waarde zijn niet volledig uit te sluiten.

#### Aanvullende warmtebron

Bij een aangesloten bron kun je onder **Warmtebron voor verwarming** kiezen tussen **Automatisch**, **Alleen aanvullend** en **Laagste kosten**. Automatisch laat de normale regeling beslissen. Alleen aanvullend gebruikt bij warmtevraag de ketel of e-cv, onafhankelijk van het tarief. OpenQuatt wacht op bevestigde stilstand van alle buitenunits; lopende ontdooiing en beveiligingen behouden voorrang. Voor R1 is een actuele aanvoermeting na de aanvullende bron nodig; OpenTherm moet de ketel kunnen bereiken. Power House gebruikt de warmtevraag, flow en een actuele temperatuur vóór de aanvullende bron om het waterdoel te bepalen; de ingestelde temperatuurlimiet is geen streefwaarde.

**Laagste kosten** kiest in Power House en Stooklijn tussen de warmtepompen en een aangesloten gasbron. De vergelijking gebruikt de actuele all-in tarieven uit **Tarieven en kosten** en de geschatte kosten per kWh nuttige warmte. Een klein prijsverschil houdt de gekozen bron vast. Tijdens dezelfde warmtevraag schakelt OpenQuatt pas om als de andere bron minstens 30 minuten voordeliger blijft buiten die marge. Tijdens ontdooien telt een geldige prijsvergelijking door. De ketel mag pas overnemen als alle buitenunits aantoonbaar stilstaan.

Als OpenTherm tapwater levert terwijl gas al gekozen is, pauzeert de ketel de ruimteverwarming. Een korte meetonderbreking tijdens gasbedrijf houdt de bronkeuze maximaal één minuut vast en blokkeert de keteluitgang tot de meting terug is. Bij een ongeldig tarief, een onbruikbare warmtepompschatting of een ketelstoring vervalt de economische aanvraag direct. De stand kiest alleen automatisch tussen gas en de warmtepompen. Warmtevraag, minimale looptijden en beveiligingen houden voorrang. Eerder geboekte kosten blijven staan.

De keuze blijft opgeslagen na herstart, maar zonder verse metingen wordt er niet overgenomen. Bij **Alleen aanvullend** start de warmtepomp niet alsnog voor verwarming als de aanvullende bron niet beschikbaar is. Kies **Automatisch** om de warmtepomp weer vrij te geven. Koelen en vorstbeveiliging veranderen niet.

Bij `Aanvullende warmtebron` leg je eerst vast of OpenQuatt een warmtebron fysiek kan aansturen. Daarna kies je afzonderlijk voor `Hybride verwarmen bij vermogenstekort` en `Overnemen wanneer de warmtepomp niet beschikbaar is`. Overname staat standaard uit. OpenQuatt schakelt pas over nadat de warmtepompen veilig zijn gestopt en flow, aanvoertemperatuur en aansturing geldig zijn. Een korte communicatiedip telt niet als uitval.

Tijdens Quick Start kan een gedetecteerde OpenTherm-ketel automatisch als **OpenTherm (OTB)** worden ingesteld. Na afronden blijft een onverwachte OpenTherm-ketel geblokkeerd totdat je de aansluiting corrigeert. Controleer daarom de getoonde aansluiting voordat je afrondt.

Bij gewone OpenTherm-bijstook in Power House (CM3) geeft OpenQuatt pas een nieuwe ontstekingsopdracht als er genoeg ruimte is onder de maximale watertemperatuur. Dat geldt ook bij een hoge warmtevraag. Een ketel die al brandt, kan binnen de gewone begrenzingen doordraaien. Na een mislukte ontsteking blijft de wachttijd gelden als de verbinding kort wegvalt of de regeling tijdelijk pauzeert.

#### Meeverwarmen tijdens ontdooien

Tijdens een ontdooicyclus levert de buitenunit tijdelijk geen warmte en zakt de aanvoertemperatuur. Met `Meeverwarmen tijdens ontdooien` start OpenQuatt de aanvullende warmtebron zodra een buitenunit ontdooien meldt. Die melding komt meestal enkele minuten voordat de buitenunit werkelijk warmte gaat onttrekken, zodat de warmtebron al brandt als de dip begint.

De optie belooft dat de warmtebron op tijd brandt, niet dat de aanvoertemperatuur gelijk blijft. Hoeveel de dip kleiner wordt, hangt af van het vermogen van de warmtebron. Een kleine elektrische cv-ketel van enkele kilowatts tilt de aanvoer een paar graden op en vangt de dip maar deels op; een grotere ketel kan meer.

OpenQuatt vraagt eerst de aanvoertemperatuur van vlak vóór het ontdooien plus 3 °C. Elke ketel bepaalt zelf onder welke watertemperatuur hij start, en dat verschilt per type. Meldt de warmtebron via OpenTherm dat hij na 45 seconden nog niet brandt, dan verhoogt OpenQuatt het doel elke 30 seconden met 2 °C tot hij start. Daarna blijft het doel staan. Valt de vlam later weg terwijl het ketelwater nog onder het doel ligt, dan volgt hooguit één extra stap. Je hoeft hiervoor niets in te stellen. Het doel gaat in totaal hooguit 8 °C omhoog en blijft altijd minstens 3 °C onder de ingestelde maximale watertemperatuur; start de warmtebron daarbinnen niet, dan blijft het doel op die grens staan tot de hulp voor die ontdooiing eindigt en staat dat in de firmwarelog. Mag de warmtebron later in dezelfde ontdooiing alsnog starten, dan verwarmt hij tot dat doel. Door de grens onder de maximale watertemperatuur grijpt de watertemperatuurbeveiliging niet in en wordt de warmtepomp niet teruggeregeld.

Dit zoeken werkt alleen met een warmtebron op OpenTherm. Een warmtebron op het relais meldt niet of hij brandt; daar schakelt OpenQuatt het relais op de aanvoertemperatuur en blijft het doel de waarde van vóór het ontdooien plus 3 °C. Tapwater gaat voor: zolang de ketel tapwater maakt, telt zijn vlam niet mee en wordt het doel niet verhoogd. Een ketel die door de bestaande startbeveiliging nog niet mag starten, bijvoorbeeld omdat hij na tapwater te heet is, krijgt geen hoger doel. Na het ontdooien loopt de hulp nog 2 minuten door. Zo krijgt ook een tweede buitenunit die kort daarna ontdooit hulp. Daarna beslist de normale hybride regeling weer zelf, volgens haar eigen voorwaarden. Per ontdooimelding is er één hulpsessie van maximaal 15 minuten. Om pendelen te voorkomen start de hulp pas als de melding 10 seconden aanhoudt, duurt een gestarte sessie minimaal 1 minuut en begint een volgende sessie op zijn vroegst 2 minuten na de vorige.

Terwijl de warmtebron zelf verwarmt, en tot 5 minuten daarna, bevat de aanvoer warmte van die bron. Die temperatuur telt dan niet als waarde van vlak vóór het ontdooien. Een ontdooiing in die periode krijgt geen hulp.

De hulp vereist een echte aanvoersensor na de warmtebron. Valt de aanvoermeting terug op de uitgaande temperatuur van de warmtepomp, dan blijft de hulp uit: die waarde zakt tijdens het ontdooien en ziet de warmte van de warmtebron niet.

De optie staat standaard uit en werkt los van `Hybride verwarmen bij vermogenstekort`: je kunt alleen tijdens het ontdooien laten meeverwarmen terwijl hybride verwarmen uit blijft. Ze wijzigt geen andere instellingen en kost extra gas of stroom, ook in de minuten vóór het ontdooien waarin de warmtebron al brandt. Zonder de optie verandert een ontdooicyclus niets aan de aansturing van de warmtebron. De buitenunit blijft zelf eigenaar van de ontdooicyclus.

Houd er rekening mee dat warmte van de aanvullende warmtebron de dagmeting van [Leren](leren.md) onderbreekt, tenzij er een aanvoersensor na de warmtebron is waargenomen. Op dagen met veel ontdooicycli kan deze optie daardoor minder bruikbare leerdagen opleveren.

#### Opstarten met koud water

Bij een nieuwe warmtevraag controleert OpenQuatt na het starten van de circulatie de uitgaande watertemperatuur van iedere aangesloten warmtepomp. Onder `5 °C` blijven de compressoren uit; met `Overnemen wanneer de warmtepomp niet beschikbaar is` kan de aanvullende warmtebron het circuit eerst opwarmen. Vanaf `5 °C` mogen de warmtepompen starten. Met `Hybride verwarmen bij vermogenstekort` helpt de aanvullende warmtebron tot alle uitgaande temperaturen minimaal `12 °C` zijn. Zonder aangesloten of toegestane aanvullende warmtebron start de warmtepomp vanaf `5 °C` zelfstandig. De oude algemene startgrens van `18 °C` wordt niet gebruikt.

Gebruik dit deel vooral tijdens de eerste inrichting of als je installatie later verandert.

#### Hulprelais (R2)

Alleen op de Heatpump Controller Q-edition. Bij `Hulprelais (R2)` kies je wat R2 volgt: warmtevraag, koelvraag, beide of externe bediening. Optioneel wacht R2 op een geschikte aanvoertemperatuur. Met `Nadraaien` blijft R2 na afloop van de vraag nog even aan: een vaste tijd, of tot het aanvoerwater de uitschakelgrens van de startdrempel en hysterese passeert, uiterlijk na de maximale nadraaitijd. Zie [Hulprelais R2](../instellingen-en-meetwaarden.md#6-hulprelais-r2-alleen-heatpump-controller-q-edition) voor de details.

### Tarieven en kosten

Kies voor stroom (€/kWh) en gas (€/m³) afzonderlijk welke tariefbron de controller gebruikt. De actuele prijzen tellen mee voor nieuwe kosten en, als je **Laagste kosten** hebt gekozen, voor de keuze van de warmtebron.

Met **Tarief toevoegen** leg je een periode vast voor stroom, gas of beide. De einddatum telt mee. Laat je **Tot en met** leeg, dan loopt de periode door tot de volgende periode voor diezelfde energiedrager. Begint het volgende stroomcontract op 1 januari 2027, dan eindigt de vorige stroomperiode op 31 december 2026. Gas loopt onafhankelijk door.

Staat er bij stroom of gas **Zonder periode**? Kies op die kaart **Periode toevoegen**. Als de huidige tariefgegevens beschikbaar zijn, zijn ze alvast ingevuld. Kies de ingangsdatum en sla op. Tot de ingangsdatum blijft de bestaande instelling gelden.

**Gepland** betekent dat de begindatum nog moet komen. Een geplande periode voor stroom of gas gaat om 00.00 uur lokale tijd in zodra de controller de tijd betrouwbaar kan vaststellen. Dat geldt ook voor dynamische tarieven en normaal/dal voor stroom. De nieuwe prijzen gelden voor de kostenboeking en voor **Laagste kosten**. De bestaande wachttijd en schakelvoorwaarden voor de warmtebron blijven gelden. Per energiedrager blijft de huidige instelling in gebruik tot de eerste tariefperiode ingaat. Verplaats je een tarief dat in gebruik is naar een latere ingangsdatum, dan plant Opslaan een opvolger. De lopende periode houdt haar prijs en eventuele eigen einddatum. Een eerdere geplande wissel blijft staan. Om een eerder opgeslagen periode met het label **Start niet automatisch** alsnog in te plannen, open je die periode en kies je **Opslaan**.

Met een tarief voor een afgesloten periode kun je [ontbrekende kosten aanvullen of eerder geboekte kosten herberekenen](energie.md#een-tarief-toepassen-op-eerder-verbruik).

### Verwarmen

Hier kies en verfijn je de verwarmingsstrategie:

- `Power House`;
- `Stooklijnregeling`.

`Power House` probeert de warmtevraag van je woning te schatten. `Stooklijnregeling` stuurt op een aanvoerdoel op basis van de buitentemperatuur. Begin bij [Verwarmen en comfort](../dagelijks/verwarmen.md) als je nog niet zeker weet welke strategie bij je past.

#### Geleidelijk opwarmen na nachtverlaging

Met **Geleidelijk opwarmen** kan OpenQuatt na een thermostaatverhoging of bij
normale warmtevraag in kleine stappen naar de gewenste kamertemperatuur werken. De gekozen thermostaat
of setpointbron bepaalt het einddoel; dit is niet specifiek voor Tado. Er komt geen
extra internettoegang bij. De schakelaar staat standaard uit en is ook bedienbaar
via Home Assistant en de API.

Open **Instellingen → Verwarmen → Geleidelijk opwarmen** en zet de functie aan.
Bij een startgrens van 0,5–5,0 °C zet je de functie aan vóór je de thermostaat
hoger zet. Na een nieuwe verhoging start de functie als het gewenste doel meer
dan de startgrens boven de gemeten kamertemperatuur ligt. De grootte van de
thermostaatverhoging zelf is niet de startgrens. Alleen inschakelen, herstarten
of opnieuw verbinden start geen sessie voor een eerdere verhoging. Bij 0,0 °C
begint de functie geleidelijk bij normale warmtevraag, ook bij een herstart na
Langer doorverwarmen. De normale starttoestemming blijft vereist; niet iedere
positieve vermogensvraag is een gekwalificeerde start- of herstelvraag.
Bij uitsluitend ketelbedrijf is de nieuwe automatische regeling met startgrens
0,0 °C niet actief; de bestaande positieve startgrenzen blijven beschikbaar.

| Instelling | Standaard | Betekenis |
|---|---|---|
| Startgrens | 1,5 °C | Kamer 18,0 °C, nieuw doel 20,5 °C: verschil 2,5 °C, dus een start. Kamer 19,0 °C: precies 1,5 °C verschil, dus geen start. Kies 0,0 °C voor geleidelijk verwarmen bij normale warmtevraag, inclusief herstarts na Langer doorverwarmen. Waarden 0,1–0,4 °C zijn niet toegestaan. |
| Temperatuurstap | 0,1 °C | Kamer 18,0 °C: vast tussendoel 18,1 °C. Na bereiken volgt direct een nieuwe stap en wordt de boost nul. |
| Tijd per stap | 45 min | Tussendoel nog niet bereikt? Boost stijgt met de temperatuurstap, zolang het einddoel ruimte biedt; het tussendoel blijft staan. |
| Maximale opwarmduur | 8 uur | Kies 1–24 hele uren. Een wijziging tijdens een sessie geldt meteen; de tijd blijft tellen vanaf de start. |

Het **regeldoel** is tussendoel plus boost, begrensd op de thermostaattemperatuur.
Bij 18,1 °C tussendoel en 0,1 °C boost wordt dit 18,2 °C. Je hoeft alleen 18,1 °C
te bereiken om de stap af te ronden: bij bereiken wordt de boost nul en het
volgende tussendoel de dan gemeten kamertemperatuur plus de ingestelde stap.
Bij afkoelen blijft het tussendoel staan. De boost is maximaal 0,5 °C en nooit
groter dan het verschil tussen het tussendoel en de gewenste temperatuur.
Bij een begrensde boost wacht OpenQuatt na een verhoging die weer ruimte geeft
een volledige staptijd voordat de boost verder groeit. Zo kan er geen verborgen
boost vrijkomen; een al passende boost blijft behouden. Bij 0,0 °C bouwt een
lopende sessie geen boost op als de verwarmingsvrijgave ontbreekt. Zolang de
sessie actief blijft, telt de totale sessieduur door en begint na vrijgave een
volledige staptijd. Een sessie na Langer doorverwarmen kan eindigen als de
herstartcontext wegvalt. Na de ingestelde limiet
van 1–24 uur neemt de normale regeling over. Bij 0,0 °C kan een nieuwe sessie
starten bij opnieuw gekwalificeerde normale warmtevraag. Na een tijdslimiet
kan een gewijzigd thermostaatdoel (meer dan 0,01 °C ten opzichte van het doel
bij de tijdslimiet, ook via kleine opeenvolgende wijzigingen) herkwalificatie
mogelijk maken. Bij een
ongewijzigd doel en een sessie na Langer doorverwarmen is alleen een wisseling
van de herstartcontext niet genoeg: de warmtevraag moet wegvallen en de kamer
moet buiten de koude startgrens zijn. Een verwarmingsverbod alleen telt niet
als weggevallen warmtevraag. Bij 0,5–5,0 °C is daarvoor een
nieuwe setpointverhoging met voldoende kamerverschil nodig. Een ongewijzigd
thermostaatdoel na een onderbreking geldt niet als een nieuwe verhoging.
Bij 0,0 °C blijft de normale vermogensopbouw voor startkwalificatie ook tijdens
een tijdelijke onderbreking leidend. Alleen bevestigde compressorwerking voor
huisverwarming telt als fysieke start; uitsluitend extern ondersteuningsbedrijf
niet.

**Boost vraagt extra vermogen boven op de normale vraag inclusief het minimumvermogen.**
Voorbeeld: zonder boost zou de regeling 1.071 W vragen, maar de warmtepomp kan
minimaal 2.528 W leveren op 30 Hz. Een boost van 0,3 °C geeft in dit voorbeeld
840 W extra vraag. De warmtepomp krijgt dan 2.528 + 840 = **3.368 W** gevraagd;
in het rekenvoorbeeld past daar 39 Hz bij. Dit zijn voorbeeldwaarden, geen
metingen van jouw installatie. De comfortband, reactiesterkte en begrenzingen
bepalen hoeveel extra vermogen mogelijk is. Een kleine boost kan nog binnen
dezelfde compressorstand passen. Bij bereiken van de stap vervalt de boost en
bouwt de vermogensvraag volgens de normale regeling af. Vergelijk voor diagnose
boost, warmtevraag in W, aangevraagde stand en gemeten frequentie.

Voor een testmelding volstaat normaal één **Systeemrecorder-opname** van vóór
een boostverhoging tot na het bereiken van de volgende stap. De opname bevat
ook de opwarminstellingen (inclusief maximale duur), tussendoel, boost, status, looptijd en extra
vermogensvraag. Losse HA-grafieken of overgeschreven instellingen zijn dan
meestal niet nodig. Vermeld wel het tijdstip als iets anders loopt dan verwacht.


De functie stopt normaal zodra de gemeten kamertemperatuur het echte thermostaatdoel
bereikt, ook als de kamer eerder al binnen de comfortband ligt. Bij 0,0 °C kan
een sessie na een herstart door Langer doorverwarmen op of boven het thermostaatdoel
actief blijven zonder boost, zolang de bestaande herstartcontext geldig is.
Onder het einddoel volgt een nieuw tussendoel. Tijdens het
opwarmen zie je de status, **Kamertemperatuur** en **Gewenste temperatuur**.
Onder **Opwarmdetails** staan **Volgende stap**, een eventuele **Boost actief**,
de berekende regeltemperatuur (**OpenQuatt regelt op**) en de looptijd met uitleg.
De boost verschijnt alleen bij een positieve waarde.
Zonder actieve sessie toont het blok dat het klaarstaat voor een nieuwe
thermostaatverhoging, of bij startgrens 0,0 °C dat het wacht op normale warmtevraag;
de volgende stap en boost zijn dan verborgen. Bij uitschakelen
blijven alleen de schakelaar en de korte uitleg over normaal regelen over.
De meetwaarden blijven ook diagnostische Home Assistant-entiteiten: **Controlled warmup
intermediate target**, **Controlled warmup boost** en **Controlled warmup effective
target**. Buiten een sessie is het tussendoel onbekend en de boost nul; het
regeldoel volgt de thermostaat. Temperaturen verschijnen met twee decimalen;
de weergave maakt de sensor zelf niet nauwkeuriger.

Bij **Live regeling** op het overzicht en in het opwarmblok zie je de sessieduur
uitgeschreven, bijvoorbeeld **Geleidelijk opwarmen is 1 uur en 35 minuten bezig.
Na de ingestelde maximale duur (standaard 8 uur) neemt de normale regeling over.** Dit is de totale
duur sinds de start, inclusief wachttijd; geen voorspelling wanneer het klaar is.
Bij bereikt comfort staat er bijvoorbeeld **afgerond na 2 uur en 10 minuten**. Bij uitschakelen
of annuleren staat er **afgebroken**; na de ingestelde limiet staat er **tijdslimiet bereikt**
en neemt de normale regeling over. De controller levert de duur, dus verversen
of een andere browser begint de teller niet opnieuw. Het laatste resultaat blijft
staan tot een nieuwe sessie of controllerherstart. Bij oude firmware of ontbrekende
statusinformatie toont de app geen geschatte duur. Een latere wijziging van de
maximale duur verandert een eerdere tijdslimietmelding niet.

Een verlaging van de gewenste temperatuur, uitschakelen, ongeldige bronwaarden of
een wijziging van bronnen, stapinstellingen of regelmodus beëindigt het opwarmen.
Een wijziging van de maximale duur beëindigt de sessie niet, tenzij de nieuwe
limiet al is bereikt. Maak vóór terugkeer naar oudere firmware een instellingenback-up.
Firmware zonder nulgrens of instelbare duur kan het opwarmblok terugzetten,
inclusief de inschakelstatus; controleer de instellingen na terugkeer.
Een verdere verhoging tijdens opwarmen past het einddoel aan. Na beëindigen is een
nieuwe normale warmtevraag nodig; bij startgrens 0,5–5,0 °C geldt daarnaast
de gebruikelijke setpointverhoging met voldoende kamerverschil. De normale bron-
en veiligheidsvoorwaarden blijven gelden.
Een oude waarde die nog zichtbaar is, houdt de opwarmsessie niet actief.

De eerste versie werkt alleen met Power House op basis van het huismodel.
Stooklijn, externe vermogensvragen, koelen en handbediening vallen erbuiten.
Een lager tussendoel vermindert de ruimtegebonden warmtevraag van Power House.
Warmtetoestemming, wachttijden, waterlimieten en beveiligingen blijven leidend.
Een tussendoel is geen stopgrens: tijdens opwarmen blijft de minimale warmtevraag
behouden tot de kamer het echte thermostaatdoel bereikt. Bij 0,0 °C kan een
toegestane herstart na Langer doorverwarmen rond het laagst haalbare vermogen
plaatsvinden, binnen de bestaande dispatchkeuzes en begrenzingen.
Bijvoorbeeld: kamer 20,06 °C, stap 0,1 °C en einddoel 22 °C geven eerst een tussendoel
van 20,16 °C. De regeling laat de minimale warmtevraag niet al bij 20,11 °C los.
Bij bereiken van het tussendoel schuift dat verder zonder daarvoor een stop en
herstart te vragen. De comfortband verandert deze eindgrens niet: zonder de
herstartcontext van Langer doorverwarmen eindigt de sessie bij 22,0 °C.
Ook als de comfortband groter is dan de stap, kan de warmtepomp na de normale
startbevestiging opwarmen. Een al draaiende warmtepomp hoeft daarvoor niet eerst
te stoppen. Het minimaal beschikbare warmtepompvermogen blijft de ondergrens;
een kleine temperatuurstap kan geen willekeurig laag vermogen afdwingen.
De functie kan al starten wanneer de thermostaat zijn doel verhoogt maar nog geen
warmtetoestemming geeft. De stap- en totaaltijd lopen ook gedurende die wachttijd.
De functie garandeert daarom geen lager verbruik of hogere COP; vergelijk comfort,
opwarmduur en energiegebruik in je eigen installatie.

#### Warmte inhalen na ontdooien

Met **Instellingen → Verwarmen → Power House → Warmte inhalen na ontdooien**
houdt Power House bij hoeveel warmte er tijdens het ontdooien ontbreekt,
ook als de kamer al op temperatuur is. Na het ontdooien kunnen al draaiende
warmtepompen tijdelijk extra warmte leveren zodra de kamer onder de gewenste
temperatuur zakt. De schakelaar staat standaard uit en bewaart je keuze bij
een herstart.

#### Power House comfortregeling

Bij **Instellingen → Verwarmen → Power House — comfort** staan twee onderdelen: **Op temperatuur houden** en **Langer doorverwarmen**. De gewone regeling bepaalt hoeveel warmte je woning nodig heeft; langer doorverwarmen staat standaard aan voor een lopende verwarmingsperiode. De bediening is hetzelfde voor radiatoren, LT-radiatoren en vloerverwarming.

##### Op temperatuur houden

De **gewenste temperatuur** is de kamertemperatuur die je hebt ingesteld, bijvoorbeeld op je thermostaat of in Home Assistant.

Met **Afkoeling onder gewenste temperatuur** kies je hoeveel graden de kamer onder je gewenste temperatuur mag zakken voordat Power House extra warmte vraagt. Voorbeeld: je wilt **21,0 °C** en stelt hier **0,2 °C afkoeling** in. Power House vraagt dan extra warmte als de kamer onder **20,8 °C** komt. Stel je **0,4 °C afkoeling** in, dan gebeurt dat onder **20,6 °C**.

Met **Afremmen boven gewenste temperatuur** kies je hoeveel opwarming boven je gewenste temperatuur de regeling toestaat voordat ze warmte terugneemt. Voorbeeld: je wilt **20,0 °C** en stelt **0,3 °C** in. Boven **20,3 °C** vraagt Power House minder warmte. Met **1,0 °C** begint dat boven **21,0 °C**. Hoe verder de kamer boven deze grens komt, hoe meer warmte wordt teruggenomen. Het getal bepaalt geen vaste stoptemperatuur of gegarandeerde maximumtemperatuur.

Met **Integrerend bijregelen** kies je hoe ver Power House de interne herstelcorrectie bij langdurige afwijking mag laten oplopen: 0,1–1,0 °C, standaard 0,2 °C. Deze waarde staat los van **Afremmen boven gewenste temperatuur**.

De app toont **Warmte terugnemen boven** naast de gewenste temperatuur en de temperatuur voor extra warmte. Langer doorverwarmen staat standaard aan.

Ook zonder extra opwarming kan de warmtepomp draaien om het warmteverlies van je woning te compenseren. Was de kamer langere tijd te koud, dan kan Power House al eerder extra warmte vragen en daarmee nog een tijdje doorgaan terwijl de kamer opwarmt. De app toont de gewenste temperatuur en **Extra warmte bij afkoeling onder** direct onder het veld.

Langer doorverwarmen staat standaard aan; uitzetten kan hier met de schakelaar **Langer doorverwarmen inschakelen** (in Home Assistant: `Power House run extension enabled`). Staat hij uit, dan verdwijnen de stopgrens en de afkoelinstelling. Een lopende run kan bij weinig vraag op laag vermogen doorgaan tot de stopgrens; een stilstaande warmtepomp wordt niet gestart. Na een stop geldt dezelfde afkoelgrens voor iedere nieuwe start. De minimale looptijd kan een stop uitstellen.

#### Langer doorverwarmen

Dit blok staat binnen **Power House — comfort**. Bij weinig warmtebehoefte kan een draaiende warmtepomp op laag vermogen blijven verwarmen. Je kiest een aparte stoptemperatuur en hoeveel de kamer daarna moet afkoelen. Ook als de comfortregeling al warmte terugneemt, mag de lopende run op laag vermogen doorgaan tot deze stopgrens. Een stilstaande warmtepomp wordt hierdoor niet gestart. De overgang naar laag vermogen hangt af van hoeveel warmte je woning nodig heeft; daarvoor geldt geen vaste kamertemperatuur.

1. Kies bij **Stopgrens boven gewenste temperatuur** hoeveel graden boven je gewenste temperatuur de stopgrens ligt: 0,1–2,0 °C, standaard +0,5 °C. Voorbeeld: je wilt **21,0 °C** en stelt **0,7 °C** in. De stopgrens wordt **21,7 °C**. Met **0,5 °C** wordt dat **21,5 °C**. Verander je deze instelling, kijk dan ook naar de berekende temperatuur voor opnieuw verwarmen: die kan meeveranderen.
2. Kies bij **Afkoeling na stoppen** hoeveel graden de kamer na de stop moet afkoelen: 0,1–3,0 °C, standaard 0,2 °C. Voorbeeld: de stopgrens is **21,7 °C** en je stelt **0,2 °C afkoeling** in. Opnieuw verwarmen is dan mogelijk bij **21,5 °C of lager**. Met **0,7 °C afkoeling** wordt dat **21,0 °C**. We rekenen vanaf de ingestelde stopgrens, ook als de kamer na het stoppen nog warmer wordt. Dezelfde afkoelgrens geldt na een comfortstop én na een gewone stopperiode.

De twee getalvelden staan altijd in dit blok. Daaronder staan **Stopgrens** en **Opnieuw verwarmen mogelijk bij**, berekend met je gewenste temperatuur. Tijdens bewerken staat er **Voorbeeld van je wijziging — nog niet bevestigd**; de huidige instellingen blijven daarnaast leesbaar. De informatieknoppen geven uitleg met getalvoorbeelden. De status toont wat er nu gebeurt, bijvoorbeeld **Wacht op afkoeling** of **Stop aangevraagd**.

De instelling **Afkoeling onder gewenste temperatuur** gaat voor als je na de stop heel ver wilt laten afkoelen. Voorbeeld: je wilt **21,0 °C** en hebt daar **0,2 °C afkoeling** ingesteld. Ook als je bij **Afkoeling na stoppen** een grotere afkoeling kiest, is opnieuw verwarmen uiterlijk bij **20,8 °C** mogelijk. De warmtepomp start pas als je woning warmte nodig heeft en hij lang genoeg uit is geweest. Daardoor kan de kamer in de praktijk wel kouder worden.

Voorbeelden bij een gewenste temperatuur van **21,0 °C**, een stopgrens van **21,7 °C** en **Afkoeling onder gewenste temperatuur** ingesteld op **0,2 °C**:

| Afkoeling na stoppen | Opnieuw verwarmen mogelijk bij | Wat betekent dit? |
| --- | --- | --- |
| 0,2 °C | 21,5 °C | Opnieuw verwarmen is mogelijk terwijl de kamer nog warmer is dan gewenst |
| 0,7 °C | 21,0 °C | Afkoelen tot de gewenste temperatuur |
| 0,9 °C | 20,8 °C | Afkoelen tot 0,2 °C onder de gewenste temperatuur |
| 1,2 °C | 20,8 °C | De instelling **Afkoeling onder gewenste temperatuur** gaat voor: je hoeft niet tot 20,5 °C te wachten |

Bij de stopgrens vraagt Power House de warmtepomp om te stoppen. De warmtepomp stopt later als hij zijn minimale looptijd nog moet afmaken. Ook daarna kunnen de radiatoren of vloer nog warmte afgeven. Bij opnieuw verwarmen bepaalt Power House weer hoeveel vermogen nodig is; de warmtepomp start dus niet altijd op minimumvermogen. De normale beveiligingen blijven gelden.

De voorbeelden hierboven gaan uit van een comfortstop **boven** de gewenste temperatuur. Bij lage vraag met een minimumstand boven F1 kan Power House al stoppen **op** de gewenste temperatuur. Na zo'n stop controleert Power House de actuele kamerwaarde en het setpoint opnieuw vlak vóór het eerste compressorcommando. De start wacht bij een ongeldige of verlopen waarde of als de kamer op of boven het setpoint is.

Langer doorverwarmen staat standaard aan. De instellingen blijven na een controllerherstart behouden. Zie [Power House: langer doorverwarmen](../power-house.md#langer-doorverwarmen) voor de precieze werking, statussen en het gedrag na een herstart.

##### Geavanceerd: afstelling van de regeling

**Temperatuurreactie** en **Power House responsprofiel** met opbouw-/afbouwtijd staan onder geavanceerd. Je hoeft ze niet te openen om langer doorverwarmen in te stellen. De bestaande waarden blijven behouden.

Power House houdt automatisch rekening met eerdere afkoeling. Was de kamer langere tijd te koud, dan kan het tijdens het opwarmen nog extra warmte vragen. Dit herstel wordt begrensd door de ingestelde grens voor afremmen. Zie [de technische uitleg over kamercorrectie](../power-house.md#2-kamercorrectie).

**Bij deze update:** de bestaande instelling `Power House comfort above setpoint` heet in de app **Afremmen boven gewenste temperatuur** en bepaalt opnieuw het begin van warmte terugnemen. Voorheen begon de warme correctie bij het setpoint; nu begint die boven het setpoint plus deze instelling. Met de standaardwaarde 0,3 °C wordt dus later afgeremd. Opgeslagen waarden blijven behouden. Kijk na de update of de gekozen bovenmarge bij je gewenste comfort past.

#### Stooklijn en actueel aanvoerdoel

In de Nederlandse web-app heet de strategie **Stooklijnregeling**; de firmwareoptie
blijft `Water Temperature Control (heating curve)`. **Stooklijn instellen** bevat de
curvepunten. **Actueel aanvoerdoel** is het doel waar de regeling nu naartoe werkt;
**Gemeten aanvoertemperatuur** is de werkelijke meting.

Bij het aanvoerdoel staat de bron: de lokale stooklijn inclusief eventuele
kamercorrectie en begrenzing, de fallback bij ontbrekende buitentemperatuur, of een
bevestigd extern doel. Bij een extern doel wordt ook het lokale stooklijndoel
getoond. Het ingestelde maximum bij een lokaal doel is een grens, geen bevestiging
dat die grens op dat moment ingrijpt. De firmware levert kamercorrectie niet als
aparte meetwaarde aan; de web-app toont daarom geen berekende uitsplitsing ervan.
De stooklijn gebruikt een gefilterde buitentemperatuur, die tijdelijk kan afwijken
van de actuele buitenmeting.

Volg de dagmeting en het woningmodel op de pagina [Leren](leren.md).

### Koelen

Hier staan de instellingen voor koeling en dauwpuntbeveiliging.

#### Dagelijks koelvenster

Het blok **Dagelijks koelvenster** onder **Instellingen → Koelen** combineert de aan/uit-schakelaar met de start- en eindtijd. Het tandwiel bij **Koeltoestemming** op het overzicht opent dezelfde bediening in een popup. Inschakelen komt technisch overeen met `Cooling Enable Source = Schedule`; uitschakelen kiest `Disabled`. De starttijd is inbegrepen en de eindtijd niet; een venster kan over middernacht lopen. Gelijke tijden betekenen uit, waardoor de standaard `00:00-00:00` na installatie of update geen koeltoestemming geeft.

Bij het koelvenster en stille uren kun je uren en minuten rustig na elkaar wijzigen. De tijd wordt opgeslagen zodra je het veld verlaat of op Enter drukt. Bij een schrijffout blijft je invoer staan om opnieuw te proberen.

#### Koelvraag en handmatige toestemming

Het schema geeft alleen toestemming. `Cooling Room Request Required` blijft standaard aan, zodat er binnen het venster nog steeds een kamerkoelvraag nodig is. Zet je die instelling bewust uit, dan geldt het actieve venster als koelvraag. In beide gevallen blijven `OpenQuatt Enabled` en alle dauwpunt-, water- en flowbeveiligingen van kracht. `Manual Cooling Enable` omzeilt alleen de gekozen toestemmingsbron; deze opgeslagen override kan na een herstart terugkomen en omzeilt nooit de veiligheidsbewaking.

#### Klok en stoppen aan het einde van het venster

Zie [Koelen](../dagelijks/koelen.md#wat-kun-je-verwachten) voor het gedrag van het tijdvenster en [Koelen: technische werking](../koelen-technisch.md) voor klokvoorwaarden en wachttijden.

#### Dauwpuntbeveiliging

Koeling is gevoeliger dan verwarming, omdat condensrisico een echte beperking is. Normaal gebruikt OpenQuatt een dauwpuntbron plus veiligheidsmarge. Zonder goede dauwpuntinformatie blijft koeling standaard geblokkeerd.

Bij `Dauwpuntsbenadering` gebruikt OpenQuatt een echte dauwpuntmeting zodra die beschikbaar is. Alleen als die meting ontbreekt, gebruikt OpenQuatt een conservatieve benadering op basis van buitentemperatuur, nachtminimum en kamertemperatuur.

Bij `Expliciet toestaan` gebruikt OpenQuatt geen dauwpuntgrens: ook een beschikbare dauwpuntmeting wordt dan genegeerd. Alleen de ingestelde minimale koel-aanvoer blijft gelden. Gebruik dit alleen als je de installatie zelf bewaakt en het condensrisico bewust accepteert.

#### Externe koelbronnen

Voor de dauwpuntbewaking kun je één of meer [Bluetooth-sensoren](bluetooth.md#ondersteunde-bluetooth-sensoren) aanwijzen. Bij **Auto** tellen die direct mee. Is een dauwpunt verplicht en levert geen van die sensoren nog een geldig meetpaar, dan blokkeert OpenQuatt de koeling.

Wil je dauwpuntbronnen uit Home Assistant gebruiken, volg dan de
[companion-handleiding voor dynamische koelbronnen](https://github.com/OpenQuatt/home-assistant-openquatt/blob/main/docs/cooling.md).
Kies in de webapp `Auto`, `Home Assistant`, `API input`, `MQTT` of `Bluetooth` als dauwpuntbron.
In `Auto` gebruikt OpenQuatt het hoogste geldige dauwpunt. Vallen alle toegewezen
[Bluetooth-sensoren](bluetooth.md) uit, dan blokkeert koeling bij een verplicht dauwpunt.

Wil je externe bronwaarden of toestemmingssignalen via MQTT aanleveren, configureer dan eerst de broker bij **Bronnen / integraties -> MQTT inputbronnen**. In **MQTT sensoren** kun je per topic zien wat OpenQuatt verwacht en ongebruikte topics uitzetten. Zie [MQTT inputbronnen](../mqtt.md) voor topics, payload en geldigheid. Zonder MQTT-broker kan hetzelfde via [API inputbronnen](../api-input.md).

### Chill

Hier koppel je een Quatt Chill aan OpenQuatt. Zet eerst **Chill-ondersteuning** aan; OpenQuatt zoekt dan naar Chill-controllers op je netwerk en toont ze onder **Chill toevoegen**. Kies een controller, geef hem een naam en voer de koppelcode in die op de webpagina van die controller staat. Per gekoppelde Chill stel je daarna de doeltemperaturen en de watergrenzen in, en zie je de verbindingsstatus. Met **Ontkoppelen** haal je een Chill weer weg.

Zie [Chill](../chill.md) voor de werking, de veiligheidsregels en wat je doet als de verbinding niet lukt.

### Bronnen / integraties

Zie [Bronnen en integraties](bronnen.md) voor sensorselectie, actieve bronnen en fallback.

### Toegang & Cloud

#### Toegang en beveiliging

Onder **Instellingen → Toegang & Cloud → Toegang & Beveiliging** beheer je de gebruikersnaam en het wachtwoord van de OpenQuatt-webinterface en controleer je de beveiliging van de ESPHome-verbinding met Home Assistant.

Home Assistant stelt de API-encryptie bij de eerste koppeling automatisch in; je hoeft geen sleutel te kopiëren. Volg [OpenQuatt koppelen aan Home Assistant](../dashboard/koppelen.md) voor de koppelprocedure.

Ben je het wachtwoord vergeten of werkt de bestaande Home Assistant-koppeling niet meer door een onbekende sleutel? Gebruik [Herstelpagina gebruiken](herstel.md). Voor authenticatie van eigen HTTP-clients zie [API inputbronnen](../api-input.md#authenticatie).

#### OpenQuatt Cloud

Met de optionele **OpenQuatt Cloud** volg je je warmtepomp in de OpenQuatt-app en op [cloud.openquatt.nl](https://cloud.openquatt.nl), ook als je niet thuis bent. De cloud staat standaard uit en de regeling werkt altijd zonder cloud. Zet hem hier aan en toon een koppelcode, als tekst en als QR-code, om de controller aan je account te koppelen. Onderaan staan links naar het webpaneel en naar de app in Google Play en de App Store. Instellen kan alleen als je de web-app via het IP-adres of `openquatt.local` opent. De cloud bewaart alleen de laatste status en de meldingen (opgeloste 90 dagen); de historie blijft op je controller. Zie [OpenQuatt Cloud](../cloud.md) voor koppelen, wat er naar de cloud gaat en veiligheid.

### Service

Hier staan commissioning, tests, kalibratie en andere servicetaken. Gebruik deze groep alleen voor een gerichte controle of afstelling en volg de aanwijzingen in de web-app.

#### Regelmodus forceren

Kies CM0 (stand-by), CM1 (alleen circulatie) of CM98 (vorstcirculatie) en stel de duur in. De standaard is 30 minuten. Je kunt ook 10 minuten, 2 uur of **Zonder eindtijd** kiezen.

Een test zonder eindtijd stopt zodra je **Terug naar automatisch** kiest of zodra de controller opnieuw opstart. Met die knop kun je ook een test met een ingestelde duur eerder beëindigen. Ook als je de web-app sluit, loopt de test door. Bij een test van 2 uur of zonder eindtijd heeft vorstbescherming voorrang.

#### Ontluchten

**Ontluchten** draait in CM100 een pomp-only programma van 5 minuten met een rustige start, pomp-pulsen en stabilisatie. Tijdens een rustpuls mag de gemeten flow kort naar nul zakken. De routine stopt met een fout zodra 120 seconden aaneengesloten geen geldige flow van minstens 20 L/h is gedetecteerd. De gevraagde iPWM toont de opdracht van het programma, niet een bevestiging dat de pomp draait of water stroomt. Het resultaat onderscheidt **Mislukt** met foutreden van **Afgebroken**. Na een fout of afbreken keert de routine niet automatisch terug naar Auto; de optie voor terugkeer naar Auto geldt alleen bij normaal afronden.

#### Flowschatting

Start de service (CM100) en open **Flowschatting**. Laat de kleppen tijdens de meting in
dezelfde stand staan en gebruik geen warm water. De routine gebruikt de geselecteerde
flowmeter. Ze stuurt bij Single één pomp aan en bij Duo beide pompen met dezelfde iPWM.
Bij een gecombineerde Duo-meting gebruikt ze de laagste van beide flowwaarden. Voor
elke meting moeten beide buitenunits een nieuwe waarde doorgeven.
De opdracht daalt van 850 naar 50 in stappen van 100. Per stap wacht de routine op
bevestigde pompaansturing en drie verse, stabiele flowmetingen. Bij lage pompaansturing
mag de flow aanvankelijk nul zijn. Het meetvenster toont de geschatte resterende tijd.

Blijven de pulsen van de lokale flowmeter uit na een nulmeting of blijft de
pompfeedback bij iPWM 850 tussen stand-by en het normale werkbereik, dan probeert
OpenQuatt na 100 seconden één keer een hogere pompsnelheid. De ijklijn begint dan
bij iPWM 750 en telt acht meetpunten. De nulmeting mag van vóór de start zijn. Ze telt
niet als meetpunt. De pomp moet de opdracht bij 850 wel hebben bevestigd.
Bij Duo moeten beide pompen de gevraagde stand bevestigen.
Een storingscode van vóór de bevestiging kan nog bij de vorige pompstand horen.
De meting stopt als de pomp na bevestiging van de nieuwe stand een storing meldt.
Vanaf 750 zijn alle meetpunten verplicht.
OpenQuatt schat de flow alleen binnen het gemeten bereik.

Tijdens de pompkalibratie kan de lowflow-melding uitblijven als alle warmtebronnen
stilstaan. Met een ingestelde OpenTherm-ketel moet een recente ketelstatus
bevestigen dat verwarming, warm water en de brander uit zijn. De
minimumflowbeveiliging voor compressorbedrijf blijft actief.

De flow moet van het eerste tot het laatste meetpunt minstens 50 L/h toenemen.
OpenQuatt slaat de ijklijn automatisch op. Bij afbreken of mislukken van de meting
blijft een eerder opgeslagen ijklijn beschikbaar. De instellingenback-up en de
volledige back-up bevatten de ijklijn die bij de huidige flowconfiguratie past.
OpenQuatt zet die alleen terug op de controller die de back-up maakte en bij een
passende flowconfiguratie. Bij een andere controller of onbekende herkomst slaat
OpenQuatt de ijklijn over. Een bestaande ijklijn blijft bewaard en de rest van de
back-up wordt normaal hersteld. Maak opnieuw een ijklijn via **Service → Flowschatting**
na vervanging van de controller of aanpassingen aan het hydraulische circuit.
**Geschatte flow** interpoleert tussen
de meetpunten wanneer de pompen binnen het geijkte bereik draaien. Bij gewoon bedrijf
gebruikt de minimumflowcontrole de geselecteerde flowmeter. Zie
[Noodbedrijf via ijklijn](bronnen.md#noodbedrijf-via-ijklijn) voor de handmatige omschakeling.

#### Flowregeling afstellen

Start de service (CM100) en open **Flowregeling afstellen**. OpenQuatt voert twee
pompstaptests uit en controleert daarna de berekende Kp/Ki met een
flowdoelstap. Laat kleppen en andere pompen tijdens de test gelijk staan.
**Huidige Kp/Ki** toont de actieve waarden; tijdens validatie worden tijdelijk
testwaarden gebruikt en als **Tijdelijke test-Kp/Ki** getoond. Vóór de
validatiestap probeert de regeling maximaal vier minuten de ingestelde doelflow
te bereiken en te stabiliseren. Een nieuw voorstel verschijnt pas na afronden en wordt
pas met **Toepassen** opgeslagen als regelinstelling.

Bij afbreken of mislukken blijven de reden en een hersteladvies zichtbaar.
Eventuele tijdelijke Kp/Ki en het flowdoel worden hersteld. Controleer bij
ontbrekende of instabiele flow de gekozen flowbron, circulatie en kleppen;
ontlucht zo nodig en probeer opnieuw. Kleine meetfluctuaties zijn toegestaan,
maar ontbrekende flow, een onbruikbare pomprespons of een te sterk veranderende
flow stoppen de meting. Een resultaat met beperkte validatie is geen garantie
voor iedere bedrijfsconditie; controleer de flowregeling na toepassen.

#### Buitenunitinstellingen en ontdooien

Zie [Bodemplaatverwarming](../bodemplaatverwarming.md) voor regelmethoden,
generatieverschillen en het opslaan en opnieuw toepassen van deze instellingen.

Onder **Instellingen buitenunit → Ontdooien** zie je per buitenunit de actuele status en de waargenomen cyclusduur. Kies **Instellingen uitlezen** om de huidige methode te laden. Het info-icoon naast **Ontdooimethode** legt de ondersteunde modi uit. Een wijziging vraagt om bevestiging. De buitenunit moet de gekozen methode terugmelden voordat OpenQuatt de wijziging als geslaagd toont. Met **Na herstart opnieuw toepassen** kun je die methode per buitenunit bewaren.

Onder **Technische metingen** staan de buitenluchttemperatuur, de verdampertemperatuur, de verdampingstemperatuur van het koudemiddel en de compressorfrequentie. Zie [Ontdooien](../defrost.md) voor de werking van de modi en de uitleg van de metingen.

`Handmatig ontdooien` vraagt na bevestiging één cyclus aan bij een reeds verwarmende buitenunit met bewezen flow. De ODU beslist over acceptatie en uitvoering. OpenQuatt bewaart deze aanvraag niet en herhaalt haar niet automatisch. Veiligheidsstops houden voorrang; na afloop hervat de actuele regeling.

#### Ketelvermogen meten

De `Boiler power test` stabiliseert eerst de flow en meet daarna het afgegeven ketelvermogen. De test duurt meestal 5 tot 15 minuten. Een bruikbaar resultaat kan als voorstel voor `Boiler rated heat power` worden toegepast. Bij een aan/uit-ketel blijft de fysieke aansturing binair.

#### Temperatuursensoren kalibreren

De taak `Temperatuursensoren kalibreren` bepaalt naast de relatieve offsets van HP1/HP2 ook een offset voor de actieve aanvoertemperatuurbron. Het resultaat wordt pas actief na `Offsets toepassen`. OpenQuatt bewaart afzonderlijke aanvoercorrecties voor lokale PT1000, lokale DS18B20 en Home Assistant en activeert bij een bronwissel automatisch de passende correctie. De CIC-correctie blijft geldig na een gewijzigde feed-URL; een andere Home Assistant-invoer vereist wel een nieuwe kalibratie. Een korte automatische fallback tijdens een bronstoring wordt ongecorrigeerd gebruikt en wist geen opgeslagen bronkalibratie.

#### Installatiebewaking

Onder `Installatiebewaking` zie je per warmtepomp actieve en herstellende incidenten, wat daarvan het effect op de regeling is en hoe OpenQuatt erop reageert. Herstelde gelatchte incidenten blijven zichtbaar totdat je de melding als gezien markeert. Als een storing volgens de warmtepomp een echte uit- en inschakeling van de buitenunit vereist, verschijnt een aparte knop waarmee je na uitvoering bevestigt dat de powercycle werkelijk is uitgevoerd. Het paneel toont daarnaast compressorstarts, hydraulische aandachtspunten en verbindingsstatussen. De alarmgrenzen voor compressorstarts zijn uitklapbaar en bedoeld voor incidentele aanpassing.

### Systeem

Zie [Updates en backups](onderhoud.md) voor systeembeheer en gegevensopslag, en [Herstelpagina gebruiken](herstel.md) voor toegang en herstel.

### Backup

Onder **Backup** download je een volledige of losse back-up van je instellingen, energiehistorie, leerdata en het Meetarchief. Bij herstel vink je aan welke onderdelen je wilt terugzetten. Zie [Back-up en herstel](onderhoud.md#backup-en-restore) voor de inhoud en de herstelstappen.

### Wijzigingen

Het **Wijzigingslogboek** toont welke instellingen via de web-app zijn aangepast, met tijdstip en de oude en nieuwe waarde. De nieuwste wijziging staat bovenaan. OpenQuatt bewaart de laatste 100 wijzigingen in de flash-partitie `openquatt_data`, zodat ze een herstart of update overleven en vanuit elke browser zichtbaar zijn; oudere wijzigingen vallen automatisch weg. Het tijdstip komt van de klok van de browser waarin je de wijziging maakte. Met **Exporteren (JSON)** download je het logboek als JSON-bestand.

Wijzigingen via Home Assistant, MQTT of de ESPHome-API verschijnen hier niet, en tekstvelden zoals adressen of tokens worden bewust niet gelogd. Lange namen en waarden worden ingekort tot ze in een logregel passen.

### Gegevens delen

Onder **Gegevens delen** kies je of OpenQuatt gebruiksstatistieken en prestatiemetingen mag delen. Beide staan standaard uit en werken los van elkaar. Zie [Gegevens delen en privacy](privacy.md) voor wat er wordt gedeeld en hoe je het weer uitzet.

## Verder

- [Overzicht van de web-app](../web-app.md)
- [Problemen oplossen](../problemen-oplossen.md)
