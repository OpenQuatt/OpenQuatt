# CiC-historie overzetten

Met de CiC Insights-exporter haal je de dagelijkse energiehistorie uit de Quatt-app op. Daarna importeer je die in OpenQuatt. De exporter draait op je eigen computer en werkt zonder Home Assistant.

## Download de bèta

| Jouw computer | Download |
| --- | --- |
| Mac met Apple Silicon of Intel | [macOS](https://github.com/OpenQuatt/cic-insights-exporter/releases/download/v0.1.0-beta.1/OpenQuatt-CiC-Insights-macOS-universal2.zip) |
| Windows-pc met Intel- of AMD-processor | [Windows x64](https://github.com/OpenQuatt/cic-insights-exporter/releases/download/v0.1.0-beta.1/OpenQuatt-CiC-Insights-Windows-amd64.exe) |
| Windows-pc met ARM-processor | [Windows ARM64](https://github.com/OpenQuatt/cic-insights-exporter/releases/download/v0.1.0-beta.1/OpenQuatt-CiC-Insights-Windows-arm64.exe) |

Pak op macOS de ZIP uit en open **OpenQuatt CiC Insights**. Dubbelklik op Windows op de gedownloade exe. De app opent in je standaardbrowser.

## Haal je historie op

1. Laat je CiC ingeschakeld en online. Kies **Zoek CiC op netwerk** of vul het IP-adres of de CiC-ID in.
2. Klik op **Start koppeling** en druk op de fysieke knop van je CiC zodra de app daarom vraagt.
3. Kies de periode, klik op **Historie ophalen** en daarna op **Download voor OpenQuatt**. Het overzicht vermeldt welke dagen geen volledig dagtotaal bevatten.

Bij het koppelen maakt de exporter een mobiel profiel bij Quatt aan. De sessie loopt zolang de app openstaat. Het JSON-bestand wordt op je computer opgeslagen.

## Importeer het JSON-bestand in OpenQuatt

1. [Open Historie importeren](http://openquatt.local/?modal=history-import) terwijl je met hetzelfde netwerk als OpenQuatt verbonden bent. Gebruik je een ander adres voor OpenQuatt, voeg dan `?modal=history-import` toe aan dat adres.
2. Klik op **Bestand kiezen** en open je JSON-bestand. Controleer de periode en klik op **Importeren**.

Je vindt dezelfde functie via **Instellingen → Gegevens bewaren → Beheren → Energiehistorie → Geavanceerd**.

De dagtotalen verschijnen onder **Verbruik → Resultaten**.
