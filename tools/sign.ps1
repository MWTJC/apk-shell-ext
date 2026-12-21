# Code signing helper for apk-shell-ext.
#
# Signs the payload binaries (out\<arch>\apkthumb.dll, apkprop.dll, apkinfo.exe)
# and/or the built installer with the Windows SDK signtool: Authenticode,
# SHA-256 digest, RFC 3161 timestamp.
#
# Certificate source (first match wins):
#   1) APKSX_SIGN_PFX            path to a .pfx file (+ APKSX_SIGN_PFX_PASSWORD)
#   2) APKSX_SIGN_THUMBPRINT     thumbprint of a cert in the Windows store
#                                (APKSX_SIGN_STORE=user|machine, default user)
#   3) nothing configured        -> prints "[sign] skipped ..." and exits 0;
#                                   -Require turns that into an error (CI tag builds)
#
# Optional: APKSX_SIGN_TIMESTAMP  RFC 3161 URL (default http://timestamp.digicert.com;
#                                 set to "none" to sign without a timestamp)
#
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools\sign.ps1 ^
#            -Target payload|installer|all -Arch x64 [-Require] [-Force]
#        -Files a.dll,b.exe signs exactly those files instead of a target set.
param(
  [ValidateSet('payload', 'installer', 'all')] [string]$Target = 'all',
  [ValidateSet('x64', 'arm64')] [string]$Arch = 'x64',
  [string[]]$Files = @(),
  [switch]$Require,
  [switch]$Force
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

function Fail([string]$Message) {
  Write-Host "[sign] ERROR: $Message"
  exit 1
}

function Find-SignTool {
  $cmd = Get-Command signtool.exe -ErrorAction SilentlyContinue
  if ($cmd) { return $cmd.Source }
  $candidates = @()
  try {
    $kits = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' `
        -ErrorAction Stop).KitsRoot10
    if ($kits) {
      $bin = Join-Path $kits 'bin'
      if (Test-Path $bin) {
        $candidates += Get-ChildItem $bin -Directory -ErrorAction SilentlyContinue |
          Sort-Object Name -Descending |
          ForEach-Object { Join-Path $_.FullName 'x64\signtool.exe' }
      }
    }
  } catch { }
  $candidates += @(
    'C:\Program Files (x86)\Windows Kits\10\bin\x64\signtool.exe',
    'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe'
  )
  foreach ($c in $candidates) { if (Test-Path $c) { return $c } }
  return $null
}

# ---- collect target files -------------------------------------------------
$targets = @()
if ($Files.Count -gt 0) {
  $targets += $Files
} else {
  if ($Target -eq 'payload' -or $Target -eq 'all') {
    $payloadDir = Join-Path $root "out\$Arch"
    foreach ($name in 'apkthumb.dll', 'apkprop.dll', 'apkinfo.exe') {
      $p = Join-Path $payloadDir $name
      if (-not (Test-Path $p)) { Fail "missing payload file: $p" }
      $targets += $p
    }
  }
  if ($Target -eq 'installer' -or $Target -eq 'all') {
    $dist = Join-Path $root 'out\dist'
    $setup = @()
    if (Test-Path $dist) {
      $setup = Get-ChildItem $dist -Filter "apk-shell-ext-setup-*-$Arch.exe" -File |
        Sort-Object LastWriteTime -Descending
    }
    if ($setup.Count -eq 0) { Fail "no installer found in $dist for $Arch (run tools\pack.cmd first)" }
    $targets += $setup[0].FullName
  }
}

# ---- certificate ----------------------------------------------------------
$certArgs = @()
if ($env:APKSX_SIGN_PFX) {
  if (-not (Test-Path $env:APKSX_SIGN_PFX)) { Fail "APKSX_SIGN_PFX not found: $env:APKSX_SIGN_PFX" }
  $certArgs += @('/f', $env:APKSX_SIGN_PFX)
  if ($env:APKSX_SIGN_PFX_PASSWORD) { $certArgs += @('/p', $env:APKSX_SIGN_PFX_PASSWORD) }
} elseif ($env:APKSX_SIGN_THUMBPRINT) {
  $certArgs += @('/sha1', $env:APKSX_SIGN_THUMBPRINT, '/s', 'My')
  if ($env:APKSX_SIGN_STORE -eq 'machine') { $certArgs += '/sm' }
} else {
  if ($Require) { Fail 'no certificate configured (APKSX_SIGN_PFX or APKSX_SIGN_THUMBPRINT)' }
  Write-Host '[sign] skipped: no certificate configured (APKSX_SIGN_PFX / APKSX_SIGN_THUMBPRINT)'
  exit 0
}

$signtool = Find-SignTool
if (-not $signtool) { Fail 'signtool.exe not found (install the Windows SDK)' }

$timestamp = $env:APKSX_SIGN_TIMESTAMP
if (-not $timestamp) { $timestamp = 'http://timestamp.digicert.com' }
$tsArgs = @()
if ($timestamp -ne 'none') { $tsArgs = @('/tr', $timestamp, '/td', 'SHA256') }

Write-Host "[sign] signtool: $signtool"
Write-Host "[sign] timestamp: $timestamp"

# ---- sign + verify --------------------------------------------------------
$signed = 0
foreach ($file in $targets) {
  if (-not (Test-Path $file)) { Fail "missing file: $file" }
  $leaf = Split-Path $file -Leaf
  if (-not $Force) {
    $existing = Get-AuthenticodeSignature -LiteralPath $file
    if ($existing.Status -eq 'Valid') {
      Write-Host "[sign] already signed: $leaf"
      continue
    }
  }
  $signArgs = @('sign', '/fd', 'SHA256') + $certArgs + $tsArgs + @($file)
  & $signtool @signArgs
  if ($LASTEXITCODE -ne 0) { Fail "signtool sign failed for $file (exit $LASTEXITCODE)" }
  $sig = Get-AuthenticodeSignature -LiteralPath $file
  $subject = ''
  if ($sig.SignerCertificate) { $subject = $sig.SignerCertificate.Subject }
  Write-Host "[sign] $leaf -> $($sig.Status) ($subject)"
  if ($Require -and $sig.Status -ne 'Valid') {
    Fail "signature not valid for $file`: $($sig.Status) $($sig.StatusMessage)"
  }
  $signed++
}

Write-Host "[sign] done ($signed file(s) signed)"
exit 0
