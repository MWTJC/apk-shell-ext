<#
.SYNOPSIS
    Register / unregister the APK thumbnail provider (M1: thumbnails only).

.DESCRIPTION
    Writes exactly the keys described in docs/architecture.md section 4 and nothing else:
      HKCR\.<ext>\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96} = <ThumbCLSID>
      HKCR\CLSID\{ThumbCLSID}\InprocServer32                     = apkthumb.dll, Apartment
      HKCR\.<ext>\shellex\PropertySheetHandlers\ApkInfo          = <PropCLSID>
      HKCR\SystemFileAssociations\.<ext>\shellex\...\ApkInfo     = <PropCLSID>
        (the second one is not redundant: Windows resolves property-sheet handlers on the file
         type's ProgID, so an extension-only registration disappears once the type gets one.
         See docs/adr/0012-propsheet-systemfileassociations.md.)
    Extensions default to apk + the multi-APK containers (xapk/apks/apkm, M4a).
    Pass -Extensions 'apk' to register only the plain extension.
    A JSON backup of every value we touch is written to
    %LOCALAPPDATA%\apk-shell-ext\install-backup.json so -Uninstall can restore the
    previous state exactly (V6: registry diff must be empty).

    Scope CurrentUser needs no admin rights (writes HKCU\Software\Classes, which Explorer
    honours). Scope LocalMachine needs an elevated shell (writes HKLM\Software\Classes).

    NOTE: keep this file ASCII-only. Windows PowerShell 5.1 decodes BOM-less files as ANSI,
    and non-ASCII comments can corrupt the following lines (seen in practice).

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File tools\register.ps1 -Install
    powershell -ExecutionPolicy Bypass -File tools\register.ps1 -Uninstall
#>
[CmdletBinding(DefaultParameterSetName = 'Install')]
param(
    [Parameter(ParameterSetName = 'Install')][switch]$Install,
    [Parameter(ParameterSetName = 'Uninstall')][switch]$Uninstall,
    [ValidateSet('CurrentUser', 'LocalMachine')][string]$Scope = 'CurrentUser',
    [ValidateSet('All', 'Thumb', 'Propsheet', 'Icons')][string]$Feature = 'All',
    [string[]]$Extensions = @('apk', 'xapk', 'apks', 'apkm', 'hap'),
    [string]$DllDir = '',
    [string]$IconDir = ''
)

$ErrorActionPreference = 'Stop'

$ThumbClsid = '{A7C4E1B0-5E8D-4C3A-9F2B-6D1C8E4A7B01}'
$ThumbHandlerId = '{E357FCCD-A995-4576-B01F-234630154E96}'
$PropClsid = '{A7C4E1B0-5E8D-4C3A-9F2B-6D1C8E4A7B02}'
$PropHandlerName = 'ApkInfo'
$RepoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)

if (-not $Install -and -not $Uninstall) { $Install = $true }
if ([string]::IsNullOrEmpty($DllDir)) { $DllDir = Join-Path $RepoRoot 'out\x64' }
if ([string]::IsNullOrEmpty($IconDir)) { $IconDir = Join-Path $RepoRoot 'icons' }
$DllPath = Join-Path $DllDir 'apkthumb.dll'
$PropDllPath = Join-Path $DllDir 'apkprop.dll'

# One icon file per extension family (architecture.md S2.4). From M5 on this is what
# tells APK / multi-APK / HAP apart in small-icon and list views, without loading any DLL.
$IconMap = @{
    'apk'  = 'apk.ico'
    'xapk' = 'apks.ico'
    'apks' = 'apks.ico'
    'apkm' = 'apks.ico'
    'hap'  = 'hap.ico'
}

$ClassesRoot = if ($Scope -eq 'CurrentUser') { 'HKCU:\Software\Classes' } else { 'HKLM:\Software\Classes' }
$BackupDir = Join-Path $env:LOCALAPPDATA 'apk-shell-ext'
$BackupFile = Join-Path $BackupDir 'install-backup.json'

function Ensure-Key([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force | Out-Null
    }
}

function Get-ValueOrDefault([string]$Path, [string]$Name) {
    if (-not (Test-Path -LiteralPath $Path)) { return $null }
    $item = Get-Item -LiteralPath $Path
    if ($null -eq $item) { return $null }
    return $item.GetValue($Name, $null)
}

function Read-BackupRecords {
    $records = @()
    if (-not (Test-Path -LiteralPath $BackupFile)) { return $records }
    $raw = Get-Content -LiteralPath $BackupFile -Raw -Encoding UTF8
    if ([string]::IsNullOrWhiteSpace($raw)) { return $records }
    $parsed = $raw | ConvertFrom-Json
    foreach ($p in @($parsed)) {
        foreach ($q in @($p)) {
            if ($null -ne $q -and $q.path -is [string] -and -not [string]::IsNullOrEmpty($q.path)) {
                $records += $q
            }
        }
    }
    return $records
}

