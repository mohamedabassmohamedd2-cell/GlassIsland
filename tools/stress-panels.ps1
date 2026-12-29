# Stress test for everything that opens and closes: Start, Quick settings and notifications are
# opened, closed and reopened with varying delays, then clicked away from. Reports panels left on
# screen and whether handles keep growing (a leak). Moves the mouse; leave it alone while it runs.
param([int]$Rounds = 15)
Add-Type -AssemblyName System.Windows.Forms
Add-Type -Namespace GIStress -Name U -MemberDefinition '[DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c,string n); [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h,uint m,IntPtr w,IntPtr l); [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h); [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y); [DllImport("user32.dll")] public static extern void mouse_event(uint f,int x,int y,uint d,IntPtr e); [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr p,uint flags);'
$app = [GIStress.U]::FindWindowW('GlassIsland.Host', [NullString]::Value)
if ($app -eq [IntPtr]::Zero) { throw 'GlassIsland is not running' }
$screen = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
$was = [System.Windows.Forms.Cursor]::Position
$panels = @{ 1 = 'GlassIsland Launcher'; 2 = 'GlassIsland Control Center'; 3 = 'GlassIsland Notifications' }
function Toggle($n) { [void][GIStress.U]::PostMessageW($app, 0x8014, [IntPtr]$n, [IntPtr]::Zero) }
function Shown($n) { [GIStress.U]::IsWindowVisible([GIStress.U]::FindWindowW([NullString]::Value, $panels[$n])) }
function ClickAway {
    [void][GIStress.U]::SetCursorPos([int]($screen.Width / 4), [int]($screen.Height / 3)); Start-Sleep -m 60
    [GIStress.U]::mouse_event(2, 0, 0, 0, [IntPtr]::Zero); Start-Sleep -m 40; [GIStress.U]::mouse_event(4, 0, 0, 0, [IntPtr]::Zero)
}
function Usage {
    $p = Get-Process GlassIsland | Sort-Object HandleCount -Descending | Select-Object -First 1
    [pscustomobject]@{ Id = $p.Id; Handles = $p.HandleCount; Gdi = [GIStress.U]::GetGuiResources($p.Handle, 0)
        User = [GIStress.U]::GetGuiResources($p.Handle, 1); MemoryMB = [int]($p.PrivateMemorySize64 / 1MB) }
}
$rand = [Random]::new(7)
foreach ($n in 1..3) { Toggle $n; Start-Sleep -m 700; Toggle $n; Start-Sleep -m 700 }  # warm up first
ClickAway; Start-Sleep 2
$before = Usage
$stuck = @{ 1 = 0; 2 = 0; 3 = 0 }
for ($i = 0; $i -lt $Rounds; $i++) {
    foreach ($n in 1..3) {
        if (Shown $n) { Toggle $n; Start-Sleep -m 600 }
        Toggle $n; Start-Sleep -m $rand.Next(40, 700)
        Toggle $n; Start-Sleep -m $rand.Next(10, 500)   # close, then straight back
        Toggle $n; Start-Sleep -m $rand.Next(10, 300)
        Toggle $n; Start-Sleep -m $rand.Next(10, 300)
        if (-not (Shown $n)) { Toggle $n; Start-Sleep -m 500 }
        ClickAway; Start-Sleep -m 800
        if (Shown $n) { $stuck[$n]++; Toggle $n; Start-Sleep -m 600 }
    }
}
Start-Sleep 3
$after = Usage
[void][GIStress.U]::SetCursorPos($was.X, $was.Y)
foreach ($n in 1..3) { "{0,-28} left on screen {1} of {2}" -f $panels[$n], $stuck[$n], $Rounds }
"same process still running: $($before.Id -eq $after.Id)"
"handles {0} -> {1}, GDI {2} -> {3}, USER {4} -> {5}, private memory {6} -> {7} MB" -f `
    $before.Handles, $after.Handles, $before.Gdi, $after.Gdi, $before.User, $after.User, $before.MemoryMB, $after.MemoryMB
