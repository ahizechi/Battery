# End-to-end test of dragging the taskbar strip: the real BatteryHub.exe through its entry point, dragged with real
# pointer input (the cursor is put back afterwards). Checks that a drag moves the strip and is not a click, that the
# place is saved and kept after a restart, that the strip never ends up on the taskbar's buttons, and that a drag
# back to the tray puts it in its usual place.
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
# Presses on the strip's middle, moves the pointer by dx in steps, and releases.
function DragBy([int]$dx) {
  $r = StripRect; $x = [int](($r.L + $r.R) / 2); $y = [int](($r.T + $r.B) / 2)
  [Drag]::SetCursorPos($x, $y) | Out-Null; Start-Sleep -Milliseconds 150
  [Drag]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 60
  $steps = 12
  for ($i = 1; $i -le $steps; $i++) { [Drag]::SetCursorPos($x + [int]($dx * $i / $steps), $y) | Out-Null; [Drag]::mouse_event(1, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 25 }
  Start-Sleep -Milliseconds 100
  $script:midDrag = StripRect
  [Drag]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -Milliseconds 300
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
    $over = @(Buttons | Where-Object { $_[0] -lt $r.R -and $_[1] -gt $r.L })
    Check ($over.Count -eq 0) "dropped on the buttons, it moves to a free gap ($($r.L)-$($r.R))"
  } else {
    Check $false 'the taskbar buttons could be read'
  }

  Write-Host 'Back to the tray'
  $r = StripRect
  DragBy ((TrayLeft) - $r.R + 40)
  Check ($null -eq (Setting 'TaskbarOffset')) 'dragged back to the tray, the saved place is cleared'
  Check ([Math]::Abs((StripRect).L - $home_.L) -le 2) 'it is back in its usual place'

  Write-Host 'Click'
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
