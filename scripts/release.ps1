param(
  [switch]$SkipUpdateMetadata,
  [string]$OpenSSLPath
)

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "signing-common.ps1")
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path

function Assert-NoControlCharacters {
  param(
    [Parameter(Mandatory = $true)][string]$Text,
    [Parameter(Mandatory = $true)][string]$Name
  )
  if ($Text -match '[\x00-\x08\x0B\x0C\x0E-\x1F]') {
    throw "$Name contains unexpected control characters."
  }
}

$status = & git -C $projectRoot status --porcelain --untracked-files=normal
if ($LASTEXITCODE -ne 0) {
  throw "Unable to inspect Git worktree."
}
if ($status) {
  throw "Release builds require a clean Git worktree. Commit or remove the changes first."
}
& python (Join-Path $PSScriptRoot "check_repository_hygiene.py")
if ($LASTEXITCODE -ne 0) {
  throw "Repository secret hygiene validation failed."
}

$version = (Get-Content (Join-Path $projectRoot "VERSION") -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$') {
  throw "VERSION must contain a semantic version such as 0.1.0."
}
$releaseTag = "v$version"
if (-not $SkipUpdateMetadata) {
  $tagRevisionOutput = & git -C $projectRoot rev-parse --verify --quiet "refs/tags/$releaseTag^{commit}"
  if ($LASTEXITCODE -ne 0) {
    throw "Signed releases require the version tag '$releaseTag' to exist."
  }
  $tagRevision = ($tagRevisionOutput | Out-String).Trim()
  $headRevision = (& git -C $projectRoot rev-parse HEAD).Trim()
  if ($LASTEXITCODE -ne 0) {
    throw "Unable to read the Git revision."
  }
  if ($tagRevision -ne $headRevision) {
    throw "Release tag '$releaseTag' must point to the checked-out source revision."
  }
}
$revision = (& git -C $projectRoot rev-parse --short=12 HEAD).Trim()
if ($LASTEXITCODE -ne 0) {
  throw "Unable to read the Git revision."
}

# Selbstupdate-Metadaten: Releases brauchen den gitignorten
# Signaturschluessel. Ohne ihn scheitert der Lauf, bevor gebaut wird.
$updateSigningKey = Join-Path $projectRoot "update_metadata_priv.pem"
if ($SkipUpdateMetadata) {
  Write-Warning "SkipUpdateMetadata is set: this run creates NO signed current.txt. The output is a local dry run only and must not be published as a firmware release."
}
else {
  if (-not (Test-Path $updateSigningKey -PathType Leaf)) {
    throw "Update metadata signing requires update_metadata_priv.pem in the project root (gitignored). Provide the key, or use -SkipUpdateMetadata for a local dry run only."
  }
  # Vor dem Build pruefen, damit ein fehlendes openssl nicht erst nach dem
  # Bau und nach Anlegen des Release-Verzeichnisses auffaellt.
  $resolvedOpenSsl = Resolve-OpenSslExecutable -ExplicitPath $OpenSSLPath
  if (-not $resolvedOpenSsl) {
    throw "openssl is required for signed update metadata. It was not found on PATH or in a standard Git for Windows / OpenSSL installation. Install OpenSSL, add it to PATH, or pass -OpenSSLPath <path-to-openssl.exe>."
  }
  Write-Host "OpenSSL for update metadata: $resolvedOpenSsl"
}

Push-Location $projectRoot
try {
  $platformioVersion = (& python -m platformio --version | Out-String).Trim()
  if ($LASTEXITCODE -ne 0) {
    throw "PlatformIO Core is unavailable; install the version documented in README.md."
  }
  if ($platformioVersion -notmatch '6\.2\.0') {
    throw "Expected PlatformIO Core 6.2.0, found '$platformioVersion'."
  }

  & python -m platformio run -e esp32dev -t clean
  if ($LASTEXITCODE -ne 0) {
    throw "PlatformIO clean failed."
  }
  & python -m platformio run -e esp32dev
  if ($LASTEXITCODE -ne 0) {
    throw "Release build failed."
  }
}
finally {
  Pop-Location
}

