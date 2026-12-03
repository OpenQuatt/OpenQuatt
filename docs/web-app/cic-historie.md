# CiC-historie overzetten

Met de CiC Insights-exporter haal je de dagelijkse energiehistorie uit de Quatt-app op. Daarna importeer je die in OpenQuatt. De exporter draait op je eigen computer en werkt zonder Home Assistant.

## Download de exporter

Je vindt de downloads en installatie-instructies voor macOS en Windows bij de [CiC Insights-exporter op GitHub](https://github.com/OpenQuatt/cic-insights-exporter).

## Haal je historie op

1. Laat je CiC ingeschakeld en online. Kies **Zoek CiC op netwerk** of vul het IP-adres of de CiC-ID in.
2. Klik op **Start koppeling** en druk op de fysieke knop van je CiC zodra de app daarom vraagt.
3. Kies de periode, klik op **Historie ophalen** en daarna op **Download voor OpenQuatt**. Het overzicht vermeldt welke dagen geen volledig dagtotaal bevatten.

Bij het koppelen maakt de exporter een mobiel profiel bij Quatt aan. De sessie loopt zolang de app openstaat. Het JSON-bestand wordt op je computer opgeslagen.

## Importeer het JSON-bestand in OpenQuatt

1. [Open Historie importeren](http://openquatt.local/?modal=history-import) terwijl je met hetzelfde netwerk als OpenQuatt verbonden bent. Gebruik je een ander adres voor OpenQuatt, voeg dan `?modal=history-import` toe aan dat adres.
2. Klik op **Bestand kiezen** en open je JSON-bestand. Controleer de periode en klik op **Importeren**.

Je vindt dezelfde functie via **Instellingen → Systeem → Gegevens bewaren → Energiehistorie → Importeren en exporteren**.

De dagtotalen verschijnen onder **Verbruik → Resultaten**.
