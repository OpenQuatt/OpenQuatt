# Tariefgestuurde bronkeuze

Power House kan op verzoek een bronadvies tonen op basis van handmatig ingevoerde contracttarieven. De inschatting gebruikt de door Power House gekozen combinatie zodra die de actuele warmtevraag kan dekken en het ingestelde ketelvermogen ook voldoende is. De C++-uitkomst gaat uitsluitend naar de adviessensor. Automatisch verwarmen op gas en de stand **Alleen cv-ketel** vragen een aparte overstaproute in de hoofdregeling.

## Welk bedrag telt mee?

Vergelijk de kosten van een kWh geleverde warmte. Deel de stroomprijs door de verwachte COP en de gasprijs door de standaardwaarde van 8,79 kWh nuttige ketelwarmte per m³. Bij €1,30/m³ en COP 3 ligt het omslagpunt bij circa €0,44/kWh stroom. De eerste versie gebruikt bij een Duo de verwachte warmte gedeeld door het verwachte elektrische vermogen van de gekozen buitenunitcombinatie. Een toekomstige vergelijking van alle broncombinaties moet ook verschillen in hulpverbruik en opstartgedrag meenemen. Het advies wacht als er geen vergelijkbare schatting is, bijvoorbeeld tijdens defrost of als de buitenunits stilstaan.

Gebruik het marginale contracttarief inclusief btw, energiebelasting en leveranciersopslag. Vaste maandbedragen spelen bij bronkeuze geen rol. Kies de invoer per product. Vast en variabel kunnen met hetzelfde handmatige prijsveld werken. Dubbeltarief vraagt het schema uit het contract. Dynamisch stroom en handmatig gas moeten ook samen kunnen werken.

## Voorkom pendelen tussen bronnen

| Voorwaarde | Waarde in de proef |
|---|---|
| Minimale besparing | Meer dan 1,5 ct/kWh warmte én meer dan 10% van de kosten van de huidige bron |
| Bevestiging | Standaard 7 minuten aaneengesloten met geldige, voldoende frequente metingen, instelbaar van 1 tot 120 minuten |
| Minimale tijd op de adviesbron | Standaard 30 minuten vanaf een advieswijziging, instelbaar van 1 tot 120 minuten |

De huidige adviesbron houdt voorrang binnen de prijsband. Zodra het prijsvoordeel onder de drempel komt, de metingen wegvallen of de evaluatie stopt, begint de bevestiging opnieuw. Bij tijdelijk onbruikbare gegevens zie je een wachtstatus. De marge en minimale duur worden bij herstel nog steeds gerekend vanaf de laatst getoonde adviesbron. Uitschakelen, een ontbrekende ketel of ontbrekende tarieven resetten het advies.

Bij COP 3, €1,30/m³ en 8,79 kWh/m³ begint de proefregel boven circa €0,49/kWh stroom een gasadvies te overwegen. Is gas al het huidige advies, dan begint de proef onder circa €0,40/kWh een warmtepompadvies te overwegen. De grenzen bewegen mee als de verwachte COP verandert. De waarden zijn proefinstellingen. Valideer ze op lange, gemeten reeksen met wisselende prijzen en warmtevraag voordat ze een standaard worden.

## Wat CiC 4.19.0-beta.0 doet

In de lokale controllerbinary (controllerapp 6.17.2) is met een ARM-proef de volgende keten bevestigd.

1. De basisdrempel is `stroomprijs ÷ (gasprijs ÷ 8,79)`. De routine kan een aanvullende waarde bij de stroomprijs optellen en retourneert COP 2 bij een gasprijs van nul. De proef bepaalde de herkomst van de aanvullende waarde niet.
2. Elke buitenunit krijgt haar eigen drempel op basis van de basis-COP, de lagere en hogere hysteresepercentages en haar toestandsvlag. Met de testwaarden COP 3, 7% en 13% kwamen 2,79 en 3,39 uit de routine. In de eerste 21 gesimuleerde seconden gaf de routine nul terug. Dit is een wachttijd van de COP-drempel. De timer bewijst geen minimale ketelduur.
3. Een actieve kandidaatstand onder de drempel van die unit valt af. Bij dezelfde voorspelde COP 3 wees de test een Duo-kandidaat af terwijl Solo op de unit met drempel 2,79 door de COP-toets kwam. Ook de tweede unit kon Solo door de toets zodra haar kandidaat-COP boven 3,39 kwam. Een stilstaande buitenunit wordt niet op haar COP getoetst.