$buildDirectory = Join-Path (Join-Path (Join-Path $projectRoot ".pio") "build") "esp32dev"
$releaseDirectory = Join-Path $projectRoot "release"
$artifactDirectory = Join-Path $releaseDirectory "shelly-firmware-manager-v$version"
$archivePath = Join-Path $releaseDirectory "shelly-firmware-manager-v$version.zip"
if (Test-Path $artifactDirectory) {
  throw "Release output already exists: $artifactDirectory. Review or move it before retrying."
}
if (Test-Path $archivePath) {
  throw "Release archive already exists: $archivePath. Review or move it before retrying."
}
$artifactNames = @("bootloader.bin", "partitions.bin", "firmware.bin")
foreach ($name in $artifactNames) {
  $source = Join-Path $buildDirectory $name
  if (-not (Test-Path $source -PathType Leaf)) {
    throw "Expected build artifact is missing: $source"
  }
}
New-Item -ItemType Directory -Path $artifactDirectory -Force | Out-Null
foreach ($name in $artifactNames) {
  $source = Join-Path $buildDirectory $name
  Copy-Item -LiteralPath $source -Destination (Join-Path $artifactDirectory $name)
}

$licenseFiles = @(
  "LICENSE",
  "NOTICE"
)
$licenseFiles += [System.IO.Path]::Combine("LICENSES", "LGPL-2.1.txt")
foreach ($name in $licenseFiles) {
  $source = Join-Path $projectRoot $name
  if (-not (Test-Path $source -PathType Leaf)) {
    throw "Required license file is missing: $source"
  }
  $destination = Join-Path $artifactDirectory $name
  $destinationDirectory = Split-Path -Parent $destination
  New-Item -ItemType Directory -Path $destinationDirectory -Force | Out-Null
  Copy-Item -LiteralPath $source -Destination $destination
}

