# Verwarmen en comfort

## In een zin

OpenQuatt zit tussen je thermostaat en je warmtepomp:

- de thermostaat vraagt warmte of koeling;
- de warmtepomp maakt die warmte of koeling;
- OpenQuatt beslist hoe actief of terughoudend het systeem mag reageren;
- de web-app laat zien wat er gebeurt en waar je iets kunt aanpassen;
- Home Assistant kan daar optioneel een dashboard en automatisering aan toevoegen.

## Wat doet OpenQuatt precies?

OpenQuatt vervangt je thermostaat niet. Het is de laag die meetwaarden verzamelt, controleert welke bron bruikbaar is en de warmtepomp rustiger en slimmer laat reageren.

Praktisch betekent dat:

- OpenQuatt kijkt welke temperatuur- en flowwaarden het echt vertrouwt;
- het voorkomt dat het systeem te agressief reageert op kleine schommelingen;
- het houdt rekening met grenzen en beveiligingen;
- het maakt gedrag zichtbaar in de web-app en, als je die gebruikt, Home Assistant.

## Verwarmen: twee manieren van denken

OpenQuatt kent twee hoofdstrategieën voor verwarmen. Voor de meeste gebruikers is dit de belangrijkste keuze.

### 1. `Power House`

`Power House` denkt vooral vanuit het huis en het comfort.

In gewone taal:

- hoe koud is het buiten;
- hoe ver zit de kamer van het gewenste punt af;
- hoeveel warmte heeft het huis dan ongeveer nodig;
- hoe snel mag die warmtevraag oplopen of afnemen.

Deze strategie past vaak goed als je:

- vooral naar kamertemperatuur en comfort kijkt;
- wilt dat OpenQuatt meer zelf beslist;
- rustige, langere verwarmingsruns prettig vindt;
- bij `Duo` wilt dat OpenQuatt zelf de zuinigste geldige combinatie kiest.

Eenvoudig onthouden:

- `Power House` denkt eerst aan het huis, en pas daarna aan de warmtepomp.

Bij **Instellingen → Verwarmen → Power House — comfort** vind je twee herkenbare onderdelen.

#### Op temperatuur houden

Power House berekent hoeveel warmte nodig is om je woning op temperatuur te houden. Met **Afkoeling onder gewenste temperatuur** kies je hoeveel graden de kamer mag afkoelen voordat Power House extra warmte vraagt. Voorbeeld: je wilt **21,0 °C** en stelt **0,2 °C afkoeling** in. Dan vraagt Power House extra warmte als de kamer onder **20,8 °C** komt. Met **0,4 °C afkoeling** gebeurt dat onder **20,6 °C**.

Met **Afremmen boven gewenste temperatuur** kies je wanneer Power House warmte gaat terugnemen. Je wilt bijvoorbeeld **20,0 °C** en stelt **0,3 °C** in: boven **20,3 °C** vraagt de regeling minder warmte. Met **1,0 °C** begint dat boven **21,0 °C**. Hoe verder de kamer boven die grens komt, hoe meer warmte wordt teruggenomen. De app toont de berekende temperatuur. Dit is geen gegarandeerde maximumtemperatuur.

Ook zonder extra opwarming kan de warmtepomp draaien om het warmteverlies van je woning te compenseren. Was de kamer langere tijd te koud, dan kan Power House al eerder extra warmte vragen en daarmee nog een tijdje doorgaan terwijl de kamer opwarmt. **Langer doorverwarmen** staat standaard aan. De warmtepomp kan daardoor bij weinig vraag op laag vermogen doorgaan; een stilstaande warmtepomp wordt hierdoor niet gestart. De verdere afstelling staat onder **Geavanceerd**.

#### Langer doorverwarmen

Bij weinig warmtebehoefte kan een draaiende warmtepomp op laag vermogen blijven verwarmen. **Langer doorverwarmen** staat standaard aan en hoort alleen bij Power House. Je kunt het uitzetten in de web-app onder Instellingen → Verwarmen met **Langer doorverwarmen inschakelen**, of in Home Assistant met `Power House run extension enabled`. Je kiest een aparte stoptemperatuur en hoeveel de kamer daarna moet afkoelen. De lopende run mag ook bij warmte terugnemen door de comfortregeling doorgaan op laag vermogen. Een stilstaande warmtepomp wordt hierdoor niet gestart. Na elke stop, ook zonder comfortstop, geldt dezelfde afkoelgrens voordat normale vraag opnieuw mag starten.

Voorbeeld: je wilt **21,0 °C** en stelt bij **Stopgrens boven gewenste temperatuur** **0,7 °C** in. Power House vraagt de warmtepomp dan bij **21,7 °C** om te stoppen. Stel je bij **Afkoeling na stoppen** ook **0,7 °C** in, dan kan de warmtepomp bij **21,0 °C of lager** weer starten als je woning warmte nodig heeft. De app toont de temperaturen die uit jouw keuzes volgen.

