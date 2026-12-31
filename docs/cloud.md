# OpenQuatt Cloud

Met OpenQuatt Cloud volg je je warmtepomp in de OpenQuatt-app en op [cloud.openquatt.nl](https://cloud.openquatt.nl), ook als je niet thuis bent. De cloud staat standaard uit. Je zet hem zelf aan in de web-app van je controller.

De regeling blijft op de controller. Valt de cloud of je internet weg, dan merkt je warmtepomp daar niets van. Je kijkt mee; de temperatuur in huis regel je zoals je gewend bent. Alleen een [Chill](#chill-bedienen-vanuit-de-app) kun je vanuit de app bedienen, als je dat zelf aanzet.

OpenQuatt Cloud wordt gehost en gesponsord door [Ploi Cloud](https://ploi.cloud).

> [!NOTE]
> OpenQuatt Cloud is in ontwikkeling. Status, historie en meldingen werken. De OpenQuatt-app staat in de [App Store](https://apps.apple.com/nl/app/openquatt/id6845551711) voor iPhone en in [Google Play](https://play.google.com/store/apps/details?id=nl.openquatt.app) voor Android. Het webpaneel op [cloud.openquatt.nl](https://cloud.openquatt.nl/paneel) is ook te gebruiken.

## Wat je nodig hebt

- Een OpenQuatt-firmware met cloudondersteuning.
- Internet op de controller. Hij maakt zelf een versleutelde verbinding met `cloud.openquatt.nl`; je hoeft niets open te zetten in je router.
- Een account. Maak er een aan op [cloud.openquatt.nl/registreren](https://cloud.openquatt.nl/registreren) of in de app.
- De web-app van je controller, geopend op je eigen netwerk.

## Aanzetten en koppelen

1. Open de web-app via het IP-adres van de controller of via `openquatt.local`.
2. Ga naar **Instellingen → Toegang & Cloud → OpenQuatt Cloud** en kies **Cloud aanzetten**. De status gaat via `Aanzetten...` naar `Verbonden`.
3. Kies **Koppelcode tonen**. Je krijgt een code zoals `AB23-CD45`, ook als QR-code. De code is 10 minuten geldig en werkt één keer.
4. Koppel de controller aan je account:
   - in de app: **Woning toevoegen**, en dan **Code scannen** of **Code handmatig invoeren**;
   - op het webpaneel: **Koppelen**, en vul de code in.
5. Geef de woning een naam. Binnen een halve minuut verschijnt de status.

> [!IMPORTANT]
> Zet een wachtwoord op de web-app, onder [Toegang en beveiliging](web-app/instellingen.md#toegang-en-beveiliging). Zonder wachtwoord kan iedereen in je netwerk een koppelcode opvragen en je controller aan een eigen account koppelen.

Instellen kan alleen als je de web-app opent via het IP-adres, `openquatt.local` of een naam zonder punt. Via een eigen domeinnaam of een reverse proxy kan het niet. Zo kan een andere website je controller niet stiekem aanzetten of een code uitlezen.

Koppel je met een geldige code, dan gaat de controller naar het account van wie de code invoert, ook als hij al aan een ander account hing. Dat is handig als je je huis verkoopt. De controller krijgt bij elk koppelen een nieuw geheim, zodat een vorige eigenaar er daarna niets meer mee kan.

## Wat je ziet

- **Status**: modus, vermogen, temperaturen, flow, COP en per warmtepomp of hij draait of ontdooit. Met een Chill ook hoe het met elke Chill gaat. De status ververst elke 30 seconden, en elke 5 seconden zolang iemand de app of het webpaneel open heeft.
- **Energie**: per uur voor vandaag vanaf middernacht en per dag voor deze week vanaf maandag, zoals de dag en de week in de web-app, met warmte, stroom en COP. De cloud vraagt dit op het moment zelf op bij je controller.
- **Meldingen**: dezelfde actuele meldingen als in de [web-app](web-app.md#hoofdschermen), bij een Duo met de warmtepomp erbij, en opgeloste meldingen van de afgelopen 90 dagen. Ook problemen met een [Chill](chill.md#als-er-iets-mis-is) staan erbij, zoals geen contact, een storing of een volle waterbak. Bij een kritieke melding stuurt de app een pushmelding, en ook als de waterbak van een Chill langer dan 5 minuten weg is; hooguit één per melding per 10 minuten.
- **Leren**: staat [passief leren](web-app/leren.md) aan, dan zie je in de app de dagmetingen, de ingestelde en de geleerde woninglijn en de leerstatus, zoals onder Leren in de web-app. Alleen kijken: een woninglijn overnemen of het leren wissen doe je in de web-app.
- **Online of offline**: hoort de cloud 2 minuten niets van de controller, dan staat de woning op offline.

Het technische schema toont per warmtepomp dezelfde flow als de lokale web-app. Twee V1-buitenunits delen één systeemflow. Tel die waarden dus niet bij elkaar op.

Heb je meer woningen met elk een eigen controller, dan wissel je linksboven in de app of rechtsboven op het webpaneel.

## Chill bedienen vanuit de app

Heb je een [Chill](chill.md), dan kun je hem in de app aan- en uitzetten, op automatisch, koelen of verwarmen zetten en de doeltemperatuur kiezen (16–31 °C). Dat staat standaard uit.

1. Open de web-app op je eigen netwerk en ga naar **Instellingen → Toegang & Cloud → OpenQuatt Cloud**.
2. Kies bij **Besturing op afstand** voor **Toestaan**. De regel staat er alleen als de cloud aan staat en er een Chill is ingesteld.
3. Wil je dat een huisgenoot de Chill ook kan bedienen, tik dan in de app onder **Apparaat** op je woning, open **Personen** en zet die persoon aan bij **Mag de Chill bedienen**. Zonder die schakelaar kijkt iemand alleen mee.

Tik je iets aan in de app, dan haalt de controller dat op bij zijn volgende check-in, meestal binnen 5 seconden. De app laat zien of het gelukt is. Aan doet hetzelfde als **Aan** in de web-app en de knop op de Chill, en wat je het laatst doet, telt. De beveiligingen van OpenQuatt blijven gelden: de Chill koelt nooit terwijl het huis verwarmt (en andersom) en blijft binnen de watergrenzen.

Zet je **Besturing op afstand** uit, dan voert de controller meteen geen enkele opdracht meer uit. Zet je de cloud uit, dan gaat de schakelaar ook uit.

## Wat er naar de cloud gaat

| Wanneer | Wat |
|---|---|
| Bij aanzetten | De firmwareversie en het hardwareprofiel. |
| Elke 30 seconden (elke 5 seconden als iemand kijkt) | De status: modus, kamertemperatuur en setpoint, buiten-, aanvoer- en retourtemperatuur, flow, elektrisch en thermisch vermogen, COP, of de cv-ketel en de stille modus aan staan, het aanvoerdoel en het gevraagde vermogen. Per warmtepomp of hij draait, de compressorfrequentie, ontdooien, het vermogen en de meetwaarden uit het technische schema in de web-app: water in en uit, flow, buitentemperatuur, ventilatortoerental, drukken en temperaturen van het koudemiddel, expansieventiel, 4-wegklep en carter- en bodemplaatverwarming. En de installatie: Single of Duo, of er een cv-ketel is aangesloten en hoe, of koelen aan staat, de regelstrategie, wifi of ethernet en de wifisignaalsterkte. Met een [Chill](chill.md): of Chill-ondersteuning aan staat, waarom de warmtepomp draait (alleen voor de Chill of voor het huis), en per gekoppelde Chill de naam die je hem gaf, of hij aan staat en verbonden is, of hij koelt, verwarmt of uit staat, de ingestelde modus, doeltemperatuur en ventilatorstand, de ruimtetemperatuur en luchtvochtigheid, het water in en uit, flow, storing, waterbak, of hij omgekeerd lijkt aangesloten, wat **Aan** nu zou kiezen en waarom OpenQuatt hem eventueel tegenhoudt. Ook of **Besturing op afstand** aan staat. |
| Bij elke check-in | Welke meldingen actief zijn, en welke er sinds de vorige check-in begonnen of verdwenen: de code, de ernst en de warmtepomp of Chill, of de installatie als geheel (zoals lage flow of een PT1000-leesprobleem). Een nieuwe melding gaat binnen een paar seconden mee. |
| Nadat je een Chill in de app bedient | Of de controller de opdracht uitvoerde of weigerde, en waarom. |
| Alleen als je erom vraagt | De energiehistorie van de dag of de week. De cloud geeft die door aan de app en houdt hem hooguit een minuut vast. |
| Met passief leren aan: na het opstarten, bij een nieuwe dagmeting of woninglijn, en verder elk uur (elke 10 minuten als iemand kijkt) | Wat [Leren](web-app/leren.md) toont: per meetdag de buitentemperatuur, kamertemperatuur en setpoint en de warmtevraag met de meetkwaliteit, de ingestelde en de geleerde woninglijn, en de leerstatus. Zet je passief leren uit, dan meldt de controller dat en wist de cloud deze gegevens. |

Je overige instellingen, je wifinaam en -wachtwoord, je lokale IP-adres, je tarieven en de logboeken van de controller gaan niet naar de cloud.

De cloud bewaart je account en je gekoppelde controllers met hun laatste status en leergegevens. Opgeloste meldingen en opdrachten voor een Chill bewaart hij 90 dagen. De historie blijft op je controller. Zie de [privacyverklaring](https://cloud.openquatt.nl/privacy) voor alles wat de cloud bewaart en hoe lang.

## Veiligheid

- De verbinding is versleuteld met HTTPS, en de controller controleert het certificaat van de cloud.
- De controller maakt zelf verbinding. De cloud kan je netwerk niet in.
- Elke controller heeft eigen inloggegevens. De cloud bewaart het geheim alleen als hash.
- De controller voert vanuit de cloud alleen drie dingen uit: de historie sturen, een nieuw geheim opslaan en, als jij **Besturing op afstand** hebt aangezet, de modus en doeltemperatuur van een Chill instellen. Al het andere weigert hij.
- **Besturing op afstand** zet je alleen lokaal aan, in de web-app van de controller. De cloud kan die schakelaar niet omzetten. De controller controleert zelf elke opdracht: een onbekende Chill, een temperatuur buiten 16–31 °C of een verlopen opdracht weigert hij.
- Het geheim staat in het geheugen van de controller. Wie fysiek bij de controller kan, kan namens die controller een status sturen, maar niets bedienen.

## Ontkoppelen en uitzetten

- **Ontkoppelen** in de app of op het webpaneel haalt de woning van je account. De cloud blijft aan op de controller, en je kunt hem opnieuw koppelen met een nieuwe code.
- **Cloud uitzetten** in de web-app: de controller meldt zich af en wist zijn inloggegevens. De cloud verwijdert de controller met zijn status en meldingen. Zet je de cloud later weer aan, dan meldt de controller zich opnieuw aan en koppel je hem opnieuw.
- Je **account verwijderen** kan in de app en op het webpaneel, onder Account.

Was de cloud niet bereikbaar toen je hem uitzette, dan is hij alleen op de controller uit. Ontkoppel de woning dan zo nodig nog in de app of op het webpaneel.

## Als het niet werkt

| Wat je ziet | Wat je kunt doen |
|---|---|
| Melding dat je de web-app via het IP-adres of `openquatt.local` moet openen | Open de web-app zo, niet via een eigen domeinnaam of reverse proxy. |
| `De cloud is niet bereikbaar` | Controleer of de controller internet heeft. De controller probeert het zelf opnieuw, eerst na enkele seconden en daarna steeds iets later, tot hooguit 5 minuten. |
| `Wacht tot de klok gesynchroniseerd is` | Net na een herstart heeft de controller de tijd nog niet. Dat lost zichzelf op zodra hij online is. |
| `Wacht tot de update of het onderhoud klaar is` | Tijdens een update staat de cloud even stil. Daarna gaat hij vanzelf verder. |
| De code werkt niet in de app | Een code is 10 minuten geldig en werkt één keer. Kies **Nieuwe code** en probeer het opnieuw. |
| De app zegt dat bedienen op afstand uit staat | Zet **Besturing op afstand** aan in de web-app van je controller, onder OpenQuatt Cloud. |
| De woning staat op offline | De controller heeft 2 minuten niets gestuurd. Kijk in de web-app of de cloud op `Verbonden` staat. |
| De energiehistorie laadt niet | De cloud wacht tot de volgende check-in van de controller, hooguit 45 seconden. Probeer het even later opnieuw, zeker net na een herstart. |

## Verder lezen

- [Instellingen aanpassen](web-app/instellingen.md#toegang-cloud)
- [Gegevens delen en privacy](web-app/privacy.md)
- [Privacyverklaring van OpenQuatt Cloud](https://cloud.openquatt.nl/privacy)
