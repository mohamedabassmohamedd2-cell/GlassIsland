<#
  Push a Live Activity to GlassIsland's notch through \\.\pipe\GlassIsland.

  .\glassisland-activity.ps1 -Id build -Title "Building" -Subtitle "step 2 of 5" -Progress 0.4 -Accent "#30D158"
  .\glassisland-activity.ps1 -Id build -Progress 1 -Title "Build done"      # finished: card, then gone
  .\glassisland-activity.ps1 -Id build -Dismiss
  Other fields: -Icon C:\path\icon.png  -Compact "42%"  -DurationMs 5000  -Action https://example.com  -Announce
#>
param(
    [Parameter(Mandatory)] [string]$Id,
    [string]$Title, [string]$Subtitle, [Nullable[double]]$Progress, [switch]$Indeterminate,
    [string]$Accent, [string]$Icon, [string]$Compact, [int]$DurationMs, [string]$Action,
    [string]$Button, [string]$ButtonAction, [string]$Button2, [string]$Button2Action,
    [switch]$Announce, [switch]$Dismiss
)
$msg = [ordered]@{ id = $Id }
if ($Dismiss) { $msg.dismiss = $true } else {
    if ($Title) { $msg.title = $Title }
    if ($Subtitle) { $msg.subtitle = $Subtitle }
    if ($null -ne $Progress) { $msg.progress = $Progress }
    if ($Indeterminate) { $msg.indeterminate = $true }
    if ($Accent) { $msg.accentColor = $Accent }
    if ($Icon) { $msg.icon = (Resolve-Path $Icon).Path }
    if ($Compact) { $msg.compact = $Compact }
    if ($DurationMs) { $msg.durationMs = $DurationMs }
    if ($Action) { $msg.action = $Action }
    if ($Button) { $msg.button = $Button; $msg.buttonAction = $ButtonAction }
    if ($Button2) { $msg.button2 = $Button2; $msg.button2Action = $Button2Action }
    if ($Announce) { $msg.announce = $true }
}
$pipe = New-Object System.IO.Pipes.NamedPipeClientStream('.', 'GlassIsland', [System.IO.Pipes.PipeDirection]::InOut)
$pipe.Connect(2000)
$utf8 = New-Object System.Text.UTF8Encoding($false)
$w = New-Object System.IO.StreamWriter($pipe, $utf8); $w.AutoFlush = $true
$r = New-Object System.IO.StreamReader($pipe, $utf8)
$w.WriteLine(($msg | ConvertTo-Json -Compress))
$r.ReadLine()
$pipe.Dispose()
