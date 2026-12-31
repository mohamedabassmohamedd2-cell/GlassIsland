param([switch]$Run, [switch]$Debug, [switch]$Test, [switch]$Strict, [switch]$Asan)
$ErrorActionPreference = 'Stop'

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "Visual Studio Build Tools not found. Install them first." }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "C++ tools (MSVC) not found in Visual Studio Build Tools." }

# the dev shell calls vswhere by name; without this it prints "'vswhere.exe' is not recognized"
$env:PATH = "$(Split-Path $vswhere);$env:PATH"
Import-Module (Join-Path $vs 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll')
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null

# cmake/ninja print warnings on stderr; don't treat them as fatal.
$ErrorActionPreference = 'Continue'
foreach ($tool in @('cmake', 'ninja')) {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool was not found. Install CMake and Ninja or use a Visual Studio developer environment." }
}
if ($Test -and -not (Get-Command 'ctest' -ErrorAction SilentlyContinue)) { throw "ctest was not found. Install CMake with CTest support." }

$config = if ($Debug) { 'Debug' } else { 'Release' }
$out = Join-Path $PSScriptRoot "build\$config"
# MSVC fails on object paths near 250 chars; use a short build folder for deep project paths.
if ($PSScriptRoot.Length -gt 90) { $out = Join-Path $env:LOCALAPPDATA "GlassIsland-build\$config" }
Write-Host "Build folder: $out"
$cache = Join-Path $out 'CMakeCache.txt'
if (Test-Path -LiteralPath $cache) {
    $entry = Get-Content -LiteralPath $cache | Where-Object { $_ -like 'CMAKE_HOME_DIRECTORY:INTERNAL=*' } | Select-Object -First 1
    if ($entry) {
        $cachedSource = $entry.Substring('CMAKE_HOME_DIRECTORY:INTERNAL='.Length)
        if ([IO.Path]::GetFullPath($cachedSource).TrimEnd('\') -ne [IO.Path]::GetFullPath($PSScriptRoot).TrimEnd('\')) {
            # A build tree copied from another checkout cannot be reconfigured in place.
            # Remove only known CMake-generated files, after confirming they are under $out.
            $outPath = [IO.Path]::GetFullPath($out).TrimEnd('\') + '\'
            $cmakeFiles = [IO.Path]::GetFullPath((Join-Path $out 'CMakeFiles'))
            if (-not $cmakeFiles.StartsWith($outPath, [StringComparison]::OrdinalIgnoreCase)) {
                throw "Refusing to clean CMake files outside the build folder: $cmakeFiles"
            }
            Remove-Item -LiteralPath $cache -Force
            foreach ($generated in @('build.ninja', 'cmake_install.cmake')) {
                $generatedPath = Join-Path $out $generated
                if (Test-Path -LiteralPath $generatedPath) { Remove-Item -LiteralPath $generatedPath -Force }
            }
            if (Test-Path -LiteralPath $cmakeFiles) { Remove-Item -LiteralPath $cmakeFiles -Recurse -Force }
        }
    }
}
$werrorOpt = if ($Strict) { 'ON' } else { 'OFF' }
$asanOpt = if ($Asan) { 'ON' } else { 'OFF' }
cmake -S $PSScriptRoot -B $out -G Ninja "-DCMAKE_BUILD_TYPE=$config" -DBUILD_TESTING=ON "-DGLASSISLAND_WERROR=$werrorOpt" "-DGLASSISLAND_ASAN=$asanOpt"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $out
if ($LASTEXITCODE) { exit $LASTEXITCODE }

if ($Test) {
    ctest --test-dir $out -C $config --output-on-failure
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}

if ($Run) { Start-Process (Join-Path $out 'GlassIsland.exe') }
