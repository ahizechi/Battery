# End-to-end test of dragging the taskbar strip: the real BatteryHub.exe through its entry point, dragged with real
# pointer input (the cursor is put back afterwards). Checks that a drag moves the strip and is not a click, that the
# place is saved and kept after a restart, that the strip follows the pointer exactly along the whole taskbar but never
# comes to rest on a button or another program's widget, that Esc calls a drag off and a right-click does not interrupt it, that a press let go elsewhere is not a click, and that a drag back to the tray puts it in its usual place.
#
# Needs an interactive desktop with a horizontal, left-to-right Windows 11 taskbar on the main screen; no other
# BatteryHub may be running. HKCU\Software\WirelessBattery is saved first and restored at the end, whatever happens.
#
#   powershell -ExecutionPolicy Bypass -File tests\e2e\strip_drag_e2e.ps1 [-Exe path\to\BatteryHub.exe]
param([string]$Exe = (Join-Path $PSScriptRoot '..\..\BatteryHub.exe'))
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type -TypeDefinition @'
using System; using System.Text; using System.Runtime.InteropServices;
public static class Drag {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct PT { public int X, Y; }
  public delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc p, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c, string n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr p, IntPtr a, string c, string n);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern bool GetCursorPos(out PT p);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, IntPtr e);
  [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr h, uint cmd);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, int d, IntPtr e);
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
function Wait-For([scriptblock]$cond, [int]$ms = 3000) {
  $t = [Environment]::TickCount
  while (-not (& $cond)) { if ([Environment]::TickCount - $t -gt $ms) { return $false }; Start-Sleep -Milliseconds 50 }
  $true
}