De ARM-proef bevestigt de toelating van kandidaatstanden en de herkomst van de prijsdrempel. De exacte betekenis van de toestandsvlag, standaardpercentages en keteloverdracht vereisen aanvullende fixtures. Volgens Quatt kan de ketel bijspringen als de warmtepomp te weinig vermogen levert. [Uitleg van Quatt Hybrid](https://support.quatt.io/nl/articles/10318410-hoe-werkt-quatt-hybrid)

De beta ontvangt dynamische prijzen via een ingesteld cloud-MQTT-topic en slaat ze op in Redis. Stroom en gas hebben aparte tarieftypes en tijdreeksen. De bestaande Solo/Duo-overstapkosten uit de compressoroptimizer zijn een ander mechanisme.

## Rechtstreeks tarieven ophalen

De optie **Dynamisch (Nederland)** haalt stroomprijzen uit `/price?bzn=NL` van Energy-Charts.info op. OpenQuatt start de HTTPS-taak zodra de gebruiker deze bron kiest en kostenadvies aanstaat. Het apparaat vraagt maximaal 48 uur aan kwartieren op. Het publiceert alleen gecontroleerde vensters en bewaart ook de bekende toekomstige kwartieren in PSRAM. Een nieuwe installatie begint met handmatige tarieven. [Energy-Charts API](https://api.energy-charts.info/)

De opslag begrenst de HTTP-body op 8 KiB en de JSON-arena op 16 KiB, beide in PSRAM. DNS, TLS en HTTP delen een deadline van twaalf seconden. De taak geeft bij iedere uitkomst de gedeelde HTTPS-toegang vrij en respecteert bij een 429 de door de bron opgegeven wachttijd in seconden. Normale verversing gebeurt elk uur. Bij mislukking probeert de firmware het na ten minste tien minuten opnieuw. Het tarief vervalt aan het einde van zijn UTC-kwartier. Ontbrekende kwartieren, een ongeldige klok of een aanzienlijke kloksprong kunnen het advies tijdelijk laten wachten. De firmware haalt na reboot een verse reeks op.

De grafiek leest de contractprijzen via `GET /openquatt/electricity/forecast` uit de lokale cache. De route volgt de webauthenticatie en bedient één aanvraag tegelijk vanuit een aparte kopie in PSRAM. De JSON bevat het begin van de reeks als UTC-epoch en een prijs of `null` per kwartier. Bij een ongeldige klok of uitgeschakeld dynamisch advies is de reeks leeg. Het openen van de grafiek start geen aanvraag aan de prijsbron.

De Nederlandse contractprijs is de marktprijs in €/kWh maal 1,21 plus de door de gebruiker ingevulde heffing en leveranciersopslag per kWh inclusief btw. Stroomprijzen van nul en negatieve prijzen blijven geldig nadat deze omzetting is toegepast. Gas komt uit het handmatige contractveld. Nederlandse prijsdata worden geleverd via Energy-Charts.info (Fraunhofer ISE) en Bundesnetzagentur | SMARD.de onder CC BY 4.0. [Energy-Charts API](https://api.energy-charts.info/) · [SMARD](https://www.smard.de/) · [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)

### Eerdere prijsbronproeven

Een aparte labophaler is beproefd met de openbare [EnergyZero REST API](https://docs.api.energyzero.nl/docs/api/swagger/public/energy-market-service-get-prices/). De API levert expliciete begin- en eindtijden. De proef gebruikte `base_with_vat` voor marktprijzen inclusief btw. Een contractprijs vereist ook de ingestelde heffingen en inkoopvergoeding per product. Neem een leveranciersspecifieke all-in reeks alleen over als die overeenkomt met het contract.

Voor stroom is [Energy-Charts van Fraunhofer ISE](https://api.energy-charts.info/) een lichtere kandidaat. De Nederlandse `/price`-respons voor 2 en 3 december 2026 bevatte 192 kwartieren in 3.593 bytes. Alle 192 kale marktprijzen kwamen na omzetting van EUR/MWh naar €/kWh overeen met EnergyZero. De bronnen geven in dit voorbeeld hetzelfde marktsignaal. De uiteindelijke configuratie hoort de marktbron en omzetting naar contracttarief per energiedrager te kiezen. De [rechtstreekse ENTSO-E API](https://transparencyplatform.zendesk.com/hc/en-us/articles/12845911031188-How-to-get-security-token) vereist een token. Controleren aan de hand van de eigen overeenkomst blijft vooral belangrijk voor gas, waar verschillende [TTF-indices](https://www.eex.com/en/market-data/indices-benchmark/indices) mogelijk zijn.

De ophaaltaak gebruikt dezelfde HTTPS-vrijgave als weer en firmwareupdates. De respons is begrensd op 256 KiB en gaat via een reader met stukken van 512 bytes naar de JSON-parser. De parser houdt alleen de gekozen prijsreeks bij en gebruikt maximaal 128 KiB strikte PSRAM. Een echte dagrespons bevatte 288 kwartierprijzen en was 140.584 bytes. De verwerking behoudt toekomstige prijsvensters. Ieder venster geldt vanaf het begin tot vlak vóór het einde. Een gat geeft geen tarief. Verlopen prijzen worden nooit verlengd na een mislukte download. Gas gebruikt de grenzen uit de API, ook als de gasdag door zomer- of wintertijd 23 of 25 uur duurt.

De labtaak gebruikt een socket-time-out en controleert haar deadline tussen leesoperaties. Voor gebruik in de gewone firmware moet de harde deadline ook begrensd zijn tijdens DNS, TLS en het binnenhalen van HTTP-headers, zodat een trage server de gedeelde HTTPS-vrijgave niet bezet houdt.

OpenQuatt kan later het woningmodel en het tariefvenster combineren om te bepalen of voorverwarmen netto loont. Daar horen een instelbare comfortband, extra warmteverlies en een andere COP bij een verhoogde aanvoertemperatuur bij. De toekomstige prijsvensters kunnen dan direct uit dezelfde tijdreeks komen.

## Aansturing en vrijgave

De gevraagde bronvoorkeuren bepalen later welke combinaties de regelaar overweegt. Alle standen blijven aan dezelfde comfort- en beveiligingsgrenzen gebonden.

| Voorkeur | Normaal verwarmingsbedrijf |
|---|---|
| **Warmtepomp voorrang** | De warmtepomp levert zoveel mogelijk. De ketel mag aanvullen volgens bestaande installatie-instellingen. Dit geeft elektrisch verwarmen voorrang. |
| **Voordeligst** | Vergelijk bruikbare combinaties van Solo, Duo en ketel op kosten per kWh warmte. Neem beschikbare capaciteit, gemeten minimumtijden en de overstapmarge mee. |
| **Alleen cv-ketel** | Gebruik de ketel voor normale ruimteverwarming. Controleer bij het kiezen van deze stand of de ingestelde ketelroute beschikbaar is. Laat vorstbeveiliging voor de buitenunits gelden. |

Voeg een normale ketelroute toe naast de bestaande foutovername. Laat zowel de handmatige stand **Alleen cv-ketel** als een automatisch prijsadvies via die route gaan. De route volgt een begrensd aanvoerdoel uit de actieve verwarmingsstrategie. De huidige foutovername vraagt de ingestelde maximale watertemperatuur en heeft eigen voorwaarden.

1. Ontvang een bronverzoek terwijl er ruimtewarmtevraag is. Controleer ketelaansluiting, verse flow en temperatuur ná de ketel, ketelcapaciteit en beschikbare warmtebronnen. Kies bij een elektrisch aangesloten hulpbron het elektrische kostenmodel voordat prijssturing beschikbaar komt.
2. Laat een lopende defrost aflopen en stop de compressor volgens de bestaande stop- en uitloopregels. Wacht bij een Duo op verse stopfeedback van beide units. Geef de ketel pas vrij als de feedback en hydraulische voorwaarden geldig zijn.
3. Bevestig de nieuwe bron pas na bewezen overname. Bij terugkeer respecteert de regeling de minimumrust van de compressor en de wachttijden van de ketel. Bij OpenTherm zijn CH- en vlamfeedback beschikbaar. Bij R1 is onderstaande fysieke proef nodig omdat een relaisopdracht geen vlamfeedback geeft.
4. Laat vorstbeveiliging, tapwaterprioriteit en harde temperatuur- en flowgrenzen direct ingrijpen waar nodig. Toon in de replay welk tarief, welke COP, welke wachttijd en welke overgang de keuze verklaren.

Virtuele vervolgproeven voor de hoofdregeling omvatten stopfeedback die uitblijft, warmteverlies tijdens tapwater, flowverlies tijdens een overdracht, een ketel die weigert te starten en terugkeer na reboot. Test daarna op de fysieke HCQ met OTB én R1. Meet de overgang, flow, aanvoer, ketelstart, compressorfeedback en minimumtijden. Meet bij actieve HTTPS ook vrije interne heap, grootste blok en stackmarges onder gelijktijdige web-, wifi- en Modbusbelasting.

## Proef herhalen

Draai `python3 scripts/run_tests.py host --pattern oq_heat_source_cost_test.cpp` voor de deterministische bronreplay. De reguliere Q Duo-build draagt het opt-in advies. De virtuele transportproef gebruikte een afzonderlijke labbuild met test-CA.

De virtuele Ethernet-proef van 2 december slaagde. De gast haalde beide reeksen via TLS op en publiceerde de fixtureprijzen. Uitschakelen maakte beide prijzen ongeldig. Na opnieuw inschakelen negeerde de gast de overlappende stroomreeks en accepteerde hij de geldige gasreeks. De compressor- en ketelcommando's zaten buiten deze prijsproef.
