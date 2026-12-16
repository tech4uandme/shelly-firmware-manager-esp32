# Netzwerk-, Datenfluss- und Sicherheitsübersicht

Diese Übersicht beschreibt die Laufzeitverbindungen der Firmware. Es gibt
keine Telemetrie, keinen Lizenzabruf und keine regelmäßigen
Manager-Selbstupdateprüfungen.
Der Manager benötigt keinen von spottracker.de oder einem anderen
Projektbetreiber betriebenen Laufzeitdienst. Die Weboberfläche,
Geräteverwaltung, Discovery und gespeicherten Inventare sind lokale
Funktionen.

## Verbindungen

| Auslöser | Ziel | Zweck und übertragene Daten |
|---|---|---|
| WLAN-Verbindung des Managers | Konfiguriertes WLAN und Router (DHCP/DNS, falls verwendet) | Lokaler Netzwerkzugang. WLAN-Zugangsdaten werden zur Verbindung und lokal in der Gerätekonfiguration verwendet; sie werden nicht an Projektserver gesendet. |
| Manager startet im WLAN | mDNS im lokalen Netz | Stellt den lokalen Hostnamen `shelly-manager.local` bereit. Keine Verbindung außerhalb des lokalen Netzes. |
| Klick auf **Find Shellies** | mDNS-Multicast im lokalen Netz; gefundene Shellys per HTTP | Sucht nach `_shelly._tcp` und `_http._tcp` und liest Geräteinformationen über lokale Shelly-Endpunkte. Keine Projektserververbindung. |
| Täglicher Shelly-Firmwarecheck (erster Check nach 60 Sekunden, danach alle 24 Stunden), einzelner Check oder **Check All Wi-Fi Devices** | IP-Adresse des jeweiligen Shelly im lokalen Netz, unverschlüsseltes HTTP | Gen1: `GET /shelly`, `GET /ota/check`, `GET /ota`. Gen2+: `GET /rpc/Shelly.GetDeviceInfo` und `GET /rpc/Shelly.CheckForUpdate`. Der Manager sendet keine Geräteinventare an einen Projektserver. Shelly-Endpunkte können ihrerseits Herstellerdienste verwenden; deren Verhalten und Internetbedarf hängen von Shelly-Modell und Firmware ab und sind nicht durch den Manager kontrolliert. Ist die Shelly-Firmwarequelle beim automatischen Check nicht erreichbar, bleibt die Updateverfügbarkeit unbekannt; daraus wird kein Gerätefehler angezeigt. |
| Bestätigter Shelly-Updateauftrag | IP-Adresse des jeweiligen Shelly im lokalen Netz, unverschlüsseltes HTTP | Gen1: `GET /ota?update=true`. Gen2+: `POST /rpc` mit der ausgewählten Update-Stufe. Der Auftrag wird nur nach Nutzeraktion gestartet. Der Shelly kann die Firmware anschließend selbst von einer Herstellerquelle abrufen. Der Manager vermittelt den Abruf nicht über einen Lizenz- oder Projektserver. |
| Klick auf **Check for Updates** im Manager-Dashboard | `github.com`, Release-Metadaten des GitHub-Repositories | Lädt `releases/latest/download/current.txt`. GitHub kann auf einen Release-Asset-Host weiterleiten. Die Metadaten enthalten Version, Firmware-URL, SHA-256, Größe und Release-Seite und werden mit der eingebetteten Signatur geprüft. |
| Klick auf **Install update** nach einem erfolgreichen Check und Bestätigung | `github.com` und der von GitHub verwendete Release-Asset-Host (derzeit `release-assets.githubusercontent.com`) | Lädt die in den signierten Metadaten bezeichnete Firmwaredatei in den inaktiven OTA-Slot. Größe und SHA-256 werden geprüft, bevor der Manager neu startet. |
| Klick auf einen einzelnen Geräte- oder Backup-Vorgang | IP-Adresse des Geräts im lokalen Netz | Geräteaktionen und Backup-Übertragungen laufen zwischen Manager und Shelly über das lokale Netz. Ein Backup wird an den Browser des Nutzers ausgeliefert; der Manager lädt es nicht zu einem Projektserver hoch. |
| BLE-Scan | BLE-Funkverbindung in Reichweite | Lokale Erkennung; kein IP-Netzwerkaufruf. |

