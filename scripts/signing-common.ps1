# Gemeinsame OpenSSL-Auflösung für Release- und Signaturskript.
#
# Git for Windows liefert openssl.exe in usr\bin bzw. mingw64\bin mit, diese
# Verzeichnisse liegen aber nicht im Standard-PATH. Die Auflösung bleibt
# bewusst einfach: expliziter Pfad > PATH > bekannte Installationsordner.

function Resolve-OpenSslExecutable {
  param([string]$ExplicitPath)

  if ($ExplicitPath) {
    if (-not (Test-Path -LiteralPath $ExplicitPath -PathType Leaf)) {
      throw "OpenSSL executable not found: $ExplicitPath"
    }
    return (Resolve-Path -LiteralPath $ExplicitPath).Path
  }

  $fromPath = Get-Command openssl -CommandType Application -ErrorAction SilentlyContinue
  if ($fromPath) {
    return $fromPath.Source
  }

  $candidates = [System.Collections.Generic.List[string]]::new()

  # git.exe liegt bei Git for Windows in <root>\cmd (manchmal auch in
  # <root>\mingw64\bin oder <root>\usr\bin). Zwei Ebenen nach oben führen
  # in allen Fällen zur Installationswurzel.
  $gitCommand = Get-Command git -CommandType Application -ErrorAction SilentlyContinue
  if ($gitCommand) {
    $gitRoot = Split-Path -Parent (Split-Path -Parent $gitCommand.Source)
    if ($gitRoot) {
      @(
        "usr\bin\openssl.exe",
        "mingw64\bin\openssl.exe",
        "mingw32\bin\openssl.exe"
      ) | ForEach-Object { $candidates.Add((Join-Path $gitRoot $_)) }
    }
  }

  $roots = @($env:ProgramFiles, ${env:ProgramFiles(x86)}, $env:LOCALAPPDATA, $env:ProgramData, $env:USERPROFILE)
  foreach ($root in $roots) {
    if (-not $root) { continue }
    @(
      "Git\usr\bin\openssl.exe",
      "Git\mingw64\bin\openssl.exe",
      "Git\mingw32\bin\openssl.exe",
      "Programs\Git\usr\bin\openssl.exe",
      "Programs\Git\mingw64\bin\openssl.exe",
      "OpenSSL-Win64\bin\openssl.exe",
      "OpenSSL-Win32\bin\openssl.exe",
      "OpenSSL\bin\openssl.exe",
      "chocolatey\bin\openssl.exe",
      "scoop\shims\openssl.exe"
    ) | ForEach-Object { $candidates.Add((Join-Path $root $_)) }
  }

  foreach ($candidate in $candidates) {
    if ($candidate -and (Test-Path -LiteralPath $candidate -PathType Leaf)) {
      return (Resolve-Path -LiteralPath $candidate).Path
    }
  }
  return $null
}
