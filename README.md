# Shelly Firmware Manager (ESP32-C6)

**🇩🇪 Deutsch** · [🇬🇧 English](README.en.md)

Lokaler Firmware-Manager für **Shelly Gen1–Gen4**, der direkt auf einem **ESP32-C6** läuft.

> [!TIP]
> ## In 2 Minuten installieren – ohne Toolchain
>
> Schließe einen **ESP32-C6** (4 MB Flash) per USB an und spiele die Firmware direkt im Browser auf (Chrome, Edge oder Opera):
>
> **[→ Im Browser installieren](https://spottracker.de/flash/)** · [English](https://spottracker.de/en/flash/)
>
> Bevorzugst du die Kommandozeile oder benötigst du die Rohdateien? Siehe [Downloads](https://spottracker.de/downloads/).


## Demo video

[![Shelly Firmware Manager – demo video](https://img.youtube.com/vi/atK_X6UzMUQ/maxresdefault.jpg)](https://www.youtube.com/watch?v=atK_X6UzMUQ)

---

🌐 Website: [spottracker.de](https://www.spottracker.de) · 📥 [Downloads](https://spottracker.de/downloads) · 💡 [Feature-Wunsch einreichen](https://uservoice.spottracker.de/board?id=da3a9862-2452-47f9-8814-234793cbb0c3)

Diese externen Seiten werden nur geöffnet, wenn du sie im Browser aufrufst;
die Firmware benötigt sie nicht zur Laufzeit.

## Das Problem

Wer viele Shelly-Geräte im Haus hat, prüft Firmwarestände meist Gerät für Gerät, in der App oder in der jeweiligen Weboberfläche. Das ist mühsam und unübersichtlich. Eine zusätzliche Serverlösung (Docker, Raspberry Pi, PC) ist für viele Heimnetze unnötig aufwendig.

## Die Lösung

Der Shelly Firmware Manager läuft als Firmware auf einem kleinen ESP32-C6-Board, erkennt Shellys im lokalen WLAN und zeigt Firmwarestände und verfügbare Updates in einer eigenen Weboberfläche an. Von dort kannst du Updates gezielt starten.

## Funktionen

- 🔍 **Automatische Erkennung** von WLAN-Shellys im lokalen Netzwerk
- 🔄 **Firmware im Blick**: aktuelle und verfügbare Version je Gerät, Update-Status auf einen Blick
- ⬆️ **Updates anstoßen** direkt aus der Weboberfläche
- 📡 **WLAN- und BLE-Inventar**: erkannte BLE-Geräte (inkl. BTHome-Filter) werden angezeigt
- 🛠️ **Geräteverwaltung**: filtern, Geräte manuell hinzufügen, Details und Status je Gerät
- 🕘 **Updatehistorie** mit Gerät, Zielversion und Ergebnis
- 🖥️ **Eigene Weboberfläche**, vom ESP32 selbst ausgeliefert (Zugriff per Browser im selben Netzwerk)

## Voraussetzungen

| Was | Details |
|---|---|
| Hardware | ESP32-C6 mit 4 MB Flash (entwickelt und getestet). Andere kompatible ESP32-Boards funktionieren vermutlich ebenfalls. |
| Netzwerk | Lokales WLAN, Browser-Gerät im selben Netzwerk |
| Shelly | Gen1 bis Gen4 |
| Internet | Für Manager-Selbstupdates nach Nutzeraktion und gegebenenfalls für Shelly-Firmwarequellen erforderlich. Weboberfläche, lokale Geräteverwaltung, Discovery und gespeicherte Inventare funktionieren im LAN. |

## Aus dem Quellcode bauen

Voraussetzung ist Python 3 im `PATH`.
Installiere PlatformIO Core 6.2.0 und führe die Befehle im
Repository-Stammverzeichnis aus:

```powershell
python -m pip install platformio==6.2.0
python -m platformio run -e esp32dev
```

Für einen Upload muss der lokale Port ausdrücklich angegeben werden, zum
Beispiel `python -m platformio run -e esp32dev -t upload --upload-port COMx`
(ersetze `COMx` durch den Port deines Boards). Der Build benötigt
keine WLAN-Zugangsdaten oder privaten Signaturschlüssel. Das Release-Skript
braucht `update_metadata_priv.pem` nur für signierte Manager-Update-Metadaten;
dieser Schlüssel darf nicht ins Repository. `-SkipUpdateMetadata` ist
ausschließlich für lokale Probeläufe vorgesehen und erzeugt kein
veröffentlichbares Release.
Die Release-Allowlist enthält `bootloader.bin`, `partitions.bin`,
`firmware.bin`, `INSTALLATION.md`, `INSTALLATION.en.md`, `LICENSE`, `NOTICE`,
`LICENSES/LGPL-2.1.txt`, `manifest.json` und `SHA256SUMS.txt`; signierte
Releases enthalten zusätzlich `current.txt`. Vor dem Verpacken werden
sowohl alle Dateien als auch das ZIP auf lokale absolute Pfade, Benutzer-/
Buildverzeichnisse, nummerierte COM-Ports und private Schlüssel geprüft.
Debug-ELFs, Map-Dateien, `compile_commands.json` und `.pio`-Builddateien sind
nicht freigegeben. Der Scan prüft auf solche Lecks, byteweise Reproduzierbarkeit
aus verschiedenen Buildpfaden ist jedoch noch nicht nachgewiesen.
Die Release-Prüfungen laufen mit `python -m unittest discover -s scripts\\tests -v`.

## Installation

> **Sicherheit vor der Installation:** Weboberfläche und OTA verwenden
> unverschlüsseltes HTTP. Im Setup-Access-Point gilt das öffentliche
> Standardpasswort `12345678`. Richte sofort ein langes, einzigartiges
> Manager-Passwort ein, nutze das Gerät nur in einem vertrauenswürdigen,
> nicht aus dem Internet erreichbaren WLAN und behandle Backup-Downloads
> wie Geheimnisse. Details: [Daten- und Sicherheitsübersicht](docs/network-and-privacy.md)
> und [Meldung von Sicherheitslücken](SECURITY.md).

1. ZIP-Archiv aus den [Releases](../../releases) oder von [spottracker.de/downloads](https://spottracker.de/downloads) herunterladen.
2. Archiv entpacken.
3. Der im Release-Archiv enthaltenen Schritt-für-Schritt-Anleitung **`INSTALLATION.md`** folgen (Firmware auf den ESP32-C6 flashen).
4. ESP32 per USB mit Strom versorgen und mit dem WLAN verbinden.
5. Weboberfläche im Browser öffnen, Shellys erkennen lassen, Firmwarestände prüfen.

Manager-Updatechecks verbinden sich erst nach Klick auf **Check for Updates**
mit GitHub. Shelly-Firmwarechecks laufen automatisch täglich und können
zusätzlich manuell gestartet werden; dabei spricht der Manager die
Shelly-Geräte im lokalen Netz an. Ist eine Shelly-Firmwarequelle nicht
erreichbar, wird bei einem automatischen Check kein Fehler angezeigt und der
Update-Status bleibt unbekannt. Ein Shelly kann für den eigenen
Firmwareabruf selbst eine Herstellerquelle benötigen.

Bei einem noch nicht konfigurierten Gerät verwendet der Setup-Access-Point
`FirmwareManager` das fest eingebaute, öffentliche Standardpasswort
`12345678`. SSID und IP-Adresse werden über die serielle Konsole ausgegeben;
das Passwort wird nicht protokolliert.

## ESP32 statt Server

| Typischer Server-Ansatz | ESP32 Shelly Firmware Manager |
|---|---|
| Zusätzliche Serverhardware oder vorhandenes System | Kompakter ESP32 als eigenständige Plattform |
| Betriebssystem/Laufzeitumgebung verwalten | Manager-Firmware direkt auf dem Gerät |
| Installation und Pflege einer Anwendung | Integrierte Weboberfläche |
| Zusätzliche Ressourcen im Heimnetz | Für den lokalen Betrieb im WLAN ausgelegt |

## Feedback und Wünsche

Fehler und konkrete Vorschläge bitte als [Issue](../../issues) einreichen;
Änderungen können als [Pull Request](../../pulls) vorgeschlagen werden.
Allgemeine Feature-Wünsche können auch im externen
[Feature-Board](https://uservoice.spottracker.de/board?id=da3a9862-2452-47f9-8814-234793cbb0c3)
eingetragen werden. GitHub und das Feature-Board sind optionale externe
Dienste; beim Öffnen gelten deren Datenschutzbedingungen.

## Projekt, Support und Mitwirkung

Der derzeitige Maintainer ist Björn Reichel. Das Projekt ist
maintainergeführt; der Maintainer entscheidet über Annahme von Beiträgen,
Umfang und Zeitpunkt von Releases. Es gibt keinen festen Release-Rhythmus,
keine garantierte Reaktionszeit für allgemeine Fragen und keine unabhängige
Governance oder unabhängige Freigabestelle. Veröffentlichte Änderungen
werden im Changelog beschrieben; Release-Artefakte erstellt der Maintainer.
Die Issue- und Pull-Request-Verläufe machen Vorschläge und Entscheidungen
nachvollziehbar. Details zu Erwartungen und Prüfungen stehen in
[CONTRIBUTING.md](CONTRIBUTING.md).

Hilfe bei Installation oder Einrichtung:
[support@spottracker.de](mailto:support@spottracker.de). Sicherheitslücken
bitte vertraulich und nicht als öffentliches Issue gemäß
[SECURITY.md](SECURITY.md) melden. Die Supportadresse ist ein Kontaktweg,
kein vom Gerät benötigter Laufzeitdienst.

## Lizenz

Der Quellstand in diesem Repository wird unter der Apache-Lizenz 2.0
lizenziert; siehe [LICENSE](LICENSE). Drittanbieter-Komponenten behalten ihre
jeweiligen Lizenzen und Hinweise; siehe [NOTICE](NOTICE).

Diese Lizenzänderung gilt nicht rückwirkend für bereits verteilte
Firmware-Binärdateien. Für ältere Downloads gelten die Bedingungen, die dem
jeweiligen Release beilagen. Die frühere EULA nennt ausdrücklich nur die
Versionen 1.3.2, 1.5.0 und 1.6.x; sie ist unter
[LICENSE-LEGACY-EULA.md](LICENSE-LEGACY-EULA.md) zur historischen Einordnung
aufbewahrt. Sie ist kein Lizenztext für den aktuellen Quellstand; daraus
werden keine Lizenzbedingungen für andere Versionen abgeleitet. Nutzung des
Quellcodes unter Apache-2.0 ist kostenfrei lizenziert; Hardware-, Internet-
oder optionale Drittanbietergebühren können trotzdem anfallen.

## Hinweis

Shelly ist eine Marke des jeweiligen Rechteinhabers. Dieses unabhängig
maintainergeführte Projekt ist keine offizielle Shelly-Software. Firmware-
Updates können bei Unterbrechung (z. B. Stromausfall) fehlschlagen. Es gibt
keine Sicherheits- oder Hardwarezertifizierung und keine Garantie für
Support oder Wiederherstellung.

## KI-Unterstützung

Diese Überarbeitung der Community-Dokumentation wurde mit GitHub Copilot
(Copilot SDK in VS Code) bei der Sichtung der Projektunterlagen und beim
Formulieren unterstützt. Die verfügbare Git-Historie dokumentiert die
KI-Werkzeuge und den Umfang früherer Entwicklungsarbeiten nicht vollständig;
eine verlässliche Aussage dazu ist daher nicht möglich. Der Maintainer bleibt
für Prüfung, Entscheidungen und veröffentlichte Änderungen verantwortlich.
Künftige Beiträge mit substantieller KI-Unterstützung sollen diese im
Pull Request nach [CONTRIBUTING.md](CONTRIBUTING.md) offenlegen.

---
> **Hinweis zum Projektstatus:** Der Quellstand in diesem Repository steht
> unter Apache-2.0. Das Gerät benötigt keinen Lizenz-, Konto- oder
> Projektserver und sendet keine Telemetrie. 
> 
> Lokale Verwaltung, Discovery und gespeicherte Inventare funktionieren ohne Internet. > Manager-Selbstupdates werden nur nach Nutzeraktion über signierte GitHub-Releases geprüft;
> 
> Shelly-Firmwarechecks laufen täglich sowie auf Anfrage und sprechen die
> Shellys im lokalen Netz an. Ein Shelly kann für den eigenen Firmwareabruf
> Internet benötigen. Details stehen in der
> [Netzwerk- und Datenflussübersicht](docs/network-and-privacy.md).
>
> Das Repository wird derzeit von einem Maintainer geführt. Beiträge sind
> willkommen, aber es gibt keine unabhängige oder neutrale Governance und
> keinen Anspruch auf eine große bestehende Community. Siehe
> [CONTRIBUTING.md](CONTRIBUTING.md).