Der Manager überträgt bei seinen GitHub-Requests keine WLAN-Zugangsdaten,
Manager-Zugangsdaten, Geräteinventare, Backupdaten oder Nutzungs- und
Fehlerberichte. Wie bei jeder Internetverbindung sind Quell-IP-Adresse,
Zeitpunkt und angeforderte URL für die beteiligten Netzwerk- und
GitHub-Infrastruktur technisch sichtbar.

Die Firmware startet keine NTP-Zeitabfrage. Ein fehlender Internet- oder
Zeitserver blockiert lokale Verwaltung, Discovery und gespeicherte Inventare
nicht. DNS-Auflösung ist für Manager-Selbstupdates nach Nutzeraktion
erforderlich; mDNS bleibt auf das lokale Netz beschränkt.

## Datenschutz- und Transportgrenzen

- Die Verbindung vom Browser zum ESP32 und die lokalen HTTP-Aufrufe zu Shelly
  sind nicht verschlüsselt. Manager-Zugangsdaten und lokale Gerätedaten
  sollten daher nur in einem vertrauenswürdigen Heimnetz verwendet werden.
- Die Selbstupdate-Metadaten werden signaturgeprüft; die Firmwaredatei wird
  zusätzlich anhand ihres signierten SHA-256-Werts geprüft. Der ESP32
  validiert derzeit keine TLS-Zertifikatskette (`setInsecure()`); die
  Signatur und der Hash dienen der Authentizität und Integrität der
  Updateinformationen und Firmwaredatei.
- Manuelles OTA prüft Dateiname, Upload und Platz im App-Slot, aber keine
  Release-Signatur oder unabhängigen Hash. Nur Firmware aus einer
  vertrauenswürdigen Quelle verwenden und SHA-256-Werte mit einer
  unabhängigen vertrauenswürdigen Angabe vergleichen.
- Ein nicht erreichbares GitHub lässt den manuell gestarteten Manager-
  Selbstupdatecheck fehlschlagen. Ist bei einem täglichen Shelly-Check dessen
  Firmwarequelle nicht erreichbar, bleibt die Updateverfügbarkeit unbekannt;
  der automatische Check zeigt dafür keinen Gerätefehler an. Fehler beim
  lokalen Zugriff auf das Shelly-Gerät bleiben sichtbar. Lokale
  Verwaltungsfunktionen benötigen keine externe Verbindung.
- Links zu Website, Downloads, Support und Feature-Board im README werden nur
  aufgerufen, wenn der Nutzer sie selbst im Browser öffnet. Sie sind keine
  Firmware-Hintergrundverbindungen.

## Datenhaltung, Aufbewahrung und Löschung

Die folgenden Angaben beziehen sich auf den Quellstand dieses Repositorys.
Die Firmware verschlüsselt LittleFS-Daten nicht. Die Konfigurationsdatei liegt
auf LittleFS und nicht in Preferences/NVS.

