# Mitwirken / Contributing

## Deutsch

Beiträge zu diesem maintainergeführten Projekt sind willkommen. Der aktuelle
Maintainer ist Björn Reichel. Es gibt keinen festen Review- oder Release-
Zeitplan; der Maintainer entscheidet, ob ein Beitrag angenommen wird und
wann ein Release erfolgt. Ein Pull Request ist ein Vorschlag, keine Zusage
zur Annahme.

### Fehler melden und Änderungen vorschlagen

- Fehler und allgemeine Vorschläge als [GitHub Issue](../../issues) melden.
- Änderungen als [Pull Request](../../pulls) einreichen und das zugehörige
  Issue verlinken, sofern vorhanden.
- Keine Zugangsdaten, WLAN-Konfigurationen, privaten Schlüssel,
  Geräte-Backups oder personenbezogenen Daten veröffentlichen.
- Sicherheitslücken nicht öffentlich melden. Bitte den vertraulichen Weg in
  [SECURITY.md](SECURITY.md) verwenden.

### Build, Tests und Pull Requests

Die CI verwendet Python 3.12.8 und PlatformIO Core 6.2.0. Aus einem frischen
Checkout lassen sich die gleichen Werkzeuge installieren und Prüfungen
ausführen:

```powershell
python -m pip install -r requirements-build.txt
python scripts/check_repository_hygiene.py
python -m unittest discover --start-directory scripts/tests --pattern "test_*.py" --verbose
python -m platformio test -e native
python -m platformio run -e esp32dev
```

Der native Unity-Test deckt ausgewählte hardwareunabhängige Kernlogik ab.
Der CI-Release-Trockenlauf baut die Firmware, prüft die freigegebene
Artefaktliste, Pfade, Manifestwerte und SHA-256-Prüfsummen. Dafür werden
keine Signaturschlüssel verwendet. Abhängigkeiten und der Upgradeprozess sind
in [docs/dependency-management.md](docs/dependency-management.md) beschrieben.

Vor einem Pull Request die betroffenen Bereiche prüfen und, soweit für die
Änderung anwendbar, diese Befehle aus dem Projektstamm ausführen:

```powershell
python -m platformio run -e esp32dev
python -m platformio test -e native
```

Im Pull Request kurz festhalten:

- Problem und vorgeschlagene Änderung;
- ausgeführte Builds und Tests sowie Ergebnisse;
- nötige Hardwaretests, die noch ausstehen;
- Auswirkungen auf Datenformat, Partitionen, Installation,
  Netzwerkverbindungen oder Release-Artefakte.

Kleine, klar abgegrenzte Änderungen erleichtern das Review. Bei Änderungen
an Speicherformaten, Update-/Backupabläufen, Netzwerkverhalten oder
Authentifizierung bitte Grenzen, Fehlerfälle und Wiederherstellung
beschreiben. Keine privaten Schlüssel, Zugangsdaten oder generierten
Release-Artefakte hinzufügen. Der Maintainer prüft vorgeschlagene Änderungen,
kann Anpassungen erbitten oder einen Beitrag schließen; eine Annahme oder
unabhängige Zweitprüfung ist nicht garantiert. Releases werden vom Maintainer
vorbereitet und veröffentlichte Änderungen im Changelog festgehalten; einen
festen Rhythmus oder eine unabhängige Freigabestelle gibt es nicht.

### Lizenz und Herkunft

Der Projektquellstand steht unter Apache-2.0; Drittanbieterbestandteile
behalten die in [NOTICE](NOTICE) und den Lizenzdateien genannten Bedingungen.
Mit dem Einreichen eines Beitrags bestätigen Beitragende, dass sie ihn
einreichen dürfen und stimmen zu, ihren Beitrag unter Apache-2.0 zur
Verfügung zu stellen. Eine Rechteübertragung wird nicht verlangt; es gibt
keine separate CLA. Fremde oder ungeklärte Inhalte dürfen nicht ohne
Berechtigung eingebracht werden. Lizenzfragen und größere Änderungen bitte
vorab in einem Issue besprechen.

