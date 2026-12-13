# End-to-end test of the click panel: the real BatteryHub.exe through its entry point, driven with real pointer
# input (kept inside the panel; the cursor is put back afterwards) and keys sent to the panel window only.
# Checks what a person sees (hover, pages, tabs) and what the app does (settings saved to the registry).
#
# Needs an interactive desktop and at least one device with a battery reading; no other BatteryHub may be
# running. HKCU\Software\WirelessBattery is saved first and restored at the end, whatever happens.
#
#   powershell -ExecutionPolicy Bypass -File tests\e2e\panel_e2e.ps1 [-Exe path\to\BatteryHub.exe]
param([string]$Exe = (Join-Path $PSScriptRoot '..\..\BatteryHub.exe'))
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path

Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Runtime.InteropServices;
public static class E2E {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct PT { public int X, Y; }
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out PT p);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, int d, IntPtr e);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  public static string Foreground() {
    IntPtr h = GetForegroundWindow(); var sb = new StringBuilder(64); GetClassNameW(h, sb, 64); uint p; GetWindowThreadProcessId(h, out p);
    string name = "?"; try { name = System.Diagnostics.Process.GetProcessById((int)p).ProcessName; } catch {}
    return sb.ToString() + " (" + name + ")";
  }
  public static IntPtr Find(uint pid, string cls, bool visible) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((w, l) => {
      var sb = new StringBuilder(64); GetClassNameW(w, sb, 64); uint p; GetWindowThreadProcessId(w, out p);
      if (p == pid && sb.ToString() == cls && (!visible || IsWindowVisible(w))) { found = w; return false; }
      return true; }, IntPtr.Zero);
    return found;
  }
}
'@

$key = 'HKCU:\Software\WirelessBattery'
$failures = New-Object System.Collections.Generic.List[string]
$passed = 0
function Check([bool]$ok, [string]$what) {
  if ($ok) { $script:passed++; Write-Host "  ok    $what" } else { $script:failures.Add($what); Write-Host "  FAIL  $what" -ForegroundColor Red }
}

# ---- settings: saved before, restored after -------------------------------------------------------
function Get-Settings {
  $out = @{}
  if (Test-Path $key) {
    $k = Get-Item $key
    foreach ($n in $k.GetValueNames()) { $out[$n] = @{ Kind = $k.GetValueKind($n); Data = $k.GetValue($n, $null, 'DoNotExpandEnvironmentNames') } }
  }
  $out
}
function Restore-Settings($saved) {
  if (-not (Test-Path $key)) { New-Item $key -Force | Out-Null }
  $k = Get-Item $key
  foreach ($n in $k.GetValueNames()) { if (-not $saved.ContainsKey($n)) { Remove-ItemProperty $key -Name $n } }
  foreach ($n in $saved.Keys) { New-ItemProperty $key -Name $n -PropertyType $saved[$n].Kind -Value $saved[$n].Data -Force | Out-Null }
}
function Setting([string]$name) { (Get-ItemProperty $key -Name $name -ErrorAction SilentlyContinue).$name }
function Same($a, $b) { ($a -join "`n") -eq ($b -join "`n") }

