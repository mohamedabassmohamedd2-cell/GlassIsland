# Fixed smoothness test: turns the frame recorder on, drives Start, Quick settings, the island and
# the dock the same way every time, prints what each surface showed and missed, then restores the
# setting. Uses the installed copy; leave the mouse and keyboard alone while it runs (~40 s;
# it moves the pointer along the dock).
$ini = "$env:APPDATA\GlassIsland\settings.ini"
$exe = "$env:LOCALAPPDATA\Programs\GlassIsland\GlassIsland.exe"
$log = "$env:APPDATA\GlassIsland\log.txt"
Add-Type -Namespace GIBench -Name U -MemberDefinition '[DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string c,string n); [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h,uint m,IntPtr w,IntPtr l); [DllImport("kernel32.dll",CharSet=CharSet.Unicode)] public static extern bool WritePrivateProfileStringW(string s,string k,string v,string f); [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);'
Add-Type -AssemblyName System.Windows.Forms
function Find($cls, $title) {
    if ($cls) { [GIBench.U]::FindWindowW($cls, [NullString]::Value) } else { [GIBench.U]::FindWindowW([NullString]::Value, $title) }
}
function Post($h, $msg, $w = 0, $l = 0) { [void][GIBench.U]::PostMessageW($h, $msg, [IntPtr]$w, [IntPtr]$l) }
function Restart($frameLog) {
    $h = Find 'GlassIsland.Host'
    if ($h -ne [IntPtr]::Zero) { Post $h 0x8008; Start-Sleep 3 }
    [void][GIBench.U]::WritePrivateProfileStringW('Debug', 'FrameLog', $frameLog, $ini)
    Start-Process $exe
    Start-Sleep 9
}

Restart '1'
$from = @(Get-Content $log).Count
$app = Find 'GlassIsland.Host'
for ($i = 0; $i -lt 3; $i++) {
    Post $app 0x8014 1; Start-Sleep -m 900                       # Start menu
    foreach ($c in 'note'.ToCharArray()) { Post (Find $null 'GlassIsland Launcher') 0x102 ([int]$c) 1; Start-Sleep -m 150 }
    Start-Sleep -m 500
    Post (Find $null 'GlassIsland Launcher') 0x100 0x1B 1; Start-Sleep -m 200
    Post (Find $null 'GlassIsland Launcher') 0x100 0x1B 1; Start-Sleep -m 800
    Post $app 0x8014 2; Start-Sleep -m 900                       # Quick settings
    Post (Find $null 'GlassIsland Control Center') 0x100 0x1B 1; Start-Sleep -m 800
    Post $app 0x8002 0; Start-Sleep -m 1500                      # island opens, then collapses
    Start-Sleep -m 1500
    Post $app 0x8014 3; Start-Sleep -m 900                       # notification panel
    Post (Find $null 'GlassIsland Notifications') 0x100 0x1B 1; Start-Sleep -m 800
    $screen = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds  # the dock needs the real pointer over it
    $was = [System.Windows.Forms.Cursor]::Position
    for ($x = $screen.Width * 0.25; $x -le $screen.Width * 0.75; $x += 30) { [void][GIBench.U]::SetCursorPos([int]$x, $screen.Height - 30); Start-Sleep -m 40 }
    [void][GIBench.U]::SetCursorPos($was.X, $was.Y); Start-Sleep -m 900
}
Start-Sleep 2
Get-Content $log | Select-Object -Skip $from | Where-Object { $_ -match ' frames \d+x\d+:' } |
    ForEach-Object {
        if ($_ -match 'frames (\d+x\d+): (\d+) shown, (\d+) missed, (\d+) dropped, worst ([\d.]+)') {
            [pscustomobject]@{ Surface = $matches[1]; Shown = [int]$matches[2]; Missed = [int]$matches[3]; Dropped = [int]$matches[4]; Worst = [double]$matches[5] }
        }
    } | Group-Object Surface | ForEach-Object {
        $shown = ($_.Group | Measure-Object Shown -Sum).Sum; $missed = ($_.Group | Measure-Object Missed -Sum).Sum
        [pscustomobject]@{ Surface = $_.Name; Shown = $shown; Missed = $missed
            'Missed %' = [math]::Round(100.0 * $missed / [math]::Max(1, $shown + $missed), 1)
            Dropped = ($_.Group | Measure-Object Dropped -Sum).Sum; 'Worst ms' = ($_.Group | Measure-Object Worst -Maximum).Maximum }
    } | Sort-Object Surface | Format-Table -AutoSize | Out-String
Restart '0'
