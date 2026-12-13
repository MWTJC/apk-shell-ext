# Probe OUR property page for clipped text at the current display DPI / system text size.
#
# Opens a properties dialog for an .apk, then walks the tabs until our page exists (comctl32
# creates page dialogs lazily, so the page only appears after its tab has been selected), and
# measures every control ON OUR PAGE: window rect in physical pixels (this process is per-monitor
# DPI aware) versus GetTextExtentPoint32 with the control's own font.
#   ClipV = text is taller than the control, ClipH = text is wider than it.
#
# Our page is recognised by the control IDs the DLL creates (1001..1010, see prop_page.cpp), so
# no other page is ever measured. Measuring someone else's page reports nonsense - Explorer's
# Security page has 28x28 checkbox cells that would always "clip".
#
#   powershell -ExecutionPolicy Bypass -File tools/probe-page.ps1 -ApkPath <path.apk>
#   powershell ... -TabIndex 1     :: hint: try this tab index first (default: all, in order)
#   powershell ... -KeepOpen       :: leave the dialog open (for a screenshot)
#
# Exit codes: 0 = no clipping, 1 = clipping found, 2 = our page not found / could not measure.
# Keep this file ASCII-only (Windows PowerShell 5.1 reads BOM-less files as ANSI).
param(
    [Parameter(Mandatory = $true)][string]$ApkPath,
    [int]$TabIndex = -1,
    [int]$WaitMs = 2500,
    [switch]$KeepOpen
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class ProbeDpi {
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
}
"@ -ErrorAction SilentlyContinue
[void][ProbeDpi]::SetProcessDpiAwarenessContext([IntPtr]-4)   # PER_MONITOR_AWARE_V2

Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public class ProbeWin {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
  public struct LOGFONT {
    public int lfHeight, lfWidth, lfEscapement, lfOrientation, lfWeight;
    public byte lfItalic, lfUnderline, lfStrikeOut, lfCharSet, lfOutPrecision, lfClipPrecision, lfQuality, lfPitchAndFamily;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string lfFaceName;
  }
  [StructLayout(LayoutKind.Sequential)] public struct SIZE { public int cx, cy; }
  public delegate bool EnumProc(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr p);
  [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumProc cb, IntPtr p);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("gdi32.dll", EntryPoint="GetObjectW", CharSet=CharSet.Unicode)] public static extern int GetFontObject(IntPtr obj, int size, ref LOGFONT lf);
  [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
  [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
  [DllImport("gdi32.dll")] public static extern IntPtr SelectObject(IntPtr dc, IntPtr obj);
  [DllImport("gdi32.dll", CharSet=CharSet.Unicode)] public static extern bool GetTextExtentPoint32W(IntPtr dc, string s, int n, out SIZE sz);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
}
"@

$script:LowId = 1001    # kIdList      (see src/propsheet/prop_page.cpp)
$script:HighId = 1010   # kIdSeparator

function Find-PropertiesDialog([string]$leaf) {
    $script:hits = New-Object System.Collections.ArrayList
    $cb = [ProbeWin+EnumProc]{
        param($h, $p)
        if (-not [ProbeWin]::IsWindowVisible($h)) { return $true }
        $sb = New-Object System.Text.StringBuilder 512
        [void][ProbeWin]::GetWindowTextW($h, $sb, 512)
        if ($sb.ToString().StartsWith($leaf)) { [void]$script:hits.Add($h) }
        return $true
    }
    [void][ProbeWin]::EnumWindows($cb, [IntPtr]::Zero)
    if ($script:hits.Count -eq 0) { return [IntPtr]::Zero }
    return $script:hits[0]
}

# Our page window = parent of the first control whose control ID is one of ours.
function Find-OurPage([IntPtr]$sheet) {
    $script:page = [IntPtr]::Zero
    $script:low = $script:LowId
    $script:high = $script:HighId
    $cb = [ProbeWin+EnumProc]{
        param($h, $p)
        $id = [ProbeWin]::GetDlgCtrlID($h)
        if ($id -ge $script:low -and $id -le $script:high) {
            $script:page = [ProbeWin]::GetParent($h)
            return $false
        }
        return $true
    }
    [void][ProbeWin]::EnumChildWindows($sheet, $cb, [IntPtr]::Zero)
    return $script:page
}

function Select-Tab([IntPtr]$sheet, [IntPtr]$tab, [int]$index) {
    [void][ProbeWin]::SendMessage($tab, 0x130C, [IntPtr]$index, [IntPtr]::Zero)   # TCM_SETCURSEL
    $nm = [System.Runtime.InteropServices.Marshal]::AllocHGlobal(32)
    [System.Runtime.InteropServices.Marshal]::WriteIntPtr($nm, [IntPtr]::Zero, $tab)
    [System.Runtime.InteropServices.Marshal]::WriteIntPtr($nm, [IntPtr][IntPtr]::Size, [IntPtr][ProbeWin]::GetDlgCtrlID($tab))
    [System.Runtime.InteropServices.Marshal]::WriteInt32($nm, ([IntPtr]::Size * 2), -551)   # TCN_SELCHANGE
    [void][ProbeWin]::SendMessage($sheet, 0x004E, [IntPtr][ProbeWin]::GetDlgCtrlID($tab), $nm)
    [System.Runtime.InteropServices.Marshal]::FreeHGlobal($nm)
    Start-Sleep -Milliseconds 900
}

$leaf = Split-Path -Leaf $ApkPath
$sh = New-Object -ComObject Shell.Application
$folder = $sh.Namespace((Split-Path -Parent (Resolve-Path -LiteralPath $ApkPath).Path))
$null = $folder.ParseName($leaf).InvokeVerb('properties')
Start-Sleep -Milliseconds $WaitMs

$sheet = Find-PropertiesDialog $leaf
if ($sheet -eq [IntPtr]::Zero) { Write-Host 'probe: properties dialog did not appear'; exit 2 }

$dpi = [ProbeWin]::GetDpiForWindow($sheet)
$hostFont = [ProbeWin]::SendMessage($sheet, 0x0031, [IntPtr]::Zero, [IntPtr]::Zero)
$lf = New-Object ProbeWin+LOGFONT
$hostH = 0
if ($hostFont -ne [IntPtr]::Zero -and [ProbeWin]::GetFontObject($hostFont, [System.Runtime.InteropServices.Marshal]::SizeOf($lf), [ref]$lf) -ne 0) {
    $hostH = $lf.lfHeight
}
Write-Host ("probe: dpi={0} hostFontHeight={1} face={2}" -f $dpi, $hostH, $lf.lfFaceName)

$tab = [ProbeWin]::FindWindowExW($sheet, [IntPtr]::Zero, 'SysTabControl32', $null)
if ($tab -eq [IntPtr]::Zero) { Write-Host 'probe: tab control not found'; exit 2 }
$count = [int][ProbeWin]::SendMessage($tab, 0x1304, [IntPtr]::Zero, [IntPtr]::Zero)   # TCM_GETITEMCOUNT

$page = Find-OurPage $sheet
$order = @()
if ($TabIndex -ge 0 -and $TabIndex -lt $count) { $order += $TabIndex }
for ($i = 0; $i -lt $count; $i++) { if ($order -notcontains $i) { $order += $i } }
$hit = -1
foreach ($i in $order) {
    if ($page -ne [IntPtr]::Zero) { break }
    Select-Tab $sheet $tab $i
    $page = Find-OurPage $sheet
    if ($page -ne [IntPtr]::Zero) { $hit = $i }
}
if ($page -eq [IntPtr]::Zero) {
    Write-Host ("probe: our page not found among {0} tabs (handler not registered or page failed to create)" -f $count)
    if (-not $KeepOpen) { [void][ProbeWin]::SendMessage($sheet, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) }
    exit 2
}
Write-Host ("probe: our page at tab index {0} of {1}" -f $hit, $count)

$script:rows = New-Object System.Collections.ArrayList
$walk = [ProbeWin+EnumProc]{
    param($h, $p)
    $cn = New-Object System.Text.StringBuilder 128
    [void][ProbeWin]::GetClassNameW($h, $cn, 128)
    $cls = $cn.ToString()
    if ($cls -notmatch '^(Static|Button|SysListView32)$') { return $true }
    $tb = New-Object System.Text.StringBuilder 512
    [void][ProbeWin]::GetWindowTextW($h, $tb, 512)
    $text = $tb.ToString()
    $r = New-Object ProbeWin+RECT
    [void][ProbeWin]::GetWindowRect($h, [ref]$r)
    $w = $r.Right - $r.Left
    $ht = $r.Bottom - $r.Top
    $font = [ProbeWin]::SendMessage($h, 0x0031, [IntPtr]::Zero, [IntPtr]::Zero)
    $l2 = New-Object ProbeWin+LOGFONT
    $fh = 0
    if ($font -ne [IntPtr]::Zero -and [ProbeWin]::GetFontObject($font, [System.Runtime.InteropServices.Marshal]::SizeOf($l2), [ref]$l2) -ne 0) { $fh = $l2.lfHeight }
    $tw = 0
    $th = 0
    if ($text.Length -gt 0) {
        $dc = [ProbeWin]::GetDC($h)
        if ($dc -ne [IntPtr]::Zero) {
            $old = if ($font -ne [IntPtr]::Zero) { [ProbeWin]::SelectObject($dc, $font) } else { [IntPtr]::Zero }
            $sz = New-Object ProbeWin+SIZE
            if ([ProbeWin]::GetTextExtentPoint32W($dc, $text, $text.Length, [ref]$sz)) { $tw = $sz.cx; $th = $sz.cy }
            if ($old -ne [IntPtr]::Zero) { [void][ProbeWin]::SelectObject($dc, $old) }
            [void][ProbeWin]::ReleaseDC($h, $dc)
        }
    }
    [void]$script:rows.Add([pscustomobject]@{
        Class = $cls; W = $w; H = $ht; FontH = $fh; TextW = $tw; TextH = $th
        ClipV = ($th -gt $ht); ClipH = ($tw -gt $w); Text = $text
    })
    return $true
}
[void][ProbeWin]::EnumChildWindows($page, $walk, [IntPtr]::Zero)

$script:rows | Where-Object { $_.H -gt 4 } | Format-Table -AutoSize `
    Class, W, H, FontH, TextH, ClipV, TextW, ClipH,
    @{ n = 'Text'; e = { if ($_.Text.Length -gt 24) { $_.Text.Substring(0, 24) } else { $_.Text } } } |
    Out-String -Width 200 | Write-Host

$clipped = @($script:rows | Where-Object { ($_.ClipV -or $_.ClipH) -and $_.H -gt 4 })
if (-not $KeepOpen) { [void][ProbeWin]::SendMessage($sheet, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) }

if ($clipped.Count -eq 0) { Write-Host 'probe: OK (no clipped text)'; exit 0 }
Write-Host ("probe: FAIL ({0} clipped)" -f $clipped.Count)
foreach ($c in $clipped) { Write-Host ("  {0} {1}x{2} text={3}x{4} '{5}'" -f $c.Class, $c.W, $c.H, $c.TextW, $c.TextH, $c.Text) }
exit 1
