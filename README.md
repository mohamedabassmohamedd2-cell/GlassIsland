# GlassIsland

GlassIsland is a native C++ Windows shell companion. It combines a Dynamic Island style notch, glass dock, optional top bar, launcher, quick settings, notification center, clipboard tools, and system activity cards. Rendering uses Direct2D/DirectComposition and D3D11; it has no embedded browser runtime.

## Requirements

- Windows 11 is the target platform. Windows 10 compatibility is not currently verified.
- Visual Studio Build Tools with the **Desktop development with C++** workload.
- CMake 3.21 or newer, Ninja, and the Windows SDK (including `fxc.exe` for shader compilation).
- A 64-bit Windows build environment.

## Build and run

From PowerShell in the project directory:

```powershell
.\build.ps1
.\build.ps1 -Debug
.\build.ps1 -Test
.\build.ps1 -Run
```

`-Test` builds the app and its unit test target, then runs CTest. The output executable is `build\Release\GlassIsland.exe` (or `build\Debug` with `-Debug`). To package the portable executable and per-user installer:

```powershell
.\package.ps1
```

The installer does not require administrator rights. It installs under `%LOCALAPPDATA%\Programs\GlassIsland`. Settings are stored in `%APPDATA%\GlassIsland\settings.ini`; use the tray menu or Settings window to configure the app.

## Features

- Notch with media controls, system activity cards, privacy indicators, shelf, clipboard history, and optional lyrics.
- Glass dock, launcher/search, optional taskbar replacement top bar, quick settings, and notification center.
- Optional liquid-glass desktop capture, weather, calendar, focus tools, and live activity pipe.
- Settings window, presets, English and Arabic UI, installer, crash recovery, and safe mode.

The **Sharp** preset (Settings → Profiles) switches to square corners and 1 px hairline edges instead of soft shadows; it changes only the look, and **Hairline edges** can also be toggled on its own under Island. Existing settings are untouched until you choose it.

Most features can be turned off in Settings. Some Windows shell integrations are version-sensitive; see [COMPATIBILITY.md](COMPATIBILITY.md) before enabling taskbar replacement on a machine you rely on.

## Privacy and network use

GlassIsland stores settings and its own state in the current user profile. Notification data is read from Windows' per-user notification database; dismissals are kept by GlassIsland and do not remove Windows notifications. The live activity interface uses a local named pipe restricted to the current user and SYSTEM.

Network requests are limited to optional features: lyrics sends the current song title, artist, and duration to LRCLIB; weather uses Windows location rounded to roughly 1 km and sends the coordinates to Open-Meteo; launcher web searches open the configured search provider. Turn off lyrics, weather, or web search in Settings to avoid those requests. GlassIsland has no automatic update checker.

## Project layout

- `src/App.*`: application lifecycle, host window, and integration of shell features.
- `src/Island.*`, `src/Dock.*`, `src/TopBar.*`: main interactive surfaces.
- `src/Launcher.*`, `src/LauncherData.*`: launcher UI and background search data.
- `src/LauncherSearch.*`, `src/Convert.*`: launcher matching, color parsing, and conversions.
- `src/Settings.*`, `src/SettingsWindow.*`, `src/SettingsFields.*`, `src/SettingsWizard.*`: persisted options, field catalog, settings UI, and setup wizard.
- `src/IslandLive.*`, `src/IslandClips.*`: live activities and clipboard views.
- `src/DockRender.*`, `src/AppWindowTracking.*`: dock drawing and app window tracking.
- `src/Renderer.*`, `src/Backdrop.*`, `shaders/`: rendering and desktop capture.
- `tests/`: logic tests that do not require an interactive desktop.
- `build.ps1`, `package.ps1`: build, test, and packaging entry points.

## Troubleshooting

- **CMake cannot find `fxc`:** install the Windows SDK component through Visual Studio Installer and run the script from a Visual Studio developer environment.
- **Build tools not found:** install Visual Studio Build Tools with the C++ workload, CMake, Ninja, and a Windows SDK.
- **Taskbar does not look right after a shell/display change:** use GlassIsland's rescue hotkey (Ctrl+Shift+Win+T) or quit GlassIsland; startup recovery also checks for a prior hidden-taskbar state.
- **A feature is unavailable:** check its Settings toggle and Windows privacy permissions. Wi-Fi scanning may require Location access on newer Windows releases.
- **Crash recovery:** inspect `%APPDATA%\GlassIsland\log.txt`; crash dumps, when written, are under `%APPDATA%\GlassIsland\crashes`.

## Change history

See [CHANGELOG.md](CHANGELOG.md) for the detailed feature history.