De warmtepomp stopt later als hij zijn minimale looptijd nog moet afmaken. Daarna moet hij een minimale tijd uit blijven voordat hij weer kan starten. De radiatoren of vloer kunnen na de stop nog warmte afgeven. De instelling **Afkoeling onder gewenste temperatuur** begrenst hoe ver je de kamer laat afkoelen voordat opnieuw verwarmen mogelijk wordt. Zie [Langer doorverwarmen instellen](../web-app/instellingen.md#langer-doorverwarmen) voor voorbeelden en uitleg, en [Power House](../power-house.md) voor de technische werking.

### 2. Stooklijnregeling (`Water Temperature Control`)

Deze strategie denkt vooral vanuit de gewenste watertemperatuur.

In gewone taal:

- hoe koud is het buiten;
- welke aanvoertemperatuur hoort daar ongeveer bij;
- zit de echte aanvoer daaronder of daarboven;
- hoeveel extra warmtepompvraag is nodig om die aanvoer te volgen.

Deze strategie past vaak goed als je:

- gewend bent te werken met een stooklijn;
- de aanvoertemperatuur centraal wilt zetten;
- liever in watergedrag denkt dan in een huismodel;
- zelf duidelijk wilt bepalen welke aanvoertemperatuur bij welk weer past.

Eenvoudig onthouden:

- stooklijnregeling denkt eerst aan het water, en pas daarna aan het huis.

## Welke strategie moet ik kiezen?

Er is geen universeel beste keuze. Kies vooral de strategie die het best past bij hoe jij je systeem bekijkt.

Kies eerder `Power House` als:

- je comfort en kamertemperatuur het belangrijkst vindt;
- je zo min mogelijk in stooklijninstellingen wilt denken;
- je wilt dat OpenQuatt bij `Duo` veel zelf optimaliseert.

Kies eerder stooklijnregeling als:

- je gewend bent aan weersafhankelijke regeling;
- je graag met aanvoertemperaturen werkt;
- je liever een klassieke verwarmingsaanpak volgt.

Twijfel je? Begin dan met de strategie die het meest logisch voelt, en wissel niet te snel heen en weer. Eerst kijken hoe het systeem zich over langere tijd gedraagt is meestal verstandiger dan direct finetunen.

## Geleidelijk opwarmen na nachtverlaging

Bij `Power House` kun je na een thermostaatverhoging of bij normale warmtevraag
geleidelijk opwarmen, afhankelijk van de startgrens. De functie staat standaard uit. Je thermostaat blijft de gewenste
eindtemperatuur bepalen; dit werkt ook met andere thermostaten dan Tado.

Bij een startgrens van 0,5–5,0 °C zet je de functie aan vóór je de thermostaat hoger zet. Bij een nieuw doel van
20,5 °C en een gemeten kamer van 18 °C is het verschil 2,5 °C: groter dan de
standaardstartgrens van 1,5 °C. Het eerste vaste tussendoel wordt 18,1 °C.
Na bereiken volgt direct een nieuwe stap. Wordt het tussendoel na 45 minuten
niet gehaald, dan groeit een aparte boost; het tussendoel blijft staan.
Na iedere behaalde stap wordt de boost nul. Het regeldoel blijft begrensd op
de thermostaattemperatuur. De boost groeit alleen zolang er ruimte tot dat
doel is. Geeft een hoger setpoint weer ruimte na begrenzing, dan begint een
nieuwe staptijd voordat de boost verder groeit.

Bij startgrens **0,5–5,0 °C** start alleen een nieuwe thermostaatverhoging de
sessie. Bij **0,0 °C** warmt de functie geleidelijk op zodra de normale regeling
een gekwalificeerde warmtevraag heeft, ook bij een herstart na Langer doorverwarmen. De normale
starttoestemming en beveiligingen blijven gelden. Na bevestigde fysieke stilstand
begint de normale nulgrensstart met de actuele geleidelijke opwarmvraag, niet
met de vóór de start opgebouwde hogere vermogensvraag. Bij zo'n herstart kan de sessie
op of boven het einddoel actief blijven zonder boost; anders eindigt de sessie
bij bereikt comfort. Bij 0,0 °C groeit de boost niet tijdens een CH-blokkade.
Als de sessie actief blijft, begint na vrijgave een nieuwe staptijd en telt
de oorspronkelijke sessieduur door. Een sessie na Langer doorverwarmen kan
eindigen als de herstartcontext wegvalt. Na de ingestelde limiet (1–24 uur, standaard 8 uur) neemt
de normale regeling over. Opwarmen kan langer duren; een
energiebesparing is niet gegarandeerd.
De stooklijn gebruikt deze functie niet. Bij uitsluitend ketelbedrijf is de
nieuwe automatische regeling met startgrens 0,0 °C niet actief.

Zie [Geleidelijk opwarmen instellen](../web-app/instellingen.md#geleidelijk-opwarmen-na-nachtverlaging)
voor de bediening, instellingen en voorbeelden.

## Hoe kiest OpenQuatt een compressorstand?

Bij automatisch verwarmen bekijkt OpenQuatt de frequenties uit de ingelezen standentabel van iedere warmtepomp. Het performancemodel schat bij die frequenties en de buiten- en watertemperatuur hoeveel warmte de unit levert. De regeling kiest daaruit een passende stand; bij `Duo` beoordeelt zij de combinatie van beide units binnen de bestaande inschakel- en wisselvoorwaarden.

Zo kunnen extra standen tussen de bestaande meetpunten worden gebruikt. Voor V2-new-modellen met de uitgebreide standentabel loopt automatisch verwarmen tot **110 Hz**; V1, V1.5 en de V2-legacy-tabel blijven begrensd op **90 Hz**. Je ingestelde dag-/stiltegrens en uitgesloten frequenties kunnen die keuze verder beperken. Standen zonder geldige tabel of bruikbare performancegegevens zijn geen nieuwe startkandidaten. Bij Water Temperature Control kan de regeling vanaf een stand boven 90 Hz direct terug naar een lagere stand die het watermodel ondersteunt als vasthouden of de tussenstap buiten de perfmap valt. Bij Duo stelt de regeling een gewone stap van de andere unit uit als één terugschakeling een geldig paar oplevert. De overige beveiligingen blijven actief.

N.B. Voor V2-new-modellen staat de maximumfrequentie **standaard nog op 90 Hz**. Onder Instellingen → Installatie moet de "Maximale compressorfrequentie overdag" (en indien gewenst ook de limiet bij stille uren) handmatig omhoog worden gezet om de standen tot 110 Hz daadwerkelijk te laten gebruiken.

## `Single` en `Duo`

Bij `Single` is er een warmtepomp. Bij `Duo` zijn het er twee.

Voor de meeste gebruikers is vooral dit belangrijk:

- `Single` is eenvoudiger te volgen;
- `Duo` hoeft niet altijd beide units tegelijk hard te laten werken;
- rustige, langere runs zijn meestal prettiger dan snel op- en afschakelen.

Het precieze gedrag hangt af van de gekozen strategie:

- bij stooklijnregeling werkt OpenQuatt in de basis rustig op naar `Duo`;
- bij `Power House` kijkt OpenQuatt meer naar welke geldige combinatie het beste past en het zuinigst is.

## Wat hoef je niet meteen te doen?

Je hoeft niet direct:

- ingewikkelde parameterlijsten te leren;
- allerlei instellingen tegelijk te veranderen;
- elk klein verschil in het dashboard te willen verklaren.

Voor de meeste gebruikers is deze volgorde beter:

1. eerst zorgen dat de juiste bronnen gekozen zijn;
2. daarna kijken of het systeem logisch en rustig reageert;
3. pas daarna kleine wijzigingen proberen.


## Bediening en verder lezen

Zie [Instellingen aanpassen](../web-app/instellingen.md) voor de bediening in de web-app en [Dagelijkse controle](controleren.md) voor normaal gebruik.


### Temperatuurbegrenzing en handbediening

De buitenunit voert zijn eigen temperatuurafhankelijke frequentiebegrenzing en beveiligingen uit volgens de ODU-configuratie. De gerealiseerde compressorfrequentie kan daardoor lager zijn dan de gevraagde stand. OpenQuatt kopieert deze ODU-plafonds niet naar een tweede temperatuur-envelop. Het bereik van een prestatietabel is geen zelfstandige bedrijfsgrens: boven 12 °C buitenlucht wordt V1/V1.5 niet door zo'n extra envelop geblokkeerd.

OpenQuatt behoudt zijn bestaande flow-, vorst-, waterovertemperatuur-, incident-, start/stop- en defrostbewaking. Dag-/stiltegrenzen en frequentie-uitsluitingen blijven bij automatisch bedrijf gelden. Prestatietabellen worden gebruikt voor vermogensschatting en standkeuze; ontbrekende modelgegevens kunnen de beschikbare modelkandidaten beperken.

Ook bij handbediening blijft een warmtepomp in Standby zolang de compressorvraag nul is of een startbewaking de vraag tegenhoudt. Het selecteren van Heating of Cooling geeft op zichzelf geen startvrijgave en wist geen verdiende minimale stilstandtijd.
