# Tariefomschakeling in Power House

De tariefregeling geeft de bestaande overdracht voor **Alleen cv-ketel** een tijdelijk bronverzoek. De overdracht blijft eigenaar van compressorstop, cv-aansturing en terugkeer naar de warmtepomp. Automatische tariefkeuze vereist OpenTherm en begint bij bevestigde warmtepompverwarming in CM2. Bij R1 kan OpenQuatt kostenadvies tonen. Een handmatig ketelverzoek trekt het tariefverzoek in en heeft voorrang.

## Prijs en bevestiging

De vergelijking gebruikt `stroomtarief / COP` en `gastarief / 8,79 kWh/m³`. De laatste factor benadert de nuttige ketelwarmte. Het voordeel moet groter zijn dan € 0,015 per kWh warmte én 10% van de kosten van de huidige bron. De prijsvergelijking vereist **Gas** als energiedrager en gebruikt een eigen gastarief en het COP-model van Power House voor een werkpunt dat de actuele warmtevraag kan bedienen.

Eigen stroomtarieven krijgen voorrang. Bij een geschatte all-in kwartierprijs varieert alleen de leveranciersopslag. OpenQuatt houdt de beursprijs, toepasselijke energiebelasting en btw gelijk en toetst beide besparingsdrempels aan het ongunstigste uiteinde van de band. Als de prijsband over een drempel loopt, houdt de regeling de huidige bron. De grafiek en de energiehistorie gebruiken hun eigen bestaande tariefweergave en opslagregels.

Power House gebruikt per product een all-in afnameprijs, met de bron, eventuele prijsband en het interval die de prijsinterface levert. Een vast ingesteld tarief geldt zolang het ingesteld is. Elke actuele dynamische afnameprijs geldt voor haar eigen kwartier. De grenzen voor de leveranciersopslag blijven van toepassing totdat ze worden bijgewerkt. Is een benodigde belastingwaarde onbekend, dan is er geen geschatte all-in prijs voor dat kwartier. [Tarieven en kosten](../web-app/instellingen.md#tarieven-en-kosten)

Het voordeel moet standaard zeven minuten aanhouden. De minimale tijd op de gekozen bron is standaard dertig minuten. Beide instellingen lopen van één tot 120 minuten. Bij wegvallende of verlopen prijsinvoer trekt OpenQuatt een lopend tariefverzoek in. Tijdens de overdracht kan een ontbrekende COP kort worden overbrugd. De grens is de minimale compressor-uit-tijd plus twee Power House-cycli, gerekend vanaf de laatste bruikbare COP. Ook de wachtfasen voor compressorstop en ketelstart hebben een eindtijd.

## Overdracht

Bevestigde stilstand van alle geconfigureerde buitenunits maakt ketelbedrijf mogelijk. De minimumduur begint zodra een verse OpenTherm-status na de ketelvraag zowel cv-bedrijf als vlam bevestigt, zonder actieve tapwaterproductie. Na terugkeer naar de normale regeling begint een nieuwe minimumduur wanneer warmtepompverwarming weer bevestigd is.

De minimumduur geldt voor een prijsomkering. Het uitschakelen van de optie, ontbrekende invoer en veiligheidsgrenzen krijgen voorrang. Na een herstart staat automatisch omschakelen uit. Een instellingenback-up bevat de tijdinstellingen en kan automatisch omschakelen niet inschakelen.