| Daten | Ablage und Inhalt | Aufbewahrung und Löschung |
|---|---|---|
| WLAN- und Manager-Zugangsdaten | `/config.json` auf LittleFS und im Arbeitsspeicher. SSID, WLAN-Passwort, Manager-Benutzername und -Passwort werden als Klartextwerte in JSON gespeichert. | Bleiben bis zur Änderung der Konfiguration oder zum Löschen/Überschreiben des Speichers erhalten. Die Konfiguration kann über die Weboberfläche exportiert werden; dieser Export enthält beide Passwörter. |
| Verwaltete WLAN-Geräte | `/devices.json` auf LittleFS; u. a. IP/MAC-Adresse, Geräte-ID, Bezeichnung, Modell, Firmwarestand, Status und Fehlertext. Maximal 50 Geräte. | Bleiben bis zum Entfernen des Geräts oder zum Überschreiben des Speichers erhalten. |
| BLE-Inventar | `/ble-devices.json` auf LittleFS; erkannte BLE-Adressen, RSSI und begrenzte Hersteller-/Dienstedaten. Maximal 50 Einträge. | Bleiben im Inventar, bis sie einzeln entfernt oder der Speicher überschrieben wird. |
| Updatehistorie | `/update-jobs.json` auf LittleFS; Gerät, Zielversion, Kanal, Status, Meldung und Uptime-Zeitwerte. Maximal 50 Einträge; ältere Einträge werden bei Bedarf verdrängt. | Über die Funktion zum Zurücksetzen der Updatehistorie löschbar; laufende/ausstehende Aufträge verhindern das Zurücksetzen. |
| Backup-Metadaten | `/backups.json` auf LittleFS; Gerät, Modell, Firmware, Status/Fehlercode, Größe, SHA-256 und Zeitwert. Maximal 20 Einträge. | Einzelne abgeschlossene Einträge sind über die Weboberfläche löschbar. Es gibt keine zeitgesteuerte Ablaufbereinigung. |
| Backup-Archiv (ZIP) | Wird vom Shelly über HTTP blockweise durch den RAM des Managers direkt zur Browserverbindung gestreamt. Das Archiv wird nicht als Datei auf dem Manager abgelegt; Grenze: 1 MiB. | Der Manager hält das Archiv nicht dauerhaft vor. Der Browser bzw. das Betriebssystem kann den Download dauerhaft speichern. Das Archiv kann Zugangsdaten, Cloud-Tokens oder Matter-Schlüssel des Shelly enthalten. |
| Diagnoseausgaben | Serielle Konsole: Betriebszustände, IP-Adressen, HTTP-Status und Antwortlängen. Antwortinhalte und das Setup-AP-Passwort werden nicht protokolliert; SSID und AP-IP sind sichtbar. | Keine dauerhafte Logdatei im Manager. Ein angeschlossener serieller Monitor kann Ausgaben seinerseits speichern. |

Es gibt keine feste Aufbewahrungsfrist. Die oben genannten Löschfunktionen
entfernen Daten aus dem aktiven Anwendungsspeicher; eine forensisch sichere
Löschung aus Flash-Speicherzellen wird nicht zugesichert. OTA- und
Firmware-only-USB-Updates erhalten LittleFS. Vor Weitergabe oder Entsorgung
des Boards Zugangsdaten ändern und den Flash mit einem geeigneten
Herstellerwerkzeug löschen. Die Installationsanleitung führt bei einer
Neuinstallation ausdrücklich kein vollständiges Flash-Löschen aus.

Der Konfigurationsexport, Geräte- und BLE-Exporte werden vom Browser als
Dateien gespeichert. Sie verlassen den Manager nur, wenn der Nutzer sie
selbst an ein anderes Ziel überträgt. Browser-, Betriebssystem- oder
Cloud-Synchronisierung kann Kopien außerhalb des Managers anlegen; das
Projekt kontrolliert diese Ziele nicht. Das Release-Skript nimmt keine
Gerätekonfiguration, Inventare oder Backuparchive in Releasepakete auf;
es kopiert Firmware-/Bootloader-/Partition-Binärdateien, Prüfsummen,
Manifest, Lizenzhinweise und Installationsanleitungen. Private
Signaturschlüssel sind keine Releaseartefakte.

## Zugangsdaten und Schutzmaßnahmen

- Nach der Einrichtung werden geschützte Weboberflächen- und API-Aufrufe mit
  HTTP Basic authentifiziert. Benutzername und Passwort werden bei HTTP
  lediglich Base64-kodiert und sind dadurch **nicht verschlüsselt**. Der
  Browser sendet sie bei authentifizierten Anfragen erneut; es gibt keinen
  separaten Sitzungstoken.