$hashes = [ordered]@{}
foreach ($name in $artifactNames) {
  $hashes[$name] = (Get-FileHash -Algorithm SHA256 `
    -LiteralPath (Join-Path $artifactDirectory $name)).Hash.ToLowerInvariant()
}
$manifest = [ordered]@{
  version = $version
  gitRevision = $revision
  buildEnvironment = "esp32dev"
  board = "esp32-c6-devkitc-1"
  platformioCore = "6.2.0"
  artifacts = $hashes
}
$manifestJson = $manifest | ConvertTo-Json -Depth 4
[System.IO.File]::WriteAllText(
  (Join-Path $artifactDirectory "manifest.json"),
  $manifestJson + [Environment]::NewLine,
  (New-Object System.Text.UTF8Encoding($false))
)

$checksums = foreach ($name in $artifactNames) {
  "$($hashes[$name])  $name"
}
$checksums | Set-Content -LiteralPath (Join-Path $artifactDirectory "SHA256SUMS.txt") -Encoding ASCII

$changelog = Get-Content -LiteralPath (Join-Path $projectRoot "CHANGELOG.md") -Raw
$releaseNotesPattern = "(?ms)^##\s+$([Regex]::Escape($version))\s*\r?\n(?<body>.*?)(?=^##\s|\z)"
$releaseNotesMatch = [Regex]::Match($changelog, $releaseNotesPattern)
if (-not $releaseNotesMatch.Success -or -not $releaseNotesMatch.Groups["body"].Value.Trim()) {
  throw "CHANGELOG.md must contain non-empty release notes for version $version."
}
$releaseNotes = "# Release notes for v$version`r`n`r`n"
$releaseNotes += $releaseNotesMatch.Groups["body"].Value.Trim() + "`r`n"
[System.IO.File]::WriteAllText(
  (Join-Path $artifactDirectory "RELEASE-NOTES.md"),
  $releaseNotes,
  (New-Object System.Text.UTF8Encoding($false))
)

# Signierte Selbstupdate-Metadaten erzeugen. current.txt wird bewusst nicht
# in SHA256SUMS.txt aufgenommen: die Datei ist selbst signiert, und eine
# Aufnahme wuerde den Script-Ablauf zyklisch machen. Ihr SHA-256 wird im
# Release-Log ausgegeben.
if (-not $SkipUpdateMetadata) {
  & (Join-Path $PSScriptRoot "sign_update_metadata.ps1") `
    -ReleaseDirectory $artifactDirectory -ExpectedVersion $version `
    -OpenSSLPath $resolvedOpenSsl
  if ($LASTEXITCODE -ne 0) {
    throw "Update metadata signing failed."
  }
}

$installationGuide = @'
# Installation – Shelly Firmware Manager v__VERSION__

Diese Anleitung gilt für ein ESP32-C6-Board mit 4 MB Flash und die mit
diesem Release gelieferte Partitionstabelle. Boardrevision und Flashgröße
vor dem Flashen prüfen. Die Firmware ist ein Prototyp und nicht
hardwarezertifiziert.

## Sicherheit vor der Installation

Weboberfläche und OTA verwenden unverschlüsseltes HTTP. Der Setup-Access-Point
hat das öffentliche Standardpasswort `12345678`. Sofort ein langes,
einzigartiges Manager-Passwort einrichten, das Gerät nur in einem
vertrauenswürdigen und nicht aus dem Internet erreichbaren WLAN verwenden
und Backuparchive wie Geheimnisse behandeln.

## Prüfsummen prüfen

In PowerShell im Verzeichnis dieser Anleitung:

```powershell
Get-FileHash -Algorithm SHA256 .\bootloader.bin
Get-FileHash -Algorithm SHA256 .\partitions.bin
Get-FileHash -Algorithm SHA256 .\firmware.bin
```

Die ausgegebenen SHA-256-Werte mit den Einträgen in `SHA256SUMS.txt`
vergleichen. Nur unveränderte Artefakte installieren.

## Erstinstallation auf einem frischen ESP32-C6 (USB)

1. `esptool` in der dokumentierten Version installieren, falls es noch
   nicht verfügbar ist:

   ```powershell
   python -m pip install esptool==4.8.9
   ```

2. Board per USB anschließen und den COM-Port im Windows-Gerätemanager
   ermitteln. `COMx` im folgenden Befehl durch diesen Port ersetzen.
3. Das Board in den ROM-Bootloader versetzen, falls der Upload nicht
   automatisch startet. Bei vielen Boards: BOOT gedrückt halten, RESET
   kurz drücken und BOOT beim Start des Befehls loslassen.
4. Im Verzeichnis dieser Anleitung ausführen:

   ```powershell
   python -m esptool --chip esp32c6 --port COMx write_flash 0x0 .\bootloader.bin 0x8000 .\partitions.bin 0x10000 .\firmware.bin
   ```

5. Nach dem Neustart mit dem WLAN `FirmwareManager` verbinden
   (Passwort `12345678`), `http://192.168.4.1/` öffnen und die
   WLAN- sowie Manager-Zugangsdaten einrichten. Danach ist das Dashboard
   unter der vom Router vergebenen IP-Adresse erreichbar.

Die Firmware startet keine regelmäßigen Manager-Updateprüfungen und sendet
keine Telemetrie. Shelly-Firmwarechecks laufen täglich und zusätzlich nach
Nutzeraktion; bei nicht erreichbarer Firmwarequelle zeigt ein automatischer
Check keinen Fehler an. Manager-Updatechecks benötigen eine Nutzeraktion und
Internetzugang zu GitHub. Shelly-Geräte können für ihren eigenen
Firmwareabruf eine Herstellerquelle benötigen. Lokale Verwaltung und
Discovery funktionieren ohne Internet.

Es wird kein vollständiges Löschen des Flashs ausgeführt. Die
Flashadressen und Partitionstabelle sind für die konfigurierte
4-MB-ESP32-C6-Konfiguration vorgesehen.

Geräte mit der bisherigen Partitionstabelle (1,75-MiB-App-Slots, LittleFS ab
`0x390000`) brauchen diesen vollständigen Flash; ein reines Firmwareupdate
übernimmt die neue Partitionierung nicht. Vorher Konfiguration, Geräteliste
und BLE-Inventar exportieren. Die Updatehistorie lässt sich nicht exportieren
und geht verloren, weil die Datenpartition nach `0x3D0000` verschoben wurde.

## Firmwareupdate per OTA

OTA setzt voraus, dass der Manager bereits läuft und vom Browser im selben
vertrauenswürdigen lokalen Netzwerk erreichbar ist.

1. Prüfsumme von `firmware.bin` wie oben beschrieben prüfen.
2. Im Browser `http://<IP-Adresse-des-Managers>/update` öffnen und mit
   den Manager-Zugangsdaten anmelden.
3. `firmware.bin` aus diesem Release auswählen und den Upload starten.
   Nur `firmware.bin` verwenden, nicht `bootloader.bin` oder
   `partitions.bin`.
4. Die Erfolgsmeldung abwarten; der ESP32 startet anschließend neu.

Der OTA-Upload schreibt den inaktiven App-Slot und erhält die
LittleFS-Konfiguration. Das Firmware-Image muss in den OTA-App-Slot der
Partitionstabelle passen (1,875 MiB).

## Firmwareupdate per USB

1. `firmware.bin` prüfen und den COM-Port des Boards ermitteln.
2. Board bei Bedarf wie oben beschrieben in den ROM-Bootloader versetzen.
3. Im Verzeichnis dieser Anleitung nur die Firmwarepartition aktualisieren:

   ```powershell
   python -m esptool --chip esp32c6 --port COMx write_flash 0x10000 .\firmware.bin
   ```

Bootloader und Partitionstabelle werden dabei nicht neu geschrieben;
LittleFS mit Konfiguration und Gerätedaten bleibt erhalten. Diese Methode
setzt voraus, dass auf dem Board bereits die zu diesem Release passende
Partitionstabelle installiert ist. Für eine Erstinstallation stattdessen
die vollständigen Schritte oben ausführen.

## Sicherheitshinweis

Die Weboberfläche und der OTA-Upload verwenden in dieser Firmware
unverschlüsseltes HTTP. OTA nur in einem vertrauenswürdigen lokalen Netz
verwenden. Manuelles OTA prüft keine Release-Signatur oder unabhängigen
Hash; nur Dateien aus einer vertrauenswürdigen Quelle installieren und
SHA-256-Werte mit einer unabhängigen Angabe vergleichen.
'@

$installationGuideEn = @'
# Installation – Shelly Firmware Manager v__VERSION__

This guide applies to an ESP32-C6 board with 4 MB flash and the partition
table shipped with this release. Check the board revision and flash size
before flashing. The firmware is a prototype and not hardware-certified.

## Security before installation

The web interface and OTA use unencrypted HTTP. The setup access point has
the public default password `12345678`. Immediately set a long, unique
manager password, use the device only on a trusted Wi-Fi network that is not
reachable from the Internet, and treat backup archives as secrets.

## Verify checksums

In PowerShell, in the directory containing this guide:

```powershell
Get-FileHash -Algorithm SHA256 .\bootloader.bin
Get-FileHash -Algorithm SHA256 .\partitions.bin
Get-FileHash -Algorithm SHA256 .\firmware.bin
```

Compare the printed SHA-256 values with the entries in `SHA256SUMS.txt`.
Install only unmodified artifacts.

## First installation on a fresh ESP32-C6 (USB)

1. Install `esptool` in the documented version if it is not yet
   available:

   ```powershell
   python -m pip install esptool==4.8.9
   ```

2. Connect the board via USB and determine the COM port in Windows Device
   Manager. Replace `COMx` in the following command with that port.
3. Put the board into the ROM bootloader if the upload does not start
   automatically. On many boards: hold BOOT, press RESET briefly, and
   release BOOT when the command starts.
4. Run the following in the directory containing this guide:

   ```powershell
   python -m esptool --chip esp32c6 --port COMx write_flash 0x0 .\bootloader.bin 0x8000 .\partitions.bin 0x10000 .\firmware.bin
   ```

5. After the reboot, connect to the Wi-Fi network `FirmwareManager`
   (password `12345678`), open `http://192.168.4.1/`, and set up the
   Wi-Fi and manager credentials. The dashboard is then available at the
   IP address assigned by your router.

The firmware does not perform periodic manager update checks and sends no
telemetry. Shelly firmware checks run daily and also on user action; an
automatic check does not show an error when its firmware source is
unreachable. Manager update checks require user action and Internet access to
GitHub. Shelly devices may need a manufacturer source for their own firmware
downloads. Local management and discovery work without Internet access.

The flash is not fully erased. The flash addresses and partition table are
intended for the configured 4 MB ESP32-C6 configuration.

Devices with the previous partition table (1.75 MiB app slots, LittleFS at
`0x390000`) need this full flash; a firmware-only update does not install the
new partition layout. Export configuration, device list, and BLE inventory
first. The update history cannot be exported and will be lost because the
data partition moves to `0x3D0000`.

## Firmware update via OTA

OTA requires the manager to be running and reachable from a browser in the
same trusted local network.

1. Verify the checksum of `firmware.bin` as described above.
2. Open `http://<manager-ip-address>/update` in the browser and sign in
   with the manager credentials.
3. Select `firmware.bin` from this release and start the upload.
   Use only `firmware.bin`, not `bootloader.bin` or `partitions.bin`.
4. Wait for the success message; the ESP32 then reboots.

The OTA upload writes the inactive app slot and preserves the LittleFS
configuration. The firmware image must fit into the OTA app slot of the
partition table (1.875 MiB).

## Firmware update via USB

1. Verify `firmware.bin` and determine the COM port of the board.
2. If necessary, put the board into the ROM bootloader as described above.
3. In the directory containing this guide, update only the firmware
   partition:

   ```powershell
   python -m esptool --chip esp32c6 --port COMx write_flash 0x10000 .\firmware.bin
   ```

The bootloader and partition table are not rewritten; LittleFS with the
configuration and device data is preserved. This method requires the
partition table matching this release to be already installed on the board.
For a first installation, use the full steps above instead.

## Security notice

The web interface and OTA upload use unencrypted HTTP in this firmware.
Use OTA only in a trusted local network. Manual OTA does not verify a
release signature or independent hash; install files only from a trusted
source and compare SHA-256 values with an independent reference.
'@

$installationGuide = $installationGuide.Replace("__VERSION__", $version)
$installationGuideEn = $installationGuideEn.Replace("__VERSION__", $version)
Assert-NoControlCharacters -Text $installationGuide -Name "Installation guide"
Assert-NoControlCharacters -Text $installationGuideEn -Name "English installation guide"
$installationGuidePath = Join-Path $artifactDirectory "INSTALLATION.md"
$installationGuideEnPath = Join-Path $artifactDirectory "INSTALLATION.en.md"
$utf8WithBom = New-Object System.Text.UTF8Encoding($true)
[System.IO.File]::WriteAllText(
  $installationGuidePath,
  $installationGuide,
  $utf8WithBom
)
[System.IO.File]::WriteAllText(
  $installationGuideEnPath,
  $installationGuideEn,
  $utf8WithBom
)

$hygieneArguments = @(
  (Join-Path $PSScriptRoot "check_release_artifacts.py"),
  "--release-dir", $artifactDirectory,
  "--project-root", $projectRoot,
  "--archive-path", $archivePath
)
if (-not $SkipUpdateMetadata) {
  $hygieneArguments += "--require-current"
}
& python @hygieneArguments
if ($LASTEXITCODE -ne 0) {
  throw "Release artifact hygiene validation failed."
}

if ($SkipUpdateMetadata) {
  Write-Host "Release artifacts created at $artifactDirectory and $archivePath (local dry run without signed current.txt; do not publish)"
}
else {
  Write-Host "Release artifacts created at $artifactDirectory and $archivePath (signed current.txt)"
}
