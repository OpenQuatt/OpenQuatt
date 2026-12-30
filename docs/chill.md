# Chill

OpenQuatt kan één of meer **Quatt Chill**-units laten meedraaien die dezelfde cv-waterkring delen
als je warmtepomp. Een Chill is een binnenunit die één ruimte koelt of verwarmt. OpenQuatt blijft de
hoofdregelaar: het bepaalt de systeemmodus en zet de Chill(s) aan wanneer dat mag en veilig is.

Voor koelen in het algemeen zie [Verwarmen en koelen](verwarmen-en-koelen.md) en
[Koelen: technische werking](koelen-technisch.md). Deze pagina beschrijft het samenspel met een Chill.

> [!NOTE]
> Chill-ondersteuning is nieuw en werkt alleen met een Chill waarvan de controller de
> [OpenChill](https://github.com/OpenQuatt/OpenChill)-firmware draait. OpenQuatt ziet een Chill met
> de originele Quatt-besturing niet. De
> [OpenChill-printplaat](https://electropaultje.nl/product/heatpump-controller-c-edition/) plaats je
> plug-and-play in de Chill. OpenQuatt stuurt de controller een modus en doeltemperatuur en leest de
> status terug. Zonder gekoppelde, verbonden controller blijft de functie zichtbaar maar doet ze niets.

## Hoe een Chill de waterkring gebruikt

Een Chill werkt als een kleine water-luchtwarmtepomp in de kamer. De cv-kring is zijn warmtebron of
-afvoer:

- **Koelen:** de Chill haalt warmte uit de kamer en geeft die, samen met de warmte van zijn eigen
  compressor, af aan het cv-water. Het water wordt dus **warmer**; de warmtepomp buiten moet die
  warmte afvoeren.
- **Verwarmen:** de Chill haalt warmte uit het cv-water en geeft die aan de kamer. Het water wordt
  dus **kouder**.

De **doeltemperatuur** is de gewenste kamertemperatuur. De Chill regelt daar zelf op met zijn eigen
temperatuursensor in de kamer.

### Aansluiten op de waterkring

De **inlaat** van de Chill hoort op de **aanvoer** en de **uitlaat** op de **retour**. Bij een radiator
is de aanvoer de leiding naar de radiatorkraan met de thermostaatknop. Zit de Chill met beide
aansluitingen op de aanvoerleiding van een radiator (in serie), dan zit de inlaat aan de kant van de
warmtepomp en moet de radiatorkraan open blijven. Op de Chill en op de kranen staat welke kant de
inlaat is.

Draaiende pompen van de warmtepomp duwen het water dan in dezelfde richting door de Chill als zijn
eigen pomp. Zit hij omgekeerd, dan draait hij nog steeds, maar trekt zijn pomp retourwater aan en duwt
hij dat de aanvoer in, tegen de warmtepomp in. Je radiatoren krijgen dan kouder water, en op een lage
pompsnelheid stroomt er mogelijk geen water door de Chill. OpenQuatt herkent dat en meldt **Aansluiting
omgedraaid?** (zie [De Chill-tab](#de-chill-tab)). De pompsnelheid stel je in op de Chill-controller;
zie de [OpenChill-README](https://github.com/OpenQuatt/OpenChill#readme).

## Wat doet Chill-ondersteuning?

De Chill en de warmtepomp delen één waterkring, dus ze mogen elkaar niet tegenwerken. OpenQuatt
coördineert dat:

- **Interlock:** verwarmen en koelen sluiten elkaar uit. Een Chill koelt nooit terwijl de
  warmtepomp de kring verwarmt of het huis om warmte vraagt: verwarmen van het huis gaat altijd voor.
  Een Chill verwarmt nooit terwijl de warmtepomp koelt.
- **Ondersteuning door de warmtepomp:** zodra een Chill koelt (zijn compressor draait), vraagt
  OpenQuatt de warmtepomp om de kring te koelen, zodat de warmte van de Chill wordt afgevoerd. Staat
  een Chill op verwarmen, dan houdt de warmtepomp de kring warm genoeg. De cv-ketel springt nooit
  bij voor een Chill.
- **Watergrenzen:** koelen stopt zodra het cv-water te warm wordt (instelling *Watergrens koelen*,
  standaard 35 °C) en verwarmen zodra het te koud wordt (*Watergrens verwarmen*, standaard 15 °C).
  Welke meting telt:
  - stroomt er al een minuut onafgebroken water door de Chill, dan zijn eigen meting: bij verwarmen
    het water dat hij binnenkrijgt (water in), bij koelen het water dat hij afgeeft (water uit);
  - anders de aanvoertemperatuur van OpenQuatt, zolang de warmtepomp water rondpompt (en tot twee
    uur daarna de laatste waarde van toen: een kring die net verwarmd is, blijft nog even warm);
  - is er geen van beide, dan mag een Chill die niet door een grens is gestopt starten; zijn eigen
    meting neemt het over zodra de flow een minuut staat.

  Bij verwarmen telt het water in, omdat het water uit al gauw 6 °C kouder is, en nog kouder als de
  pomp van de Chill langzamer draait. Met de grens op het water uit zou de Chill stoppen bij een
  kring van ongeveer 21 °C, precies waar de warmtepomp pas gaat bijspringen. Daarnaast stopt een
  verwarmende Chill altijd als zijn water uit 5 °C of kouder wordt, zodat zijn warmtewisselaar
  niet bevriest. Een controller die nog geen water in meldt, valt terug op het water uit.

  Het water in een stilstaande Chill neemt de temperatuur van de ruimte aan, en vlak na het
  starten van de pomp meet hij nog even dat stilstaande water; daarom die volgorde. Een korte
  hapering van de flowschakelaar (minder dan 15 seconden) telt niet als onderbreking.
  Na een stop start de Chill pas weer op een actuele kringmeting, dus terwijl de warmtepomp water
  rondpompt, als die 2 °C binnen de grens is. Een onthouden waarde telt dan niet: die kan van vóór
  de stop zijn. Stopte hij op zijn eigen meting, dan moet de kring sinds de stop ook 2 °C zijn
  verbeterd, anders zou hij op de grens aan en uit gaan. Na een half uur krijgt een gestopte Chill
  altijd een nieuwe proefstart. Meldt een doorstroomde Chill geen geldige watertemperatuur, dan
  blijft hij uit met de melding *geen watertemp* (zonder warmtepompondersteuning) tot die proefstart.
- **Fail-safe:** een Chill wordt alleen aangestuurd als hij is ingeschakeld, verbonden en
  storingvrij is en er een geldige watertemperatuur is. Bij twijfel (geen verbinding, storing,
  buiten de watergrens) blijft de Chill uit. Staat **Chill-ondersteuning** uit, dan blijft elke
  Chill uit, ook bij een handmatige modus. Flow is geen startvoorwaarde: de pomp van de Chill draait
  pas als de Chill aan staat, en de Chill wacht zelf op flow voordat zijn compressor start.

De zware regeling (compressor, ventilator, beveiligingen) zit op de Chill-controller. OpenQuatt
stuurt alleen de modus en de doeltemperatuur en leest de status terug.

## Een Chill koppelen

1. Zet de Chill-controller aan en zorg dat hij op hetzelfde netwerk zit als OpenQuatt.
2. Open **Instellingen → Chill** en zet **Chill-ondersteuning** aan.
3. Onder **Chill toevoegen** verschijnen binnen enkele seconden de controllers die OpenQuatt op je
   netwerk hoort. Klik bij de juiste controller op **Koppelen**.
4. Geef de Chill een herkenbare naam, bijvoorbeeld de ruimte waar hij staat.
5. Voer de **koppelcode** in. Die staat op de webpagina van de Chill-controller (vier groepen van vier
   tekens, zoals `7KQ2-M9XD-4TPA-W1HC`); het koppelformulier heeft een knop die die pagina direct
   opent. Controleer dat het adres bij jouw controller hoort. Hoofdletters, spaties en streepjes maken
   niet uit.
   OpenQuatt toont de code daarna niet meer, ook niet in Home Assistant.
6. Klik op **Koppel**. Binnen enkele seconden springt de status naar **Verbonden**.
7. Rond de **inbedrijfstelling** af (zie hieronder). Tot die tijd zet OpenQuatt de Chill niet aan.

Je kunt maximaal **twee** Chills koppelen. Per gekoppelde Chill stel je in:

- **Naam**, **Ingeschakeld** en **Verwarmen-assist** (laat een omkeerbare Chill bij verwarmen
  bijspringen);
- **Water-minimum** en **Water-maximum**: de grenzen waarbinnen de Chill mag werken;
- **Opstartgeluid**: het melodietje dat de Chill speelt als hij stroom krijgt, of geen geluid.
  Standaard geldt wat op de controller is ingesteld. Je kiest uit de eigen melodieën van OpenChill,
  een paar rechtenvrije klassiekers, of de eigen melodie die je op de webpagina van de controller
  invult. Een nieuwe keuze speelt de Chill meteen een keer af. De controller bewaart de keuze, want bij het aanzetten is OpenQuatt nog niet
  verbonden. Deze instelling verschijnt alleen bij een controller met een buzzer, zoals de
  OpenChill-printplaat.

De **doeltemperatuur** (16–31 °C) stel je in op de kaart van de Chill in de Chill-tab: één temperatuur
voor koelen én verwarmen, net als in de Quatt-app; de modus bepaalt wat de Chill ermee doet.

Met **Ontkoppelen** haal je een Chill weg. OpenQuatt stuurt hem dan eerst uit en vergeet daarna de
koppeling.

### Inbedrijfstelling

Direct na het koppelen opent OpenQuatt de Chill-tab en vraagt op de kaart van de Chill of hij **al
aangesloten was en werkte**, of **nieuw of opnieuw aangesloten** is (bijvoorbeeld tweedehands, of nadat de
leidingen los zijn geweest). Onder **Instellingen → Chill** brengt een knop je er ook naartoe.

- **Al aangesloten en werkte** (ongeveer 2 minuten): een korte checklist: kranen open, inlaat op de
  aanvoer en uitlaat op de retour, waterdruk op peil, waterbak op zijn plek en leeg.
- **Nieuw of opnieuw aangesloten** (10 tot 15 minuten): eerst een checklist (leidingen vast, kranen open, geen lekkage,
  inlaat op de aanvoer en uitlaat op de retour, installatie bijgevuld, waterbak op zijn plek). Daarna **ontluchten**: OpenQuatt gaat in servicemodus (de warmtepompen stoppen) en draait zijn eigen **Ontluchten**
  (5 minuten pompen). De Chill staat ondertussen uit, met compressor en eigen pomp uit; de klep aan de
  waterkant is de eerste 2 minuten dicht en daarna open, zodat het water de lucht uit de Chill duwt. Dit
  duurt met het stoppen van de warmtepompen ongeveer 10 minuten; het huis verwarmt zo lang niet en een
  melding *te lage flow* tijdens het starten is normaal. Na afloop gaat OpenQuatt vanzelf terug naar
  automatisch. Een Chill heeft geen eigen ontluchter: het water duwt de lucht naar de rest van de
  installatie. Ontlucht daarom waar dat kan het hoogste punt, bijvoorbeeld een radiator op de bovenste
  verdieping, want daar verzamelt de lucht zich. Controleer daarna de waterdruk en vul zo nodig bij;
  **Nog een keer ontluchten** herhaalt het.

Daarna volgt bij beide routes de **doorstroomtest**. De Chill-controller zet de Chill uit, wacht tot de
compressor stilstaat en laat de pomp van de Chill 60 seconden draaien met de compressor gegarandeerd uit.
De controller beoordeelt zelf of er water door de Chill stroomt en meldt het resultaat; tijdens de test zie
je het pomptoerental, de doorstroming en water in/uit. Mislukt de test (geen doorstroming, de pomp draait
niet of de test is afgebroken), dan zie je de reden en test je opnieuw nadat je het hebt opgelost. Een
Chill-controller die de test nog niet kent, meldt dat; werk dan eerst OpenChill bij.

Pas als alle punten zijn afgevinkt en de doorstroomtest is geslaagd, zet **In bedrijf stellen** de Chill
vrij voor OpenQuatt. Tot die tijd houdt OpenQuatt hem uit; de blokkade heet dan **niet in bedrijf gesteld**.

Met **Inbedrijfstelling opnieuw doen** (onder **Instellingen → Chill**) loop je de stappen opnieuw door,
bijvoorbeeld na werk aan de leidingen. De Chill stopt dan tot je klaar bent. Een Chill die al gekoppeld
was voordat de inbedrijfstelling bestond, geldt als in bedrijf gesteld.

### Verbindingsstatus

| Status | Betekenis |
|---|---|
| **Verbonden** | OpenQuatt ontvangt actuele, geverifieerde status van de controller. |
| **Verbinden…** | De controller is gevonden en de koppelcode klopt; de verbinding wordt opgebouwd. |
| **Koppelcode onjuist** | OpenQuatt hoort de controller, maar de berichten kloppen niet met de koppelcode. Voer de code opnieuw in bij de Chill. |
| **Geen verbinding** | OpenQuatt hoort de controller niet (meer). Controleer of hij aan staat en op hetzelfde netwerk zit. |
| **Uitgeschakeld** | **Chill-ondersteuning** staat uit. |

Valt de verbinding weg, dan telt die Chill na 15 seconden niet meer mee en stuurt OpenQuatt hem niet
meer aan. De controller schakelt zichzelf uit als hij 30 seconden geen geldige opdracht ontvangt.

## De Chill-tab

Zodra er minstens één Chill is ingeschakeld, verschijnt bovenin een **Chill**-tab. Elke Chill heeft
daar een eigen kaart. Die staat standaard **ingeklapt**, zodat ook meerdere Chills overzichtelijk
blijven. Naast de naam staat wat de Chill doet (*Verwarmen*, *Koelen*, de blokkade of *Storing*), en
daaronder de snelle bediening:

- **Aan/Uit**: uit zet deze Chill handmatig uit, aan zet hem op **Koelen** of **Verwarmen**, nooit op
  **Auto**, want daarin kan de Chill lang stilstaan (Auto zet je zelf). Aan kiest wat je dit seizoen
  het laatst koos, zolang OpenQuatt dat nu toelaat: niet verwarmen terwijl OpenQuatt koelt, en niet
  koelen terwijl het huis verwarmt of om warmte vraagt. Mag die keuze nu niet, of is er geen keuze uit
  dit seizoen, dan kiest aan wat wel mag; mag allebei, dan de modus van het seizoen, en verwarmen als
  er nog geen seizoen is. Het seizoen is waar het huis zelf het laatst om vroeg: warmte, of koeling
  die OpenQuatt mag geven (de hulp van de warmtepomp voor een Chill telt niet mee). Krijgt het huis
  een etmaal lang geen warmte, omdat verwarmen of OpenQuatt uit staat of omdat het zomer is, dan is
  het seizoen koelen. Dat etmaal begint opnieuw na een herstart en zolang de bron voor verwarmen
  ongeldig is terwijl OpenQuatt aan staat. Het seizoen zelf blijft staan tijdens rust en na een herstart. Een
  nieuw seizoen wist de vorige keuze, dus verwarmen van vorige winter komt in de zomer niet terug. De
  aan/uit-knop op de OpenChill-printplaat doet hetzelfde: elke druk zet de Chill aan of uit, en wat
  je het laatst doet, op de knop of in OpenQuatt, telt. OpenQuatt stuurt de controller mee of de
  Chill aan of uit staat, zodat het bordje bij een druk meteen laat horen en zien wat er gebeurt. OpenQuatt onthoudt de keuze zelf, ook als je
  de pagina opnieuw opent;
- **Auto / Koelen / Verwarmen**: in **Auto** mag de Chill koelen op zijn eigen thermostaat
  zodra de warmtepomp kan meekoelen (koelen staat aan in OpenQuatt en het dauwpunt is bekend) en
  het huis niet om warmte vraagt. Verwarmen doet hij in Auto alleen als het huis om warmte vraagt,
  OpenQuatt verwarmt en *Verwarmen-assist* aan staat. **Koelen** en **Verwarmen** forceren die modus, ook zonder hulp
  van de warmtepomp, maar de veiligheidsregels blijven gelden: nooit koelen terwijl het huis
  verwarmt (en andersom), en binnen de watergrenzen;
- één slider **Doeltemperatuur** (16–31 °C): de gewenste kamertemperatuur, voor koelen en verwarmen.
  Rechts boven de slider staat wat de Chill nu in de ruimte meet (**Ruimte nu**).

Met de [OpenQuatt Cloud](cloud.md#chill-bedienen-vanuit-de-app) bedien je de Chill ook vanuit de app: aan en uit,
Auto, Koelen of Verwarmen en de doeltemperatuur. Dat staat uit tot je het in de web-app toestaat.

Zolang de inbedrijfstelling niet is afgerond, staan de vragen daarvan op de plek van de bediening.
Klik op de naam om de kaart uit te klappen:

- dezelfde tekening als bij de warmtepompen: compressor, vierwegklep, expansieventiel (EEV),
  de waterkant en de luchtspiraal met ventilator, met de echte meetwaarden op hun plek (water in en uit,
  pomp, pers- en zuiggas, aanzuigdruk, luchtspiraal, ruimte, ventilator en EEV-opening). Verwarmt de
  Chill, dan verdampt hij aan de waterkant: de tekening draait de kringloop dan om, zoals bij een
  warmtepomp die koelt. De kleuren van water in en uit volgen de gemeten temperaturen (warm rood, koud
  blauw): bij verwarmen komt het water warm binnen en gaat het kouder weg, bij koelen andersom. Onderin staan modus, ruimte met luchtvochtigheid, ventilator en het
  temperatuurverschil over het water. Daaronder de status: water-uit, flow (geen flow is normaal zolang
  de Chill uit staat), of de compressor draait, storing, **waterbak** (in orde, halfvol, vol, ontbreekt),
  de ventilator, de controller (versie, een link naar zijn pagina en **Update beschikbaar** als de
  controller nieuwere firmware heeft gevonden; bijwerken doe je op de pagina van de controller) en het commando dat OpenQuatt
  stuurt, met de reden als iets geblokkeerd is (*storing*, *water te warm*, *water te koud*,
  *geen watertemp*, *niet in bedrijf gesteld*);
- ernaast wat de gekozen modus betekent en de **Ventilatorstand Laag / Normaal / Hoog**: OpenQuatt
  stuurt deze stand mee zodra de Chill aan gaat.

Bovenaan staat in één zin wat de volgende stap is, bijvoorbeeld "Wacht op verbinding met de Chill(s)".
Een volle of ontbrekende waterbak zie je ook als rode melding naast de naam.

### Als er iets mis is

Heeft een Chill een probleem, dan staat op zijn kaart, ook als die ingeklapt is, wat er aan de hand
is, sinds wanneer en wat je kunt doen. Een link brengt je naar de pagina van de controller.

| Melding | Wat je kunt doen |
|---|---|
| **Geen contact met de Chill-controller** | Controleer of de Chill en de controller stroom hebben en of de controller op je wifi zit. |
| **De koppeling klopt niet meer** | Koppel de Chill opnieuw onder **Instellingen → Chill**, met de koppelcode van de controllerpagina. |
| **De controller krijgt geen antwoord van de Chill** | Controleer de kabel tussen controller en Chill (B / A / G / 12V) en haal 30 seconden de stroom van de Chill. |
| **De Chill meldt een storing** | Kijk op de controllerpagina bij *Laatste stop* wat het board meldt en haal 30 seconden de stroom van de Chill. Komt de storing terug, doe dan de doorstroomtest en controleer de waterbak. |
| **De Chill heeft zichzelf vergrendeld** | Na herhaalde vorstbeveiliging. Zet eerst de pompsnelheid op de controllerpagina hoger en controleer of de inlaat op de aanvoer zit. Haal daarna 30 seconden de stroom van de Chill; alleen dat haalt het board van het slot. |
| **Vorstbeveiliging bij verwarmen** | Niets. De Chill start vanzelf weer zodra hij 3 minuten heeft stilgestaan en de waterkant warm is. Duurt het langer dan 15 minuten, dan warmt de waterkant niet op: controleer de flow (pompsnelheid, inlaat op de aanvoer, doorstroomtest). Haal de stroom er dan niet af, want dan start de Chill meteen weer met een koude waterkant. |
| **Herhaalde vorstbeveiliging** | De Chill blijft uit tot 30 minuten na de eerste keer; de melding noemt het tijdstip. Zet de pompsnelheid op de controllerpagina hoger en controleer of de inlaat op de aanvoer zit. |
| **De Chill wacht op een beveiliging** | Dit is geen storing: de Chill staat aan, maar het board start nog niet, vaak door te weinig flow. Duurt het langer dan 15 minuten, doe dan de doorstroomtest en zet de pompsnelheid hoger. Helpt dat niet, haal dan 30 seconden de stroom van de Chill. |

De reden komt van de controller, vanaf OpenChill 0.4.8. Een oudere controller meldt alleen dat er een
storing is. Dan staan er algemene stappen. Geeft een nieuwere controller een reden die deze versie van
OpenQuatt nog niet kent, dan staat er dat je OpenQuatt kunt bijwerken.

Lijkt de Chill omgekeerd aangesloten, dan staat naast de naam **Aansluiting omgedraaid?** en in de
status de uitleg. OpenQuatt kijkt daarvoor naar het water dat de Chill binnenkomt, terwijl zijn eigen
pomp rondpompt, er minstens 2 K verschil zit tussen aanvoer en retour (de retour is het water dat de
eerste warmtepomp binnenkomt) en het water al een minuut door de Chill stroomt. Volgt het water bij de
inlaat de retour in plaats van de aanvoer, en blijft dat zo, dan verschijnt de melding na 10 minuten.
Na het omwisselen verdwijnt ze na 10 minuten met water dat de aanvoer volgt. Het is alleen een melding:
de regeling gebruikt hem niet. De tab verdwijnt vanzelf
weer wanneer er geen Chill meer is ingeschakeld.

Staat de [OpenQuatt Cloud](cloud.md) aan, dan komen deze problemen ook als melding in de app en op het
webpaneel, net als een volle of ontbrekende waterbak en een omgedraaide aansluiting. De meeste geven een
pushmelding. Alleen een korte vorstbeveiliging, een lange wachttijd op een beveiliging en een omgedraaide
aansluiting staan er zonder pushmelding. Een probleem gaat mee als het aanhoudt: na 5 minuten zonder
contact, met een koppeling die niet klopt of zonder waterbak, en anders na 30 seconden. De waterbak even
legen geeft dus geen melding; vergeet je hem terug te zetten, dan krijg je een waarschuwing. Geeft een oudere controller geen reden door, dan
gaat een storing pas na 5 minuten mee. Een Chill die uit staat of nog niet in bedrijf is gesteld, geeft
geen meldingen.

### Op het Overzicht

Is er een Chill ingeschakeld, dan staat in het blok **Status** op het Overzicht een regel **Chill**:
welke Chill verwarmt of koelt (of *Uit*), bij één actieve Chill de ruimtetemperatuur en het doel, en
waarom de warmtepomp draait:

- *Warmtepomp draait alleen voor de Chill*: het huis vraagt zelf niets, de warmtepomp houdt alleen de
  kring op temperatuur voor de Chill. In de regel boven de warmtepompen staat dan bijvoorbeeld
  *HP1 verwarmt voor de Chill*;
- *Draait mee met de warmtepomp*: de warmtepomp verwarmt of koelt voor het huis en de Chill doet mee.

In Home Assistant heet deze status **Chill warmtepomphulp** (*geen*, *alleen chill*, *met huis*). Het
is alleen een melding: de regeling gebruikt hem niet.

### Home Assistant en Homey

Elke Chill heeft eigen entiteiten, zodat je hem ook vanuit Home Assistant of Homey kunt volgen en
bedienen: **Chill N handmatige modus** (auto, uit, koelen, verwarmen), **Chill N doeltemperatuur**,
**Chill N ventilatorstand**, en als metingen **Chill N ruimte (gemeten)**, **Chill N luchtvochtigheid**,
water in en uit, **Chill N commando**, **Chill N draait**, **Chill N storing**, **Chill N waterbak** en
**Chill N aansluiting omgedraaid**.
De metingen uit de Chill zijn alleen bekend zolang OpenQuatt verbinding met hem heeft.

In Home Assistant staan alle Chill-entiteiten standaard uit, ook als je een Chill hebt: de meeste
installaties hebben er geen. Schakel de entiteiten die je wilt gebruiken zelf in op de apparaatpagina
van OpenQuatt in Home Assistant. Entiteiten die Home Assistant al kende, houden hun stand. De web-app
en Homey hebben deze stap niet nodig.

## Samenwerking met de warmtepomp

Omdat de Chill en de warmtepomp dezelfde kring gebruiken, bewaakt OpenQuatt dat er nooit tegelijk
wordt verwarmd en gekoeld en dat de watertemperatuur binnen de ingestelde grenzen blijft. Verliest
OpenQuatt het contact met een Chill, dan valt die voor de regeling weg.

### Koelen: de warmtepomp voert de warmte af

Een koelende Chill warmt de cv-kring op. Daarom werkt het zo:

1. De Chill koelt op zijn eigen kamerthermostaat. Zodra zijn compressor draait, meldt de
   controller dat aan OpenQuatt.
2. OpenQuatt maakt daar een koelvraag van voor de warmtepomp. Die gaat koelen via de normale
   koelregeling, met alle bestaande beveiligingen: koelen moet aan staan, de dauwpuntbewaking en
   de minimale aanvoertemperatuur blijven gelden, net als de flowbewaking en de minimale looptijden.
   Is de kamer van OpenQuatt zelf niet te warm, dan koelt de warmtepomp op een lage stand: genoeg om
   de warmte van de Chill af te voeren, zonder het huis flink af te koelen.
3. Is de kamer van de Chill op temperatuur, dan stopt zijn compressor. OpenQuatt houdt de koelvraag
   nog 3 minuten vast, zodat de warmtepomp niet bij elke korte pauze van de Chill start en stopt.
4. Stopt de Chill omdat het water te warm werd terwijl hij koelde, dan blijft de koelvraag staan: de
   warmtepomp koelt de kring terug, waarna de Chill weer start. Is de kring warm om een andere reden
   (bijvoorbeeld net na het verwarmen), dan vraagt de Chill geen koeling aan.

Het koele water loopt dan ook door de rest van de cv-installatie.

Verwarmen van het huis gaat altijd voor. De koelvraag van een Chill vervalt meteen:

- als het huis om warmte vraagt en verwarmen aan staat. Een warmtevraag die OpenQuatt toch niet
  uitvoert, bijvoorbeeld 's zomers met verwarmen uit, houdt koelen niet tegen;
- als verwarmen aan staat en de kamer van OpenQuatt meer dan 0,5 °C onder de doeltemperatuur zakt. De koelvraag komt pas
  terug als de kamer weer op temperatuur is. Tijdens koelen berekent OpenQuatt geen warmtevraag,
  dus deze controle zorgt dat verwarmen het daarna weer kan overnemen. In Auto koelt de Chill dan
  ook niet;
- als Chill-ondersteuning uit staat, of als de warmtepomp niet mag koelen: koelen uit, geen dauwpunt,
  of geen kamertemperatuur bekend (behalve als koelen in OpenQuatt de kamer niet nodig heeft). Bovenaan de Chill-tab
zie je wat er gebeurt: *warmtepomp start koeling*, *warmtepomp koelt mee*, *huis te koud,
warmtepomp koelt niet mee* of *warmtepomp kan niet meekoelen*.

### Verwarmen: de warmtepomp houdt de kring warm

Een verwarmende Chill haalt warmte uit de cv-kring. Zolang er een Chill op verwarmen staat, houdt de
warmtepomp de kring daarom op temperatuur:

1. Zakt de aanvoer naar 21 °C of lager, dan start de ondersteuning. Vraagt het huis zelf ook om
   warmte, dan start die al bij 26 °C.
2. De warmtepomp levert dan wat de Chill uit de kring haalt (een vaste schatting per Chill waarvan de
   compressor draait), plus een correctie die de aanvoer rond 24 °C houdt. Is alleen de Chill aan het
   woord, dan draait één warmtepomp op minimaal de laagste stand. OpenQuatt kiest de stand met
   hetzelfde prestatiemodel als Power House, zowel bij Power House als bij de stooklijn.
3. Boven 29 °C stopt de ondersteuning. Ze start pas weer als de aanvoer opnieuw is gezakt. Zo pendelt
   de warmtepomp niet bij elke korte pauze van de Chill.
4. Vraagt het huis zelf warmte en draait de warmtepomp daarvoor al, dan houdt de gewone regeling de
   kring warm en doet de ondersteuning niets extra.

De band ligt bewust dicht bij kamertemperatuur: warm genoeg voor de Chill, en koel genoeg dat de
radiatoren of vloerverwarming het huis nauwelijks extra verwarmen.

"Aanvoer" is hier de aanvoertemperatuur van OpenQuatt zolang de eigen pomp water rondpompt. Staat
die stil (CM0), dan meet die sensor stilstaand water en ziet hij niet dat de Chill de kring afkoelt.
Dan kijkt de ondersteuning naar het water dat een verwarmende Chill binnenkomt (de koudste, bij
meerdere Chills), zodra de flow door die Chill een minuut stabiel is. Een Chill met een storing, of
die ontlucht of koelt, telt daarbij niet mee. Op die meting geldt alleen de start bij 21 °C, niet de
start bij 26 °C met warmtevraag van het huis: die rekent op de paar graden die de warmtepomp aan de
aanvoer toevoegt. Zonder zo'n meting geldt de aanvoersensor zoals hij meet, en zonder
aanvoertemperatuur van OpenQuatt draait de ondersteuning niet.

De ondersteuning gebruikt de normale verwarmingsregeling, met alle bestaande beveiligingen:
verwarmen moet aan staan, en de flowbewaking, watergrenzen, koude start, vorstbeveiliging en
minimale looptijden en stilstandtijden blijven gelden. De **cv-ketel springt nooit bij voor een
Chill**: die volgt alleen de warmtevraag van het huis. Een run die de warmtepomp alleen voor een Chill
maakt, telt Power House niet als run van het huis: de run-verlenging en de comfortstop reageren er niet
op. Vraagt het huis zelf om warmte, dan neemt Power House de warmtepomp gewoon over.

De ondersteuning vervalt meteen als Chill-ondersteuning uit staat, verwarmen of OpenQuatt uit staat,
de Chill een storing meldt of geen verbinding meer heeft, er geen Chill meer op verwarmen staat, of
geen warmtepomp beschikbaar is. Ze start niet zolang het huis wil koelen, en wacht na koelen 10
minuten. Andersom wacht de koelvraag van een Chill 10 minuten nadat de warmtepomp voor een
verwarmende Chill heeft verwarmd. Zo wisselen verwarmen en koelen elkaar niet af. Koel- en verwarmondersteuning sluiten
elkaar uit: wie eerst draait, houdt de kring tot die klaar is. Staat de maximale watertemperatuur
laag ingesteld, dan schuift de band mee en blijft hij er minstens 3 °C onder. Bovenaan de Chill-tab zie je wat er gebeurt: *warmtepomp start verwarming*, *warmtepomp
verwarmt mee* of *warmtepomp kan niet meeverwarmen*.

### Veiligheid ligt bij de Chill zelf

Het control board van de Chill bewaakt zijn eigen koelcircuit: compressortijden, hoge en lage druk,
persgastemperatuur, antivries, de flowschakelaar, de pomp, de waterbak en de watertemperatuur. OpenQuatt
bepaalt alleen wanneer de Chill mag draaien en houdt toezicht. Een storing van het board (ook een
vergrendelde herhaalfout) zet de Chill in OpenQuatt op *storing*, en dan blijft hij uit.

## Technische naslag: het koppelprotocol

Deze sectie is bedoeld voor wie een eigen Chill-controller bouwt. OpenQuatt en de controller praten
via UDP op het lokale netwerk (poort `18530`). Het protocol draagt alleen het abstracte contract
(modus, doeltemperatuur en status), niets over de interne aansturing van de Chill.

- **Status** (controller → broadcast, elke 2 seconden): modus, flow, storing, water-uit, de
  condensaatwaterbak (onbekend / in orde / halfvol / vol / ontbreekt), of de compressor draait, naam en
  firmwareversie. Dit
  bericht maakt de controller ook vindbaar.
- **Commando** (OpenQuatt → controller, elke 2 seconden): modus, inschakelen en doeltemperatuur,
  gericht aan het controller-id (het MAC-adres van de controller).
- **Meetwaarden** (controller → broadcast, zolang OpenQuatt hem aanstuurt): alleen voor weergave,
  zoals temperaturen, toerentallen, de stand van doorstroomtest en ontluchten, en waarom de Chill uit
  staat of wacht, met hoe lang dat al duurt. Nieuwe velden komen achteraan; een ontvanger slaat velden
  over die hij niet kent.
- **Authenticatie:** elk bericht draagt een SipHash-2-4-handtekening met een sleutel die beide kanten
  uit de koppelcode afleiden. OpenQuatt bewaart alleen die afgeleide sleutel, nooit de code zelf.
- **Tegen afspelen:** elke kant start per opstart een sessie. Een nieuwe sessie van de andere kant telt
  pas mee nadat die een verse challenge heeft teruggestuurd; daarna moeten de volgnummers oplopen.
  Opgenomen berichten van een eerdere sessie worden zo nooit meer geaccepteerd.
- **Fail-safe aan de controllerkant:** zonder geldig commando gedurende 30 seconden valt de
  controller terug naar uit. Bij ontkoppelen stuurt OpenQuatt eerst nog een laatste "uit".
- **Geen geldige watertemperatuur:** is er geen bruikbare watertemperatuur (geen water-uit van een
  doorstroomde Chill en geen aanvoertemperatuur van OpenQuatt), dan stuurt OpenQuatt de Chill niet
  aan, omdat de watergrenzen dan niet te controleren zijn.

Het volledige frameformaat staat in
[`oq_chill_link_logic.h`](https://github.com/OpenQuatt/OpenQuatt/blob/main/openquatt/includes/control/oq_chill_link_logic.h);
de controllerkant daarvan (`controller_receive`, `controller_build_status`,
`controller_effective_command`) kun je direct gebruiken. Met
`python3 scripts/chill_link_sim.py --code <koppelcode>` draai je een gesimuleerde controller om
OpenQuatt zonder Chill-hardware te testen.