- Die Konfiguration akzeptiert Manager-Passwörter mit 5 bis 64 Zeichen und
  Benutzernamen bis 32 Zeichen. Es gibt keine Anmeldesperre nach
  fehlgeschlagenen Versuchen; die Mindestlänge ist keine Bewertung der
  Passwortstärke.
- Der Setup-Access-Point verwendet das fest eingebaute, öffentliche Passwort
  `12345678`. Während der Einrichtung ist die Konfigurationsoberfläche über
  diesen Access-Point ohne bereits eingerichtete Manager-Anmeldung
  erreichbar. Zugangsdaten sofort einrichten und den Access-Point nur für
  die Einrichtung verwenden.
- Passwortwerte werden in Manager-JSON-Exporten absichtlich mit exportiert,
  aber nicht von den Firmware-Logs ausgegeben und nicht an GitHub oder einen
  Projektserver übertragen. Gerätezugriffe verwenden kein im Manager
  gespeichertes Shelly-Passwort.
- Nach der Einrichtung verlangen Mutationen Authentifizierung und einen
  passenden HTTP-Origin. Während des Setups ist nur der Konfigurationsweg
  über den Setup-Access-Point ohne bereits eingerichtete Anmeldung erreichbar.
  Geschützte Lesewege, darunter Geräte- und Backup-Metadaten, verlangen
  Authentifizierung. Backup und OTA prüfen Authentifizierung und
  Same-Origin-Schutz; konkurrierende Firmware-/Backupaktionen werden über
  Busy-Zustände abgewiesen. Manuelles OTA wird bei laufenden Geräteupdates
  oder Backups ebenfalls abgewiesen. Die Tests prüfen die gemeinsamen Auth-,
  Origin- und Requestgrößen-Prüfungen; die konkrete Routenzuordnung ist in
  `src/main.cpp` umgesetzt.
- Konfigurations- und JSON-Antworten werden mit Cache-Sperrheadern
  ausgeliefert. Exportdateien und ZIP-Backups, die Nutzer herunterladen,
  bleiben außerhalb der Kontrolle des Managers.

## Bedrohungsmodell und Grenzen

| Bedrohung | Auswirkung und Schutzgrenze |
|---|---|
| Kompromittiertes oder mitgelesenes LAN | HTTP-Authentifizierung und Gerätedaten können mitgelesen oder manipuliert werden. Same-Origin-Prüfung begrenzt browserbasierte Cross-Origin-Mutationen, schützt aber nicht vor einem Angreifer im selben Netz. Kein Zugriff aus dem Internet freigeben. |
| Unbefugter Webzugriff | Kenntnis der Manager-Zugangsdaten erlaubt geschützte Lese- und Mutationsaktionen einschließlich OTA. Für das Passwort ein langes, einzigartiges Kennwort wählen; HTTP bietet keine Transportverschlüsselung. |
| Gestohlener Manager | LittleFS ist nicht verschlüsselt; Konfiguration und Inventare können ausgelesen werden. Passwörter ändern und den Flash vor Weitergabe löschen. |
| Kompromittiertes oder fehlerhaftes Shelly-Gerät | Shelly-Antworten und Statusangaben sind nicht vertrauenswürdig. Größen- und Zeitlimits begrenzen Antworten/Transfers; Daten können dennoch falsch sein. Lokales HTTP schützt die Verbindung nicht. |
| Bösartige oder fehlerhafte Firmwarequelle | Shelly-Updates werden vom Shelly selbst bezogen; der Manager prüft deren Firmware nicht unabhängig. Manager-Selbstupdates verwenden signierte Metadaten und den signierten SHA-256-Wert des Images. Manuelles OTA prüft weder Release-Signatur noch unabhängigen Hash; den Hash aus einer vertrauenswürdigen Quelle vergleichen. Die TLS-Zertifikatskette wird beim Manager-Selbstupdate derzeit nicht geprüft; eine kompromittierte Signatur oder ein kompromittierter privater Signaturschlüssel liegt außerhalb dieses Schutzes. |
| Stromausfall während OTA | Ein unterbrochener Updatevorgang kann das Gerät unbrauchbar machen. OTA nutzt den inaktiven App-Slot, aber es gibt keine Garantie für eine automatische Wiederherstellung. Board und USB-Wiederherstellungsmöglichkeit bereithalten und während des Updates nicht stromlos machen. |

