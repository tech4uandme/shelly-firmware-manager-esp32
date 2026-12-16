param(
  [Parameter(Mandatory = $true)][string]$ReleaseDirectory,
  [string]$ExpectedVersion,
  [string]$PrivateKeyPath,
  [string]$PublicKeyPath,
  [string]$OpenSSLPath
)

# Erzeugt die signierte Selbstupdate-Metadatendatei current.txt in einem
# Release-Verzeichnis (Step 6 des Firmware-Self-Update-Plans).
#
# Vertrag (Step 0): genau zwei Zeilen, LF-Zeilenenden, Zeile 1 bytegenau
# signiert mit ECDSA-P-256/SHA-256:
#   version=<v>;url=https://github.com/tech4uandme/shelly-firmware-manager-esp32/releases/download/v<v>/firmware.bin;sha256=<64-hex>;size=<bytes>;page=https://github.com/tech4uandme/shelly-firmware-manager-esp32/releases/tag/v<v>
#   <base64(DER-Signatur)>
#
# Der private Schluessel (update_metadata_priv.pem) bleibt gitignored und wird nie
# Teil des Releases. Ohne ihn scheitert dieses Skript mit Exit-Code 1.

$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "signing-common.ps1")
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $PrivateKeyPath) {
  $PrivateKeyPath = Join-Path $projectRoot "update_metadata_priv.pem"
}
if (-not $PublicKeyPath) {
  $PublicKeyPath = Join-Path $projectRoot "src\update_metadata_pub.pem"
}

# Obergrenze aus ota_4mb.csv: App-Slot 0x1E0000 = 1966080 Byte.
$maxFirmwareSize = 1966080
$tempDirectory = $null

try {
  $openSsl = Resolve-OpenSslExecutable -ExplicitPath $OpenSSLPath
  if (-not $openSsl) {
    throw "openssl is required for update metadata signing. It was not found on PATH or in a standard Git for Windows / OpenSSL installation. Install OpenSSL, add it to PATH, or pass -OpenSSLPath <path-to-openssl.exe>."
  }
  Write-Host "Using OpenSSL: $openSsl"
  if (-not (Test-Path -LiteralPath $PrivateKeyPath -PathType Leaf)) {
    throw "Private signing key not found: $PrivateKeyPath. Releases require update_metadata_priv.pem in the project root (gitignored)."
  }
  if (-not (Test-Path -LiteralPath $PublicKeyPath -PathType Leaf)) {
    throw "Public verification key not found: $PublicKeyPath (expected src/update_metadata_pub.pem)."
  }

  $releaseDir = (Resolve-Path -LiteralPath $ReleaseDirectory).Path
  $manifestPath = Join-Path $releaseDir "manifest.json"
  $firmwarePath = Join-Path $releaseDir "firmware.bin"
  if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
    throw "manifest.json not found in $releaseDir."
  }
  if (-not (Test-Path -LiteralPath $firmwarePath -PathType Leaf)) {
    throw "firmware.bin not found in $releaseDir."
  }

  $manifest = Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json
  $version = [string]$manifest.version
  if ($version -notmatch '^\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$') {
    throw "manifest.json version '$version' is not a semantic version such as 1.6.1."
  }
  if ($ExpectedVersion -and $version -ne $ExpectedVersion) {
    throw "manifest.json version '$version' does not match the expected release version '$ExpectedVersion'."
  }

  $hash = [string]$manifest.artifacts.'firmware.bin'
  if ($hash -notmatch '^[0-9a-f]{64}$') {
    throw "manifest.json artifacts.'firmware.bin' is not a 64-character lowercase SHA-256 hex string."
  }
  $actualHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $firmwarePath).Hash.ToLowerInvariant()
  if ($actualHash -ne $hash) {
    throw "firmware.bin SHA-256 ($actualHash) does not match manifest.json ($hash)."
  }

  $size = (Get-Item -LiteralPath $firmwarePath).Length
  if ($size -le 0 -or $size -gt $maxFirmwareSize) {
    throw "firmware.bin size $size bytes is outside the allowed range 1..$maxFirmwareSize (OTA app slot)."
  }

  # Exakte Feldreihenfolge aus Step 0; keine Leerzeichen um '=' oder ';'.
  $payload = "version=$version;url=https://github.com/tech4uandme/shelly-firmware-manager-esp32/releases/download/v$version/firmware.bin;sha256=$hash;size=$size;page=https://github.com/tech4uandme/shelly-firmware-manager-esp32/releases/tag/v$version"
  if ($payload -match '[^\x20-\x7E]') {
    throw "Update metadata payload contains non-ASCII characters."
  }

  $tempDirectory = Join-Path ([IO.Path]::GetTempPath()) ("sfm-update-metadata-" + [Guid]::NewGuid().ToString("N"))
  New-Item -ItemType Directory -Path $tempDirectory -Force | Out-Null
  $payloadPath = Join-Path $tempDirectory "payload.txt"
  $signaturePath = Join-Path $tempDirectory "sig.bin"
  [IO.File]::WriteAllText($payloadPath, $payload, [Text.UTF8Encoding]::new($false))

  & $openSsl dgst -sha256 -sign $PrivateKeyPath -out $signaturePath $payloadPath
  if ($LASTEXITCODE -ne 0) {
    throw "openssl signing failed (exit $LASTEXITCODE)."
  }
  $signature = [Convert]::ToBase64String([IO.File]::ReadAllBytes($signaturePath))

  $currentPath = Join-Path $releaseDir "current.txt"
  [IO.File]::WriteAllText($currentPath, "$payload`n$signature`n", [Text.Encoding]::ASCII)

  # Gegenprobe mit dem eingebetteten Public Key; bei Fehler abbrechen und
  # die unbrauchbare Datei entfernen.
  $verifyOutput = (& $openSsl dgst -sha256 -verify $PublicKeyPath -signature $signaturePath $payloadPath 2>&1 | Out-String).Trim()
  if ($LASTEXITCODE -ne 0 -or $verifyOutput -notmatch 'Verified OK') {
    Remove-Item -LiteralPath $currentPath -Force -ErrorAction SilentlyContinue
    throw "Signature verification against $PublicKeyPath failed: $verifyOutput"
  }

  $currentHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $currentPath).Hash.ToLowerInvariant()
  Write-Host "Update metadata signed: $currentPath (version $version, SHA-256 $currentHash)"
}
catch {
  Write-Error "Update metadata signing failed: $($_.Exception.Message)"
  exit 1
}
finally {
  if ($tempDirectory -and (Test-Path -LiteralPath $tempDirectory)) {
    Remove-Item -LiteralPath $tempDirectory -Recurse -Force -ErrorAction SilentlyContinue
  }
}