$taskbar = [Drag]::FindWindowW('Shell_TrayWnd', $null)
function Strip { [Drag]::FindWindowExW($taskbar, [IntPtr]::Zero, 'WirelessBatteryWidget', $null) }
function StripRect { $r = New-Object Drag+RECT; [Drag]::GetWindowRect((Strip), [ref]$r) | Out-Null; $r }
function TrayLeft { $r = New-Object Drag+RECT; [Drag]::GetWindowRect([Drag]::FindWindowExW($taskbar, [IntPtr]::Zero, 'TrayNotifyWnd', $null), [ref]$r) | Out-Null; $r.L }
function Panel { [Drag]::Find($script:pid_, 'BatteryHubPanel', $true) }
# Every taskbar button left of the notification area (Start, search, apps ...), as screen spans.
function Buttons {
  $root = [System.Windows.Automation.AutomationElement]::FromHandle($taskbar)
  $cond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Button)
  $tray = TrayLeft
  foreach ($e in $root.FindAll([System.Windows.Automation.TreeScope]::Descendants, $cond)) {
    $b = $e.Current.BoundingRectangle
    if ($b.Width -gt 0 -and $b.Right -le $tray) { ,@([int]$b.Left, [int]$b.Right) }
  }
}
# Other programs' widgets on the taskbar (Aux's player ...), as screen spans; empty when there are none.
function Widgets {
  [uint32]$explorer = 0; [Drag]::GetWindowThreadProcessId($taskbar, [ref]$explorer) | Out-Null
  $bar = New-Object Drag+RECT; [Drag]::GetWindowRect($taskbar, [ref]$bar) | Out-Null
  for ($c = [Drag]::GetWindow($taskbar, 5); $c -ne [IntPtr]::Zero; $c = [Drag]::GetWindow($c, 2)) {
    [uint32]$p = 0; [Drag]::GetWindowThreadProcessId($c, [ref]$p) | Out-Null
    $r = New-Object Drag+RECT
    if ($p -ne $explorer -and $p -ne $script:pid_ -and [Drag]::IsWindowVisible($c) -and [Drag]::GetWindowRect($c, [ref]$r) -and
        $r.R -gt $r.L -and ($r.R - $r.L) -le ($bar.R - $bar.L) / 3) { ,@($r.L, $r.R) }
  }
}
function Over($spans, $r) { @($spans | Where-Object { $_[0] -lt $r.R -and $_[1] -gt $r.L }).Count }
function Press { [Drag]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 60 }
function Release { [Drag]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 500 }  # it glides into place
function MoveTo([int]$x, [int]$y) { [Drag]::SetCursorPos($x, $y) | Out-Null; [Drag]::mouse_event(1, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 25 }
function Middle { $r = StripRect; [int](($r.L + $r.R) / 2); [int](($r.T + $r.B) / 2) }
# Presses on the strip's middle, moves the pointer by dx in steps, and releases.
function DragBy([int]$dx) {
  $r = StripRect; $x = [int](($r.L + $r.R) / 2); $y = [int](($r.T + $r.B) / 2)
  [Drag]::SetCursorPos($x, $y) | Out-Null; Start-Sleep -Milliseconds 150
  [Drag]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 60
  $steps = 12
  for ($i = 1; $i -le $steps; $i++) { [Drag]::SetCursorPos($x + [int]($dx * $i / $steps), $y) | Out-Null; [Drag]::mouse_event(1, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 25 }
  Start-Sleep -Milliseconds 100
  $script:midDrag = StripRect
  Release
}

$mutex = $null
if ([System.Threading.Mutex]::TryOpenExisting('Local\WirelessBatteryTray', [ref]$mutex)) {
  $mutex.Dispose(); throw 'BatteryHub is already running: quit it first (BatteryHub.exe --quit).'
}
$saved = Get-Settings
$cursor = New-Object Drag+PT; [Drag]::GetCursorPos([ref]$cursor) | Out-Null
$proc = $null
function Start-App {
  $script:proc = Start-Process $Exe -PassThru
  $script:pid_ = [uint32]$script:proc.Id
  if (-not (Wait-For { (Strip) -ne [IntPtr]::Zero -and [Drag]::IsWindowVisible((Strip)) } 10000)) { throw 'the strip did not appear' }
  Start-Sleep -Seconds 2
}
function Stop-App {
  if ($script:proc -and -not $script:proc.HasExited) {
    & $Exe --quit
    if (-not $script:proc.WaitForExit(10000)) { Stop-Process -Id $script:proc.Id }
  }
}
try {
  if (Test-Path $key) { Remove-ItemProperty $key -Name TaskbarOffset -ErrorAction SilentlyContinue }
  Start-App
  $home_ = StripRect
  $w = $home_.R - $home_.L
  Check ($home_.R -le (TrayLeft)) 'the strip starts beside the tray'

  Write-Host 'Drag along the taskbar'
  DragBy -200
  Check ($midDrag.L -le $home_.L - 150) 'the strip follows the pointer during the drag'
  Check ((Panel) -eq [IntPtr]::Zero) 'a drag does not open the panel'
  $off = Setting 'TaskbarOffset'
  Check ($off -ge 150 -and $off -le 250) "the place is saved (TaskbarOffset $off)"
  $moved = StripRect
  Check ($moved.L -le $home_.L - 150) 'it stays where it was dropped'

  Write-Host 'Kept after a restart'
  Stop-App; Start-App
  Check ([Math]::Abs((StripRect).L - $moved.L) -le 2) 'it comes back where it was dropped'

  Write-Host 'Never on the buttons'
  $btns = @(Buttons)
  if ($btns.Count) {
    $mid = [int](($btns[0][0] + $btns[$btns.Count - 1][1]) / 2)
    $r = StripRect
    DragBy ($mid - [int](($r.L + $r.R) / 2))
    Start-Sleep -Seconds 3  # the buttons are read on another thread
    $r = StripRect
    Check ((Over (Buttons) $r) -eq 0) "dropped on the buttons, it is in a free gap ($($r.L)-$($r.R))"
    $nearest = ($btns + @(Widgets) | ForEach-Object { $_[1] - $_[0] } | Measure-Object -Sum).Sum + $w
    Check ([Math]::Abs($r.L - $midDrag.L) -le $nearest) "it is close to where it was let go ($($r.L - $midDrag.L) px)"

    # From one end of the taskbar to the other: at every step exactly under the pointer, whatever is there.
    $r = StripRect; $x, $y = Middle
    MoveTo $x $y; Start-Sleep -Milliseconds 150; Press
    $grab = $x - $r.L
    $off_ = 0; $steps = 0
    for ($to = $grab + 10; $to -lt $home_.L + $grab - 20; $to += 25) {
      MoveTo $to $y; $s = StripRect; $steps++
      if ([Math]::Abs($s.L - ($to - $grab)) -gt 1) { $off_++ }
    }
    Check ($off_ -eq 0) "dragged along the whole taskbar, it stays under the pointer ($off_ of $steps steps off)"
    MoveTo ($mid - [int]($w / 2) + $grab) $y
    Release
    $s = StripRect
    Check ((Over (Buttons) $s) -eq 0 -and (Over (Widgets) $s) -eq 0) "let go over the buttons, it rests clear of them and of $(@(Widgets).Count) other widgets"
  } else {
    Check $false 'the taskbar buttons could be read'
  }

  Write-Host 'Called off with Esc'
  $before = StripRect; $saved_ = Setting 'TaskbarOffset'
  $x, $y = Middle
  $dir = if ($before.L -gt 400) { -1 } else { 1 }
  MoveTo $x $y; Start-Sleep -Milliseconds 150; Press
  foreach ($i in 1..10) { MoveTo ($x + $dir * 15 * $i) $y }
  $moved = StripRect
  [Drag]::mouse_event(8, 0, 0, 0, [IntPtr]::Zero); [Drag]::mouse_event(16, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 300
  Check ((Panel) -eq [IntPtr]::Zero) 'a right-click during a drag does nothing'
  [Drag]::keybd_event(0x1B, 0, 0, [IntPtr]::Zero); [Drag]::keybd_event(0x1B, 0, 2, [IntPtr]::Zero); Start-Sleep -Milliseconds 500
  Check ($moved.L -ne $before.L -and (StripRect).L -eq $before.L) 'Esc puts it back where the drag started'
  MoveTo ($x + $dir * 170) $y
  Release
  Check ((StripRect).L -eq $before.L -and (Setting 'TaskbarOffset') -eq $saved_ -and (Panel) -eq [IntPtr]::Zero) 'letting go after Esc neither moves it, saves nor clicks'

  Write-Host 'Back to the tray'
  $r = StripRect
  DragBy ((TrayLeft) - $r.R + 40)
  Check ($null -eq (Setting 'TaskbarOffset')) 'dragged back to the tray, the saved place is cleared'
  Check ([Math]::Abs((StripRect).L - $home_.L) -le 2) 'it is back in its usual place'

  Write-Host 'Click'
  $x, $y = Middle
  MoveTo $x $y; Start-Sleep -Milliseconds 150; Press
  MoveTo $x ($y - 120)
  Release
  Check ((Panel) -eq [IntPtr]::Zero) 'a press let go off the strip is not a click'
  $r = StripRect
  [Drag]::SetCursorPos([int](($r.L + $r.R) / 2), [int](($r.T + $r.B) / 2)) | Out-Null; Start-Sleep -Milliseconds 150
  [Drag]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 40; [Drag]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
  Check (Wait-For { (Panel) -ne [IntPtr]::Zero }) 'a click without moving still opens the panel'
} finally {
  [Drag]::SetCursorPos($cursor.X, $cursor.Y) | Out-Null
  Stop-App
  Restore-Settings $saved
}
Write-Host ''
if ($failures.Count) { Write-Host "Strip drag e2e: $($failures.Count) failed, $passed passed" -ForegroundColor Red; exit 1 }
Write-Host "Strip drag e2e tests passed ($passed checks)"