Das Bedrohungsmodell setzt kontrollierten physischen Zugriff während der
Nutzung, ein vertrauenswürdiges lokales Netz und unveränderte installierte
Firmware voraus. Es ist keine
Zertifizierung, kein Penetrationstestbericht und keine Garantie, dass jede
Shelly-Firmware oder jedes ESP32-Board gleich reagiert. Für Betrieb: ein
isoliertes vertrauenswürdiges WLAN verwenden, starke einzigartige
Zugangsdaten setzen, das Gerät nicht direkt aus dem Internet erreichbar
machen und heruntergeladene Backuparchive wie Geheimnisse behandeln.

## Sicherheitsmeldungen

Sicherheitsprobleme bitte vertraulich an
[support@spottracker.de](mailto:support@spottracker.de) melden und nicht
zuerst als öffentliches Issue veröffentlichen. Details zum Meldeweg,
Mindestangaben und zur koordinierten Veröffentlichung stehen in
[`SECURITY.md`](../SECURITY.md).

## Network and data flows

This overview describes firmware runtime traffic. The firmware sends no
telemetry, performs no license lookup, and runs no periodic manager
self-update checks.
The manager has no runtime dependency on a service operated by spottracker.de
or another project operator. The web interface, device management,
discovery, and stored inventories are local functions.

| Trigger | Destination | Purpose and data sent |
|---|---|---|
| Manager joins Wi-Fi | Configured Wi-Fi network and router (DHCP/DNS, if used) | Local network access. Wi-Fi credentials are used to connect and stored locally in the device configuration; they are not sent to project servers. |
| Manager starts on Wi-Fi | mDNS on the local network | Provides the local hostname `shelly-manager.local`. No connection outside the local network. |
| Click **Find Shellies** | mDNS multicast on the LAN; discovered Shellys over HTTP | Searches for `_shelly._tcp` and `_http._tcp` and reads device information from local Shelly endpoints. No project-server connection. |
| Daily Shelly firmware check (first check after 60 seconds, then every 24 hours), an individual check, or **Check All Wi-Fi Devices** | The respective Shelly's LAN IP address over unencrypted HTTP | Gen1: `GET /shelly`, `GET /ota/check`, `GET /ota`. Gen2+: `GET /rpc/Shelly.GetDeviceInfo` and `GET /rpc/Shelly.CheckForUpdate`. The manager does not send device inventories to a project server. Shelly endpoints may themselves use manufacturer services; their behavior and Internet requirements depend on the Shelly model and firmware and are outside the manager's control. If the Shelly firmware source is unavailable during an automatic check, update availability remains unknown and no device error is shown. |
| Confirm a Shelly update job | The respective Shelly's LAN IP address over unencrypted HTTP | Gen1: `GET /ota?update=true`. Gen2+: `POST /rpc` with the selected update stage. A job starts only after user action. The Shelly may then retrieve firmware itself from a manufacturer source. The manager does not proxy that retrieval through a license or project server. |
| Click **Check for Updates** in the manager dashboard | `github.com`, release metadata for the GitHub repository | Fetches `releases/latest/download/current.txt`. GitHub may redirect to a release-asset host. The metadata contains the version, firmware URL, SHA-256, size, and release page, and is verified with the embedded signature. |
| Click **Install update** after a successful check and confirmation | `github.com` and the release-asset host used by GitHub (currently `release-assets.githubusercontent.com`) | Downloads the firmware file named by the signed metadata into the inactive OTA slot. Size and SHA-256 are checked before the manager reboots. |
| Click a device or backup action | The device's LAN IP address | Device actions and backup transfers run between the manager and Shelly on the local network. A backup is delivered to the user's browser; the manager does not upload it to a project server. |
| BLE scan | BLE radio connection within range | Local discovery; no IP network request. |

