# Builds Release and produces dist\GlassIsland-Setup.exe (per-user installer) and
# dist\GlassIsland.exe (portable). They are the same binary: the "Setup" name makes it install itself.
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\build.ps1"
$build = if ($PSScriptRoot.Length -gt 90) { "$env:LOCALAPPDATA\GlassIsland-build\Release" } else { "$PSScriptRoot\build\Release" }
$exe = Join-Path $build 'GlassIsland.exe'
if (-not (Test-Path $exe)) { throw "Build output not found: $exe" }
$dist = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item $exe (Join-Path $dist 'GlassIsland-Setup.exe') -Force
Copy-Item $exe (Join-Path $dist 'GlassIsland.exe') -Force
Get-ChildItem $dist | ForEach-Object { '{0,-24} {1,8:N0} KB' -f $_.Name, ($_.Length / 1KB) }