function Save-Backup([hashtable]$Record) {
    if (-not (Test-Path -LiteralPath $BackupDir)) {
        New-Item -Path $BackupDir -ItemType Directory -Force | Out-Null
    }
    $records = @()
    foreach ($r in (Read-BackupRecords)) { $records += $r }
    $records += [pscustomobject]@{
        scope      = $Scope
        keyExisted = [bool]$Record.keyExisted
        path       = [string]$Record.path
        name       = [string]$Record.name
        oldValue   = $Record.oldValue
        newValue   = $Record.newValue
        stamp      = (Get-Date).ToString('o')
    }
    ConvertTo-Json -InputObject @($records) -Depth 6 | Set-Content -LiteralPath $BackupFile -Encoding UTF8
}

function Install-ThumbHandler {
    if (-not (Test-Path -LiteralPath $DllPath)) {
        throw "apkthumb.dll not found at $DllPath (run tools\build.cmd first, or pass -DllDir)"
    }
    $dllFull = (Resolve-Path -LiteralPath $DllPath).Path

    # 1) shell extension registration, per extension
    foreach ($ext in $Extensions) {
        $handlerKey = Join-Path $ClassesRoot ('.' + $ext + '\ShellEx\' + $ThumbHandlerId)

        $keyExisted = Test-Path -LiteralPath $handlerKey
        $oldValue = Get-ValueOrDefault $handlerKey ''
        Save-Backup @{ keyExisted = $keyExisted; path = $handlerKey; name = ''; oldValue = $oldValue; newValue = $ThumbClsid }

        Ensure-Key $handlerKey
        Set-ItemProperty -LiteralPath $handlerKey -Name '(default)' -Value $ThumbClsid
    }

    # 2) COM class registration
    $clsidKey = Join-Path $ClassesRoot ('CLSID\' + $ThumbClsid)
    $inprocKey = Join-Path $clsidKey 'InprocServer32'
    $keyExisted = Test-Path -LiteralPath $inprocKey
    $oldValue = Get-ValueOrDefault $inprocKey ''
    Save-Backup @{ keyExisted = $keyExisted; path = $inprocKey; name = ''; oldValue = $oldValue; newValue = $dllFull }

    Ensure-Key $clsidKey
    Set-ItemProperty -LiteralPath $clsidKey -Name '(default)' -Value 'APK Thumbnail Provider (apk-shell-ext)'
    Ensure-Key $inprocKey
    Set-ItemProperty -LiteralPath $inprocKey -Name '(default)' -Value $dllFull
    Set-ItemProperty -LiteralPath $inprocKey -Name 'ThreadingModel' -Value 'Apartment'

    Write-Host "[install] scope=$Scope"
    Write-Host "[install] $clsidKey -> $dllFull"
    foreach ($ext in $Extensions) {
        Write-Host "[install] .$ext ShellEx\$ThumbHandlerId -> $ThumbClsid"
    }
    Write-Host "[install] thumbnails registered. Restart Explorer (or clear the thumbnail cache) to see changes."
}

function Install-IconsHandler {
    if (-not (Test-Path -LiteralPath $IconDir)) {
        throw "icon directory not found at $IconDir (run: uv run --with pillow python tools\gen_icons.py)"
    }
    $iconFull = (Resolve-Path -LiteralPath $IconDir).Path

    foreach ($ext in $Extensions) {
        $leaf = $IconMap[$ext]
        if (-not $leaf) { continue }
        $ico = Join-Path $iconFull $leaf
        if (-not (Test-Path -LiteralPath $ico)) {
            throw "icon $ico missing (run tools\gen_icons.py)"
        }
        $key = Join-Path $ClassesRoot ('.' + $ext + '\DefaultIcon')
        $value = '"' + $ico + '",0'

        $keyExisted = Test-Path -LiteralPath $key
        $oldValue = Get-ValueOrDefault $key ''
        Save-Backup @{ keyExisted = $keyExisted; path = $key; name = ''; oldValue = $oldValue; newValue = $value }

        Ensure-Key $key
        Set-ItemProperty -LiteralPath $key -Name '(default)' -Value $value
        Write-Host "[install] .$ext DefaultIcon -> $value"
    }
}

function Notify-Shell {
    # Explorer caches file-type icons: tell it the associations changed (best effort).
    try {
        if (-not ('ApkShellExtShellNotify' -as [type])) {
            Add-Type -Namespace ApkShellExt -Name ShellNotify -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("shell32.dll")]
public static extern void SHChangeNotify(int eventId, int flags, System.IntPtr item1, System.IntPtr item2);
'@
        }
        [ApkShellExt.ShellNotify]::SHChangeNotify(0x08000000, 0, [System.IntPtr]::Zero, [System.IntPtr]::Zero)
        Write-Host "[install] SHChangeNotify(SHCNE_ASSOCCHANGED) sent"
    } catch {
        Write-Host "[install] SHChangeNotify failed (harmless): $($_.Exception.Message)"
    }
}

function Uninstall-Handler {
    # Remove only what we wrote; restore previous values recorded in the backup.
    foreach ($rec in (Read-BackupRecords)) {
        if ($rec.scope -ne $Scope) { continue }
        if ($rec.keyExisted -eq $true -and $null -ne $rec.oldValue) {
            if (Test-Path -LiteralPath $rec.path) {
                Set-ItemProperty -LiteralPath $rec.path -Name $rec.name -Value $rec.oldValue
                Write-Host "[uninstall] restored $($rec.path) -> $($rec.oldValue)"
            }
        } else {
            if (Test-Path -LiteralPath $rec.path) {
                Remove-Item -LiteralPath $rec.path -Recurse -Force
                Write-Host "[uninstall] removed $($rec.path)"
            }
        }
    }

    # Belt and braces: remove our own keys even when no backup exists.
    foreach ($ext in $Extensions) {
        $handlerKey = Join-Path $ClassesRoot ('.' + $ext + '\ShellEx\' + $ThumbHandlerId)
        if (Test-Path -LiteralPath $handlerKey) {
            Remove-Item -LiteralPath $handlerKey -Recurse -Force
            Write-Host "[uninstall] removed $handlerKey"
        }
        # Drop the parent only when it is an empty shell we created (V6: zero residue).
        $shellExKey = Join-Path $ClassesRoot ('.' + $ext + '\ShellEx')
        if (Test-Path -LiteralPath $shellExKey) {
            $kids = @(Get-ChildItem -LiteralPath $shellExKey -ErrorAction SilentlyContinue)
            if ($kids.Count -eq 0) {
                Remove-Item -LiteralPath $shellExKey -Force
                Write-Host "[uninstall] removed empty $shellExKey"
            }
        }
    }

    $clsidKey = Join-Path $ClassesRoot ('CLSID\' + $ThumbClsid)
    if (Test-Path -LiteralPath $clsidKey) {
        Remove-Item -LiteralPath $clsidKey -Recurse -Force
        Write-Host "[uninstall] removed $clsidKey"
    }

    # DefaultIcon (M5): restore from the backup above, plus a targeted sweep for keys that
    # still point at one of our icon files (pointing elsewhere means another app owns them).
    foreach ($ext in $Extensions) {
        $iconKey = Join-Path $ClassesRoot ('.' + $ext + '\DefaultIcon')
        $current = Get-ValueOrDefault $iconKey ''
        if ($null -ne $current -and ($current -match '\\(apk|apks|hap)\.ico')) {
            Remove-Item -LiteralPath $iconKey -Recurse -Force
            Write-Host "[uninstall] removed $iconKey"
        }
    }

    # Property sheet keys, both locations (belt and braces; the backup restore above usually did
    # it already). Empty parents are unwound level by level; a parent that still holds another
    # program's handler is left alone.
    if ($Feature -ne 'Thumb') {
        foreach ($ext in $Extensions) {
            foreach ($propKey in (PropSheetKeys $ext)) {
                if (Test-Path -LiteralPath $propKey) {
                    Remove-Item -LiteralPath $propKey -Recurse -Force
                    Write-Host "[uninstall] removed $propKey"
                }
                $handlersKey = Split-Path -Parent $propKey
                Remove-EmptyKey $handlersKey
                Remove-EmptyKey (Split-Path -Parent $handlersKey)
                if ($propKey -like '*\SystemFileAssociations\*') {
                    $sfExtKey = Split-Path -Parent (Split-Path -Parent $propKey)
                    Remove-EmptyKey $sfExtKey
                    Remove-EmptyKey (Split-Path -Parent $sfExtKey)
                }
            }
        }
        $propClsidKey = Join-Path $ClassesRoot ('CLSID\' + $PropClsid)
        if (Test-Path -LiteralPath $propClsidKey) {
            Remove-Item -LiteralPath $propClsidKey -Recurse -Force
            Write-Host "[uninstall] removed $propClsidKey"
        }
    }

    if (Test-Path -LiteralPath $BackupFile) { Remove-Item -LiteralPath $BackupFile -Force }
    Write-Host "[uninstall] done. Restart Explorer to drop the handler."
}

function PropSheetKeys([string]$Ext) {
    # Two locations on purpose (ADR-0012). Windows resolves property-sheet handlers on the file
    # type's ProgID: as soon as an extension has one (the user picked a "default app" for it),
    # an extension-only registration stops being called and the page silently disappears.
    # SystemFileAssociations coexists with a ProgID, and both together still give ONE page
    # (measured 2026-12-13).
    return @(
        (Join-Path $ClassesRoot ('.' + $Ext + '\shellex\PropertySheetHandlers\' + $PropHandlerName)),
        (Join-Path $ClassesRoot ('SystemFileAssociations\.' + $Ext + '\shellex\PropertySheetHandlers\' + $PropHandlerName))
    )
}

function Remove-EmptyKey([string]$Path) {
    # Drop a key only when nothing is left in it: another program's handler underneath stays.
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $kids = @(Get-ChildItem -LiteralPath $Path -ErrorAction SilentlyContinue)
    if ($kids.Count -gt 0) { return }
    $item = Get-Item -LiteralPath $Path -ErrorAction SilentlyContinue
    if ($null -eq $item) { return }
    if ($item.GetValueNames().Count -gt 0) { return }
    Remove-Item -LiteralPath $Path -Force
    Write-Host "[uninstall] removed empty $Path"
}

function Install-PropsheetHandler {
    if (-not (Test-Path -LiteralPath $PropDllPath)) {
        throw "apkprop.dll not found at $PropDllPath (run tools\build.cmd first, or pass -DllDir)"
    }
    $dllFull = (Resolve-Path -LiteralPath $PropDllPath).Path

    foreach ($ext in $Extensions) {
        foreach ($handlerKey in (PropSheetKeys $ext)) {
            $keyExisted = Test-Path -LiteralPath $handlerKey
            $oldValue = Get-ValueOrDefault $handlerKey ''
            Save-Backup @{ keyExisted = $keyExisted; path = $handlerKey; name = ''; oldValue = $oldValue; newValue = $PropClsid }
            Ensure-Key $handlerKey
            Set-ItemProperty -LiteralPath $handlerKey -Name '(default)' -Value $PropClsid
            Write-Host "[install] $handlerKey -> $PropClsid"
        }
    }

    $clsidKey = Join-Path $ClassesRoot ('CLSID\' + $PropClsid)
    $inprocKey = Join-Path $clsidKey 'InprocServer32'
    $keyExisted = Test-Path -LiteralPath $inprocKey
    $oldValue = Get-ValueOrDefault $inprocKey ''
    Save-Backup @{ keyExisted = $keyExisted; path = $inprocKey; name = ''; oldValue = $oldValue; newValue = $dllFull }

    Ensure-Key $clsidKey
    Set-ItemProperty -LiteralPath $clsidKey -Name '(default)' -Value 'APK Package Info Page (apk-shell-ext)'
    Ensure-Key $inprocKey
    Set-ItemProperty -LiteralPath $inprocKey -Name '(default)' -Value $dllFull
    Set-ItemProperty -LiteralPath $inprocKey -Name 'ThreadingModel' -Value 'Apartment'

    Write-Host "[install] scope=$Scope"
    Write-Host "[install] $clsidKey -> $dllFull"
}

function Remove-GlobalRegistrations {
    # Debugging often ends up with the handler also hung under HKCR\*\shellex or
    # AllFilesystemObjects "just to try it globally". That makes the property page show up on
    # EVERY file (the one WinRAR never does) and is not something the installer ever writes, so
    # both install and uninstall sweep it away. Only values that are exactly our own CLSIDs are
    # touched; other vendors' handlers are left alone.
    $groups = @('shellex\PropertySheetHandlers', ('ShellEx\' + $ThumbHandlerId))
    foreach ($target in @('*', 'AllFilesystemObjects')) {
        foreach ($group in $groups) {
            $root = Join-Path $ClassesRoot ($target + '\' + $group)
            if (-not (Test-Path -LiteralPath $root)) { continue }
            foreach ($child in @(Get-ChildItem -LiteralPath $root -ErrorAction SilentlyContinue)) {
                $value = $child.GetValue('', $null)
                if ($value -eq $PropClsid -or $value -eq $ThumbClsid) {
                    $keyPath = Join-Path $root $child.PSChildName
                    Remove-Item -LiteralPath $keyPath -Recurse -Force
                    Write-Host "[clean] removed global registration $keyPath -> $value"
                }
            }
        }
    }
}

if ($Uninstall) {
    Remove-GlobalRegistrations
    Uninstall-Handler
} else {
    if ($Feature -eq 'All' -or $Feature -eq 'Thumb') { Install-ThumbHandler }
    if ($Feature -eq 'All' -or $Feature -eq 'Propsheet') { Install-PropsheetHandler }
    if ($Feature -eq 'All' -or $Feature -eq 'Icons') { Install-IconsHandler }
    Remove-GlobalRegistrations
    Notify-Shell
}
