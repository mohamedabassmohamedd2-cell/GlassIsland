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

### Island
- Media controls with album colour, optional lyrics, and a per-app volume readout; scroll over the music card to change only the music app's volume, swipe sideways to change track, drag the progress bar to seek, and use the speaker button to switch the audio output.
- When a timer or live activity holds the pill while music plays, a small **second bubble** beside it shows the other one; click it to open.
- System activity cards, privacy dots, the file shelf, clipboard history, timers, and live activities with up to two buttons.
- **While resting show** (Island tab): nothing, clock, battery, CPU dot, or **Smart** (the time, or the next meeting in the hour before it).
- **Style** (Notch or Floating) and **Look** (Classic, or Fluent: an accent edge and an indicator bar). **Effects: Calm** turns off bounce, stretch, gloss and glow. **Quick looks** (Clean, Fluent, Notch) set these in one click.
- **Display**: the main display or the 1st/2nd/3rd display from the left.
- Over a maximized window the pill shrinks to a quarter of its size; in a full-screen game or video it steps aside.

### Explorer (experimental)

- **Glass right-click menus** (Settings, Appearance; off by default). Loads a library built from `hook/` into Explorer and styles its WinUI menus through XAML Diagnostics. Ctrl+Shift+Win+M turns it off; it also turns itself off if Explorer restarts. Building it needs the Windows App Runtime that ships with Windows. Antivirus software may question a library loaded into Explorer.

### Taskbar, dock and Start
- **Dock** with a Fluent look (hover tiles, app indicators) or the classic magnifying look. Scroll over an app icon to change that app's volume; middle-click a window preview to close it. **Search button** can be hidden.
- **Replace the Windows taskbar** (Top bar tab) with a tray pill (Wi-Fi, volume, battery, clock) that can sit at the bottom right beside the dock. Ctrl+Shift+Win+T always brings Windows' taskbar back.
- **Taskbar buttons open GlassIsland** (Shortcuts tab): Windows' Start, quick settings and clock buttons open GlassIsland's own panels.
- **Start menu style** (Launcher): Orbit (a compact menu with pinned apps, All apps A–Z, and scoped search), Spotlight, Panel, or Launchpad (the full-screen grid).
- **Search**: apps, settings, files, the web, calculations and conversions, colours, `> command`, `kill <app>`, and `clip` for clipboard history. Press **Tab** on a result for its actions (copy a colour as HEX/RGB/HSL, run as administrator, show in folder, End task, paste as plain text…). **Shift+Enter** on a clip pastes it as plain text.

- **Dock extras**: progress rings on icons (browser downloads on the Downloads stack; live activities that send `"app"`), **folder stacks** (right-click a pinned app → Add to new folder), a **New window** tile in window previews, and a hidden dock that comes back when the pointer rests at the bottom edge.
- **Hidden tray icons**: the bottom pill's "^" opens a small glass grid of them (Discord, Steam…).

### Panels and system
- Control Center (Wi-Fi, Bluetooth, audio output, Focus and more), notification center with calendar and weather. Both open on the screen you're on. With notifications to show, the calendar folds into a one-line "Today" strip (click it for the month).
- **Focus**: notifications are held in the notification center, the island gets an amber edge, and a summary appears when Focus ends. `[Focus] Allow=` in settings.ini (`;`-separated app names) lets chosen apps through.
- Optional liquid-glass desktop capture, weather, calendar, live activity pipe (see CHANGELOG.md for the JSON fields).
- Settings window with **search** (type anywhere, or Ctrl+F), picture choices for the looks and styles, and options that hide when they don't apply (e.g. Refraction without liquid glass); presets and profiles, first-run setup (Minimalist, Full workspace, Performance), English and Arabic UI, installer, crash recovery, and safe mode.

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