The manager's GitHub requests do not include Wi-Fi credentials, manager
credentials, device inventories, backup data, or usage and error reports. As
with any Internet connection, the source IP address, time, and requested URL
are technically visible to the involved network and GitHub infrastructure.

The firmware does not synchronize time through NTP. An unavailable Internet
or time server does not block local management, discovery, or stored
inventories. DNS resolution is needed for manager self-updates after user
action; mDNS remains on the local network.

## Privacy and transport limits

- Browser-to-ESP32 and local HTTP requests to Shelly are unencrypted. Manager
  credentials and local device data should therefore only be used on a
  trusted home network.
- Self-update metadata is signature-verified; the firmware file is also
  checked against its signed SHA-256 value. The ESP32 does not currently
  validate a TLS certificate chain (`setInsecure()`); the signature and hash
  provide authenticity and integrity for update metadata and firmware.
- Manual OTA validates the filename, upload, and app-slot capacity, but does
  not verify a release signature or independent hash. Use firmware from a
  trusted source and compare SHA-256 values with an independent trusted
  reference.
- An unreachable GitHub makes a manually started manager self-update check
  fail. If a Shelly firmware source is unavailable during a daily check,
  update availability remains unknown and no device error is shown. Failures
  to access the Shelly on the local network remain visible. Local management
  features do not need an external connection.
- README links to the website, downloads, support, and feature board are only
  opened if the user chooses to visit them in a browser. They are not
  firmware background connections.

## Data storage, retention, and deletion

These details describe the source in this repository. LittleFS data is not
encrypted. The configuration is stored on LittleFS, not in Preferences/NVS.

| Data | Storage and contents | Retention and deletion |
|---|---|---|
| Wi-Fi and manager credentials | `/config.json` on LittleFS and in runtime memory. SSID, Wi-Fi password, manager username, and password are stored as plaintext JSON values. | Retained until configuration is changed or storage is erased/overwritten. The configuration can be exported from the web UI; that export contains both passwords. |
| Managed Wi-Fi devices | `/devices.json` on LittleFS; includes IP/MAC address, device ID, label, model, firmware, status, and error text. Maximum 50 devices. | Retained until a device is removed or storage is overwritten. |
| BLE inventory | `/ble-devices.json` on LittleFS; observed BLE addresses, RSSI, and bounded manufacturer/service data. Maximum 50 entries. | Retained in the inventory until individually removed or storage is overwritten. |
| Update history | `/update-jobs.json` on LittleFS; device, target version, channel, state, message, and uptime values. Maximum 50 entries; older entries are evicted when needed. | Can be reset through the update-history action; pending/running jobs prevent reset. |
| Backup metadata | `/backups.json` on LittleFS; device, model, firmware, state/error code, size, SHA-256, and timestamp value. Maximum 20 entries. | Individual completed entries can be deleted in the web UI. No time-based expiration is implemented. |
| Backup archive (ZIP) | Streamed over HTTP in chunks from the Shelly, through manager RAM, directly to the browser. The archive is not saved as a file on the manager; limit: 1 MiB. | The manager does not retain the archive. The browser or operating system may save the download persistently. A Shelly archive may contain credentials, cloud tokens, or Matter keys. |
| Diagnostic output | Serial console: operation states, IP addresses, HTTP status and response lengths. Response bodies and the setup AP password are not logged; the SSID and AP IP are visible. | No persistent log file on the manager. A connected serial monitor may save output independently. |

