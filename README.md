# Shelly Firmware Manager (ESP32-C6)

**🇩🇪 Deutsch** · [🇬🇧 English below](#-english)

Lokaler Firmware-Manager für **Shelly Gen1–Gen4**, der direkt auf einem **ESP32-C6** läuft. Kein Server, kein Raspberry Pi, keine Cloud, keine Kosten.

🌐 Website: [spottracker.de](https://www.spottracker.de) · 📥 [Downloads](https://spottracker.de/downloads) · 💡 [Feature-Wunsch einreichen](https://uservoice.spottracker.de/board?id=da3a9862-2452-47f9-8814-234793cbb0c3)

<!-- Screenshot einfügen, z. B.: -->
<!-- ![Dashboard](docs/dashboard-overview.png) -->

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
| Internet | Nur für Prüfung und Download neuer Shelly-Firmware erforderlich. Verwaltung und Geräteerkennung laufen lokal. |

## Installation

1. ZIP-Archiv aus den [Releases](../../releases) oder von [spottracker.de/downloads](https://spottracker.de/downloads) herunterladen.
2. Archiv entpacken.
3. Der Schritt-für-Schritt-Anleitung in **`INSTALLATION.md`** folgen (Firmware auf den ESP32-C6 flashen).
4. ESP32 per USB mit Strom versorgen und mit dem WLAN verbinden.
5. Weboberfläche im Browser öffnen, Shellys erkennen lassen, Firmwarestände prüfen.

Hilfe beim Flashen oder bei der Einrichtung: [support@spottracker.de](mailto:support@spottracker.de)

## ESP32 statt Server

| Typischer Server-Ansatz | ESP32 Shelly Firmware Manager |
|---|---|
| Zusätzliche Serverhardware oder vorhandenes System | Kompakter ESP32 als eigenständige Plattform |
| Betriebssystem/Laufzeitumgebung verwalten | Manager-Firmware direkt auf dem Gerät |
| Installation und Pflege einer Anwendung | Integrierte Weboberfläche |
| Zusätzliche Ressourcen im Heimnetz | Für den lokalen Betrieb im WLAN ausgelegt |

## Feedback und Wünsche

Es fehlt ein Feature? Trag es im [Feature-Board](https://uservoice.spottracker.de/board?id=da3a9862-2452-47f9-8814-234793cbb0c3) ein oder erstelle ein [Issue](../../issues).

## Lizenz

<!-- Lizenz hier eintragen, z. B. MIT, oder den tatsächlichen Nutzungsstatus beschreiben -->
Kostenlos nutzbar. Details siehe [LICENSE](LICENSE).

## Hinweis

Shelly ist eine Marke des jeweiligen Rechteinhabers. Dieses Projekt ist ein unabhängiges Community-Projekt und keine offizielle Shelly-Software. Firmware-Updates können bei Unterbrechung (z. B. Stromausfall) fehlschlagen. Nutzung auf eigene Verantwortung.

---

# 🇬🇧 English

Local firmware manager for **Shelly Gen1–Gen4** devices that runs directly on an **ESP32-C6**. No server, no Raspberry Pi, no cloud, no cost.

🌐 Website: [spottracker.de/en](https://spottracker.de/en/) · 📥 [Downloads](https://spottracker.de/en/downloads) · 💡 [Request a feature](https://uservoice.spottracker.de/board?id=da3a9862-2452-47f9-8814-234793cbb0c3)

## The problem

If you run many Shelly devices, you usually check firmware versions one device at a time, in the app or in each device's web UI. That is tedious and hard to keep track of. Setting up a separate server (Docker, Raspberry Pi, PC) is overkill for many home networks.

## The solution

The Shelly Firmware Manager runs as firmware on a small ESP32-C6 board. It discovers Shelly devices on your local Wi-Fi and shows firmware versions and available updates in its own web interface, from which you can start updates.

## Features

- 🔍 **Automatic discovery** of Wi-Fi Shellys on your local network
- 🔄 **Firmware overview**: installed and available version per device, update status at a glance
- ⬆️ **Start updates** directly from the web interface
- 📡 **Wi-Fi and BLE inventory**: detected BLE devices (incl. BTHome filter) are listed
- 🛠️ **Device management**: filter, add devices manually, per-device details and status
- 🕘 **Update history** with device, target version and result
- 🖥️ **Built-in web interface**, served by the ESP32 itself (access via a browser on the same network)

## Requirements

| What | Details |
|---|---|
| Hardware | ESP32-C6 with 4 MB flash (developed and tested). Other compatible ESP32 boards will likely work too. |
| Network | Local Wi-Fi, browser device on the same network |
| Shelly | Gen1 to Gen4 |
| Internet | Only needed to check for and download new Shelly firmware. Device management and discovery run locally. |

## Installation

1. Download the ZIP archive from the [Releases](../../releases) or from [spottracker.de/en/downloads](https://spottracker.de/en/downloads).
2. Unzip it.
3. Follow the step-by-step guide in **`INSTALLATION.md`** (flash the firmware to your ESP32-C6).
4. Power the ESP32 via USB and connect it to your Wi-Fi.
5. Open the web interface in your browser, let it discover your Shellys and check firmware versions.

Need help flashing or setting up? Contact [support@spottracker.de](mailto:support@spottracker.de)

## ESP32 instead of a server

| Typical server approach | ESP32 Shelly Firmware Manager |
|---|---|
| Extra server hardware or an existing system | Compact ESP32 as a standalone platform |
| Maintain OS / runtime | Manager firmware runs directly on the device |
| Install and maintain an application | Built-in web interface |
| Extra resources in your home network | Designed for local operation on Wi-Fi |

## Feedback

Missing a feature? Add it to the [feature board](https://uservoice.spottracker.de/board?id=da3a9862-2452-47f9-8814-234793cbb0c3) or open an [issue](../../issues).

## License

<!-- Add license here, e.g. MIT, or describe the actual usage terms -->
Free to use. See [LICENSE](LICENSE) for details.

## Disclaimer

Shelly is a trademark of its respective owner. This is an independent community project and not official Shelly software. Firmware updates can fail if interrupted (e.g. power loss). Use at your own risk.