### KI-Unterstützung

Wenn KI substanziell bei Entwurf, Implementierung, Tests oder wesentlichen
Dokumentationsänderungen geholfen hat, dies im Pull Request kurz angeben:
Werkzeug, Art der Unterstützung und was selbst geprüft oder getestet wurde.
Die beitragende Person bleibt für Korrektheit, Rechte und Sicherheit des
gesamten Beitrags verantwortlich; KI-Unterstützung ersetzt kein Review und
keine Tests. Routinemäßige Vervollständigungen müssen nicht einzeln
aufgeführt werden.

Keine personenbezogenen Chatprotokolle, vertraulichen Prompts, Zugangsdaten
oder privaten Projektinformationen veröffentlichen. Eine knappe Beschreibung
der Unterstützung genügt; Chatverläufe oder Prompts sind nicht erforderlich.

## English

Contributions to this maintainer-led project are welcome. The current
maintainer is Björn Reichel. There is no fixed review or release schedule;
the maintainer decides whether to accept a contribution and when to make a
release. A pull request is a proposal, not a promise of acceptance.

### Report an issue or propose a change

- Report bugs and general proposals as a [GitHub issue](../../issues).
- Submit changes as a [pull request](../../pulls), linking a related issue
  where applicable.
- Do not publish credentials, Wi-Fi configuration, private keys, device
  backups, or personal data.
- Do not report security vulnerabilities publicly. Use the confidential
  process in [SECURITY.md](SECURITY.md).

### Build, tests, and pull requests

CI uses Python 3.12.8 and PlatformIO Core 6.2.0. Install the same tools and
run the same checks from a fresh checkout:

```powershell
python -m pip install -r requirements-build.txt
python scripts/check_repository_hygiene.py
python -m unittest discover --start-directory scripts/tests --pattern "test_*.py" --verbose
python -m platformio test -e native
python -m platformio run -e esp32dev
```

The native Unity tests cover selected hardware-independent core logic. The
CI release dry run builds the firmware and checks the artifact allowlist,
paths, manifest values, and SHA-256 checksums. It does not use signing keys.
Dependencies and the upgrade process are documented in
[docs/dependency-management.md](docs/dependency-management.md).

Before submitting a pull request, inspect the affected areas and, where
applicable, run these commands from the repository root:

```powershell
python -m platformio run -e esp32dev
python -m platformio test -e native
```

In the pull request, briefly describe:

- the problem and proposed change;
- builds and tests run and their results;
- any required hardware tests that remain outstanding;
- effects on data formats, partitions, installation, network traffic, or
  release artifacts.

Small, focused changes make review easier. For changes to storage formats,
update/backup flows, network behavior, or authentication, describe relevant
boundaries, failure cases, and recovery. Do not add private keys,
credentials, or generated release artifacts. The maintainer reviews
proposed changes and may request revisions or close a contribution;
acceptance or an independent second review is not guaranteed. Releases are
prepared by the maintainer and published changes are recorded in the
changelog; there is no fixed cadence or independent release approval.

### License and provenance

The project source is licensed under Apache-2.0; third-party components
remain subject to the terms listed in [NOTICE](NOTICE) and the license files.
By submitting a contribution, you confirm that you are entitled to submit
it and agree to make it available under Apache-2.0. No copyright assignment
is requested and there is no separate CLA. Do not submit third-party or
uncleared material without permission. Please discuss licensing questions
and substantial changes in an issue before starting work.

### AI assistance

If AI substantially assisted with design, implementation, tests, or
significant documentation changes, briefly disclose this in the pull request:
the tool, how it was used, and what you personally reviewed or tested. The
contributor remains responsible for the correctness, provenance, and safety
of the entire contribution; AI assistance does not replace review or tests.
Routine autocomplete does not need to be listed individually.

Do not publish personal chat logs, confidential prompts, credentials, or
private project information. A concise description of the assistance is
enough; chat histories or prompts are not required.