There is no fixed retention period. The deletion actions above remove data
from the active application store; secure forensic erasure from flash cells
is not guaranteed. OTA and firmware-only USB updates preserve LittleFS.
Before transferring or disposing of the board, change credentials and erase
flash with an appropriate vendor tool. The installation guide explicitly
does not perform a full flash erase during a fresh installation.

Configuration, device, and BLE exports are saved by the browser as files.
They leave the manager only if the user transfers them to another
destination. Browser, operating-system, or cloud synchronization may make
copies outside the manager; the project does not control those destinations.
The release script does not add device configuration,
inventories, or backup archives to release packages; it copies firmware,
bootloader and partition binaries, checksums, a manifest, license notices,
and installation guides. Private signing keys are not release artifacts.

## Credentials and protections

- After setup, protected web and API requests use HTTP Basic authentication.
  With HTTP, the username and password are only Base64-encoded and are
  **not encrypted**. The browser sends them again on authenticated requests;
  there is no separate session token.
- Configuration accepts manager passwords from 5 through 64 characters and
  usernames up to 32 characters. There is no lockout after failed login
  attempts; the minimum length is not a measure of password strength.
- The setup access point uses the hard-coded, public password `12345678`.
  During setup, the configuration UI is reachable through this access point
  without previously configured manager credentials. Set credentials
  immediately and use the access point only for setup.
- Password values are intentionally present in manager configuration
  exports, but are not printed in firmware logs or sent to GitHub or a
  project server. Device requests do not use a Shelly password stored by the
  manager.
- Mutations require authentication and a matching HTTP Origin after setup.
  During setup, only the configuration flow through the setup access point is
  available without previously configured credentials. Protected read routes,
  including device and backup metadata, require authentication. Backup and
  OTA check authentication and same-origin; busy states reject conflicting
  firmware/backup operations. Manual OTA also rejects active device updates
  and backups. Tests cover the shared
  authentication, origin, and request-size checks; route wiring is in
  `src/main.cpp`.
- Configuration and JSON responses use cache-control headers. Export files
  and ZIP archives downloaded by the user remain outside the manager's
  control.

## Threat model and limits

| Threat | Impact and protection boundary |
|---|---|
| Compromised or monitored LAN | HTTP credentials and device data can be observed or modified. Same-origin checks limit browser-based cross-origin mutations, but do not protect against an attacker on the same network. Do not expose the device to the Internet. |
| Unauthorized web access | Anyone with manager credentials can perform protected reads and mutations, including OTA. Use a long, unique password; HTTP provides no transport encryption. |
| Stolen manager | LittleFS is unencrypted; configuration and inventories may be read. Change passwords and erase flash before transfer. |
| Compromised or faulty Shelly | Shelly responses and status are untrusted. Size and timeout limits bound responses/transfers, but data can still be false. Local HTTP does not protect the connection. |
| Malicious or faulty firmware source | Shelly updates are retrieved by the Shelly itself; the manager does not independently verify their firmware. Manager self-updates use signed metadata and the signed SHA-256 image value. Manual OTA does not verify a release signature or independent hash; compare the hash from a trusted source. The TLS certificate chain is not currently verified for manager self-updates; a compromised signature or private signing key is outside this protection. |
| Power loss during OTA | An interrupted update can make the device unusable. OTA uses the inactive app slot, but automatic recovery is not guaranteed. Keep the board and USB recovery option available and do not remove power during an update. |

The threat model assumes physical access during use is controlled, the local
network is trusted, and installed firmware has not been altered. It is not a certification,
penetration-test report, or guarantee that all Shelly firmware or ESP32
boards behave identically. For operation, use an isolated trusted Wi-Fi
network, set strong unique credentials, do not expose the device directly
to the Internet, and treat downloaded backup archives as secrets.

## Reporting security issues

Please report security issues confidentially to
[support@spottracker.de](mailto:support@spottracker.de) rather than first
publishing a public issue. See [`SECURITY.md`](../SECURITY.md) for the
reporting process, suggested details, and coordinated disclosure.
