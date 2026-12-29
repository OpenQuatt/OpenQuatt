# OpenQuatt Wi-Fi compatibility patch

ESP32-bronnen uit ESPHome **2026.10.0** (`esphome/components/wifi`), tagcommit `704551a6c93c29a311802f7ee97d67a9e9bce718`, onder de
upstream MIT-licentie: zie `../web_server_base/LICENSE-MIT`. Formatting volgt
de repository; niet-ESP32 platformimplementaties zijn niet meegenomen.

Voor Improv uit ESPHome `2026.12.1` telt `get_connect_attempts()` gestarte
verbindingspogingen sinds de laatste `set_sta()`. De teller stopt bij
`UINT8_MAX`. Een geweigerde start telt niet mee.

De ESPHome 2026.12.1-correcties voor een vaste BSSID bij verborgen netwerken
en de standaardinstelling voor WPA3-compatibiliteit op ESP-IDF 6 zijn ook in
de lokale override toegepast.

Functionele delta voor #421, fase 4:

- Bind native preferences éénmaal vóór runtime-STA wordt geladen. Anders kan
  disable/enable de sleutel veranderen van `88491487` naar de configuratiehash.
- Wis native STA en fast-connect metadata met gecontroleerde save/sync/readback.
  Ook zonder `fast_connect` wordt de bijbehorende flashslot gewist. Geen tweede
  credentialstore of herstelmarker in flash.
- Zonder opgeslagen STA blijft provisioning actief. Nieuwe gegevens staan eerst
  alleen in RAM; pas na verbinding met het ingediende SSID én gecontroleerde
  opslag sluit de AP. Een gewijzigde credential-pair moet opnieuw verbinden,
  ook bij hetzelfde SSID; alleen de reeds bewezen pair van Improv wordt hergebruikt.
  Bij verkeerde gegevens/stroomuitval blijft de lege store
  dus herkenbaar. Opslagfalen vereist opnieuw indienen; geen automatische retry.
- De API-key provisioningtimer sluit niet langer de Wi-Fi-AP. Bij bekende maar
  onbereikbare Wi-Fi geldt de native `ap_timeout` van 90 seconden; zonder STA start de
  AP meteen. `captive_portal` heeft dezelfde gerichte timerpatch.

Dit ondersteunt runtime-provisioned Wi-Fi op de officiële profielen; recovery
weigert gecompileerde `wifi.networks`. De ESPHome preferencebackend is eigenaar
van caching/flash. Een mislukte sync bewijst niet dat flash ongewijzigd bleef;
dan volgt geen succes/reboot. Een readback is geen power-cut-test.

Bij een ESPHome-upgrade opnieuw vergelijken met upstream. HIL moet AP/DNS,
Improv, stroomonderbreking, Ethernetvoorkeur en interne heap/stackmarges toetsen.

In b3 gebruiken de connect/fallback-automations numerieke timeout-ID's;
de AP-handover gebruikt eveneens een numerieke ID op LN882x. Deze
upstreamwijzigingen zijn overgenomen; de lokale preference-, opslag- en
provisioningpatches zijn behouden.

B4 neemt ook upstreamvalidatie over die WPA3 op ESP8266 afwijst. De lokale
override ondersteunt alleen ESP32; de bestaande ESP32-authconfiguratie blijft gelijk.

De upstream Wi-Fi-bronnen zijn identiek tussen b4 en b6. De lokale preference-,
opslag- en provisioningpatches blijven daarom ongewijzigd behouden op b6.