# ---- the app's windows ---------------------------------------------------------------------------------
$script:pid_ = 0
function Panel { [E2E]::Find($script:pid_, 'BatteryHubPanel', $true) }
function Main { [E2E]::Find($script:pid_, 'WirelessBatteryWnd', $false) }
# The panel closes when another window takes the focus (a click elsewhere): say which, so a stray click or a
# pop-up during the run is told apart from a fault.
function Rect {
  $h = Panel
  if ($h -eq [IntPtr]::Zero) { throw "the panel closed unexpectedly; the focus is on $([E2E]::Foreground())" }
  $r = New-Object E2E+RECT; [E2E]::GetWindowRect($h, [ref]$r) | Out-Null; $r
}
function Height { $r = Rect; [int][Math]::Round(($r.B - $r.T) / $script:s) }
function Wait-For([scriptblock]$cond, [int]$ms = 3000) {
  $t = [Environment]::TickCount
  while (-not (& $cond)) { if ([Environment]::TickCount - $t -gt $ms) { return $false }; Start-Sleep -Milliseconds 50 }
  $true
}
function Toggle-Panel { [E2E]::PostMessageW((Main), 0x8003, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }  # a click on the strip
function Key([int[]]$vks) {
  foreach ($vk in $vks) {
    $h = Panel; if ($h -eq [IntPtr]::Zero) { return }
    [E2E]::PostMessageW($h, 0x100, [IntPtr]$vk, [IntPtr]1) | Out-Null
    [E2E]::PostMessageW($h, 0x101, [IntPtr]$vk, [IntPtr]0xC0000001) | Out-Null
    Start-Sleep -Milliseconds 120
  }
  Start-Sleep -Milliseconds 200
}
$VK = @{ Enter = 0x0D; Esc = 0x1B; End = 0x23; Home = 0x24; Left = 0x25; Up = 0x26; Right = 0x27; Down = 0x28 }

# Pointer at (x, y) in panel DIPs; refuses anything outside the panel.
function Point([double]$x, [double]$y) {
  $r = Rect; $px = $r.L + [int][Math]::Round($x * $script:s); $py = $r.T + [int][Math]::Round($y * $script:s)
  if ($px -lt $r.L -or $px -ge $r.R -or $py -lt $r.T -or $py -ge $r.B) { throw "($x, $y) is outside the panel ($($r.L),$($r.T))-($($r.R),$($r.B))" }
  @($px, $py)
}
function Hover([double]$x, [double]$y) {
  $p = Point $x $y
  [E2E]::SetCursorPos($p[0], $p[1]) | Out-Null; [E2E]::mouse_event(1, 0, 0, 0, [IntPtr]::Zero)
  Start-Sleep -Milliseconds 30; [E2E]::mouse_event(1, 1, 0, 0, [IntPtr]::Zero); [E2E]::mouse_event(1, -1, 0, 0, [IntPtr]::Zero)
  Start-Sleep -Milliseconds 300  # the 100 ms hover wash, with room
}
function Click([double]$x, [double]$y) {
  Hover $x $y
  [E2E]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 40; [E2E]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
  Start-Sleep -Milliseconds 400
}
function Pixel([double]$x, [double]$y) {
  $p = Point $x $y
  $b = New-Object System.Drawing.Bitmap -ArgumentList 1, 1; $g = [System.Drawing.Graphics]::FromImage($b)
  $g.CopyFromScreen($p[0], $p[1], 0, 0, $b.Size); $g.Dispose(); $c = $b.GetPixel(0, 0); $b.Dispose()
  '{0:X2}{1:X2}{2:X2}' -f $c.R, $c.G, $c.B
}

# ---- layout (DIPs, from src/flyout.cpp) ------------------------------------------------------------
$listTop = 46                                   # kTop + kHeader + kListGap
$tabY = $listTop + 25                           # the Tabs row's segments
function TabX([int]$i) { 14 + 3 + (300 - 28 - 6) / 3 * ($i + 0.5) }
function RowY([int]$i) { $listTop + 46 + 40 * $i + 20 }  # rows under the tabs on Settings, 40 DIPs each
function ChipX([int]$col, [int]$cols) { $cw = (272 - 8 * ($cols - 1)) / $cols; 14 + $col * ($cw + 8) + $cw / 2 }

# ---- run -----------------------------------------------------------------------------------------------
$mutex = $null
if ([System.Threading.Mutex]::TryOpenExisting('Local\WirelessBatteryTray', [ref]$mutex)) {
  $mutex.Dispose(); throw 'BatteryHub is already running: quit it first (BatteryHub.exe --quit).'
}
$saved = Get-Settings
$cursor = New-Object E2E+PT; [E2E]::GetCursorPos([ref]$cursor) | Out-Null
$proc = $null
try {
  $proc = Start-Process $Exe -PassThru
  $script:pid_ = [uint32]$proc.Id
  if (-not (Wait-For { (Main) -ne [IntPtr]::Zero } 10000)) { throw 'the app did not start' }
  Start-Sleep -Seconds 3  # first device reading

  Write-Host 'Home'
  Toggle-Panel
  Check (Wait-For { (Panel) -ne [IntPtr]::Zero }) 'a click on the strip opens the panel'
  $r = Rect; $script:s = ($r.R - $r.L) / 300.0
  Start-Sleep -Milliseconds 400
  $homeH = Height
  Hover 250 18  # the pointer off the rows (the header has nothing to hover on the home page)
  $bg = Pixel 290 18
  Check ((Pixel 200 49) -eq $bg) 'rows rest on the panel colour'
  Hover 200 70
  Check ((Pixel 200 49) -ne $bg) 'hovering a device row highlights it'
  $settingsX = 118  # the footer's middle button, Settings, after Refresh (buttons fit their labels)
  Hover $settingsX ($homeH - 28)
  Check ((Pixel 200 49) -eq $bg) 'the highlight leaves the row with the pointer'
  Check ((Pixel $settingsX ($homeH - 41)) -ne $bg) 'hovering a footer button highlights it'

  Write-Host 'Settings'
  Click $settingsX ($homeH - 28)
  $settingsH = Height
  Check ($settingsH -ne $homeH) 'Settings opens from the footer'
  Hover 21 24
  Check ((Pixel 21 12) -ne $bg) 'hovering the back button highlights it'
  $field = Pixel (TabX 1) ($tabY - 10)
  $pill = Pixel ((TabX 0) - 30) ($tabY - 10)
  Check ($field -ne $pill) 'the selected tab is raised off the others'
  Click (TabX 1) $tabY
  Check ((Pixel ((TabX 1) - 30) ($tabY - 10)) -eq $pill -and (Pixel ((TabX 0) - 30) ($tabY - 10)) -eq $field) 'clicking a tab selects it'
  Check ((Height) -eq $settingsH) 'the panel keeps its height across tabs'

  $before = Setting 'ShowDisconnectedDevices'  # may be absent until first saved
  Click 150 (RowY 1)
  $after = Setting 'ShowDisconnectedDevices'
  Check ($null -ne $after -and $after -ne $before) 'Devices: "Show disconnected" saves when clicked'
  Click 150 (RowY 1)
  Check ((Setting 'ShowDisconnectedDevices') -eq [int](-not $after)) 'Devices: a second click turns it back'

  Click 150 (RowY 4)
  $pollH = Height
  Check ($pollH -lt $settingsH) 'Check every opens as a short page of buttons'
  Hover (ChipX 2 4) 66
  Click (ChipX 2 4) 66
  Check ((Setting 'PollIntervalSeconds') -eq 120) 'the "2 min" button saves 120 seconds'
  Check ((Height) -eq $settingsH) 'picking an interval returns to Settings'

  Click (TabX 0) $tabY
  $before = Setting 'BrandColors'  # may be absent until first saved
  Click 150 (RowY 3)
  $after = Setting 'BrandColors'
  Check ($null -ne $after -and $after -ne $before) 'Taskbar: "Brand colors" saves when clicked'
  Click 150 (RowY 3)
  Check ((Setting 'BrandColors') -eq [int](-not $after)) 'Taskbar: a second click turns it back'

  Key $VK.End; Key $VK.Enter  # the last Taskbar row is Hardware
  $hwH = Height
  Check ($hwH -ne $settingsH) 'End then Enter opens Hardware'
  $before = [int](Setting 'HardwareReadings')
  Click 75 66
  Check ([int](Setting 'HardwareReadings') -ne $before) 'Hardware: clicking a half-width check box saves it'
  Click 75 66
  Check ([int](Setting 'HardwareReadings') -eq $before) 'Hardware: a second click turns it back'
  Key $VK.Esc
  Check ((Height) -eq $settingsH) 'Esc goes back to Settings'

  Click (TabX 2) $tabY
  Click 150 (RowY 0)
  Start-Sleep -Milliseconds 300
  $langH = Height
  Write-Host "        (Language page: $langH DIPs, panel $(Panel))"
  Check ($langH -ne $settingsH) 'App: Language opens'
  Hover 75 66
  Check ((Pixel 20 50) -ne $bg) 'Language: hovering a half-width cell highlights it'
  Key $VK.Esc; Key $VK.Esc
  Check ((Height) -eq $homeH) 'Esc twice returns home'

  Write-Host 'Device'
  Click 150 70
  $deviceH = Height
  if ($deviceH -eq $homeH) {
    Check $false 'the first home row opens a device page (needs a device with a battery reading)'
  } else {
    Check $true 'clicking a device opens its page'
    $before = Setting 'AlertThresholds'
    Key $VK.End; Key $VK.Enter  # Alerts
    Check ((Height) -lt $deviceH) 'Alerts opens as a short page of buttons'
    $rest = Pixel ((ChipX 3 4) - 26) 133
    Hover (ChipX 3 4) 146
    Check ((Pixel ((ChipX 3 4) - 26) 133) -ne $rest) 'hovering an alert level button highlights it'
    Click (ChipX 3 4) 146  # 20%
    Check (-not (Same (Setting 'AlertThresholds') $before)) 'the "20%" button saves the alert level'
    Check ((Height) -eq $deviceH) 'picking a level returns to the device page'

    $before = Setting 'DeviceAliases'
    Key $VK.End; Key $VK.Up; Key $VK.Enter  # Rename
    $edit = [E2E]::FindWindowExW((Panel), [IntPtr]::Zero, 'Edit', [NullString]::Value)
    Check ($edit -ne [IntPtr]::Zero) 'Rename shows a text field'
    [E2E]::SendMessageW($edit, 0x000C, [IntPtr]::Zero, 'E2E test name') | Out-Null
    Click 150 114  # Save
    Check (((Setting 'DeviceAliases') -join '|') -like '*E2E test name*') 'Save stores the new name'
    Check ((Height) -eq $deviceH) 'Save returns to the device page'
    Key $VK.End; Key $VK.Up; Key $VK.Enter
    Click 150 154  # Reset name
    Check (-not (((Setting 'DeviceAliases') -join '|') -like '*E2E test name*')) 'Reset name removes it'
  }
  Key $VK.Esc; Key $VK.Esc; Key $VK.Esc
  Check (Wait-For { (Panel) -eq [IntPtr]::Zero }) 'Esc closes the panel from home'

  Write-Host 'Toggle and memory'
  Toggle-Panel; $opened = Wait-For { (Panel) -ne [IntPtr]::Zero }
  Start-Sleep -Milliseconds 400
  Toggle-Panel
  Check ($opened -and (Wait-For { (Panel) -eq [IntPtr]::Zero })) 'a second click on the strip closes the panel'
  Start-Sleep -Milliseconds 500
  $p = Get-Process -Id $proc.Id
  Check (-not ($p.Modules | Where-Object ModuleName -eq 'd2d1.dll')) 'Direct2D is unloaded once the panel closes'
} finally {
  [E2E]::SetCursorPos($cursor.X, $cursor.Y) | Out-Null
  if ($proc -and -not $proc.HasExited) {
    & $Exe --quit
    if (-not $proc.WaitForExit(10000)) { Stop-Process -Id $proc.Id }
  }
  Restore-Settings $saved
}
Write-Host ''
if ($failures.Count) { Write-Host "Panel e2e: $($failures.Count) failed, $passed passed" -ForegroundColor Red; exit 1 }
Write-Host "Panel e2e tests passed ($passed checks)"
