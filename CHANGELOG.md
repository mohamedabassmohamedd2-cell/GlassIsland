# GlassIsland

A Dynamic Island and liquid-glass taskbar for Windows 11, written in native C++
(Direct2D + DirectComposition). Built to stay light: no runtime and no web
engine, and it draws 0 frames when nothing moves.

## Unreleased
- **Start menu** is phone-style: clock, weather and player widgets, bare icons on deeper glass, a fuller search field, and it always opens in the middle.
- **Dock**: clicking an app with several windows shows them to choose from; no tile behind the hovered icon; its blur no longer stays behind when it hides.
- **Smoother panels**: softer entrances, the all-apps layout is cached, and quick settings are prepared at start so the first open is quicker.
- **Glass right-click menus** in Explorer (experimental, off by default): a small library loaded into Explorer styles its menus. It turns itself off if Explorer restarts, on Ctrl+Shift+Win+M, and goes idle when GlassIsland exits. Don't run it beside another Explorer styler.
- **Island** is a small dot over maximized windows; the resting island shows the song's name, and the open card has equalizer bars. A grey album cover no longer washes the card out, and click-through full-screen overlays no longer count as a full-screen app.
- **Dock** steps aside when the window in use reaches under it and comes up with the corner pill. Windows are no longer nudged down when the bar is at the bottom.
- **Quick settings**: a colour for each switch and power mode, a hover outline that shows on lit tiles, and on ASUS laptops the power button also sets the Silent / Performance / Turbo profile.
- **Notification center**: removed cards shrink away and the list closes the gap.
- **No drop shadow** around the glass panels.
- **Start with Windows** also recognises a logon task named GlassIsland.
- **Quick settings** laid out like a phone: switches beside two tall brightness and volume sliders. **Dock**: every app icon sits on the same rounded square.
- **Phone-inspired design**: a black island, rounder corners everywhere, a Start menu with date and time widgets, app icons on soft rounded squares and search at the bottom, and a notification panel that opens with a large clock.
- **Now playing card** takes its colour from the album cover.
- **Four new tools** in the Start menu: a **Teleprompter** (hidden from screen shares), a **Camera Mirror**, a full-screen **Listening Room** with cover, lyrics and a level visualizer, and **Record Screen** (opens Windows' recorder).
- **Ctrl+Alt+M** (Ctrl+Shift+Alt+M when another program already has it) mutes the microphone for every app, and the island counts a call while any app holds it.
- **Stopwatch** under the island's timer, and a **Tasks** tab: type `todo ...` in the Start menu, click a task to tick it off.
- **Pinned clips and tasks are encrypted** for your Windows account; older plain pins are converted on start.
- **The same guard for right-click menus, the Activity panel and the screen picker**: another program taking the foreground closes them. `tools/stress-panels.ps1` opens and closes the panels repeatedly and reports anything left on screen or growing handle counts.
- **Panels no longer get stuck open** after closing and reopening them quickly: they also close when another program takes the foreground.
- **Wi-Fi and Bluetooth** each open from their own card. **Notifications** arrive one after another, a stack fans out of its top card, and cards have a larger icon.
- **Quick settings**: Wi-Fi and Bluetooth are two separate cards.
- **Clearer selection**: the item you are on has an accent tint and outline in the Start menu, search results, Quick settings and Settings. Quick settings pages slide in from the side.
- **Phone-style motion**: panels grow out of the button that opened them with a small spring; inside the Start menu pages slide in and the selection pill glides between tabs.
- **Notification panel**: the month stays open when there are notifications.
- **Notification panel**: only as tall as its content, rising from the status pill, and stacked cards no longer show through the front one.
- **Dock and status pill move together**: both show while no window fills the screen, both hide when one does, and the bottom edge brings them back.
- **Status pill**: shows on the bare desktop again (Explorer reports the desktop as full screen), shows while the Start menu is open, and no longer slides in over games and full-screen video.
- **Start menu**: stands above the dock instead of covering it, and the dock stays up while it is open. "Show all apps" works from a search. Built-in tools no longer rank above better app matches.
- **Start search shows every match** (it stopped at six): scroll with the wheel or the arrow keys. Programs and games that only have a desktop shortcut are listed too.
- **One design**: the floating island, the Orbit Start menu, the Fluent dock and the bottom-right status pill, always replacing the Windows taskbar. Style pickers, presets, the first-run questions and the liquid-glass switches are gone from Settings and the tray menu; older settings files cannot switch back. Ctrl+Shift+Win+T still brings Windows' taskbar back, until the next start.
- **Dock auto-hide and its folder, file and tray grids run on Windows' compositor** as well. Window previews keep the previous animation because their live thumbnails are drawn separately by Windows.
- **Quick settings and notifications open/close run by Windows' compositor** as well: Quick settings rises from the bar it opens from, notifications slide in from the right edge.
- **Start menu open/close run by Windows' compositor**: the card is drawn once and faded and slid by DWM, so a busy app thread cannot make it stutter.
- **Smoother animation**: one clock that follows the screen drives every surface, and motion is timed to when each frame is shown; the Start menu draws on a window the size of its card instead of the whole screen; the island's window is reshaped once per change rather than every frame. `tools/bench-frames.ps1` measures frames shown and missed per surface.
- **Start menu (Orbit), smaller**: narrower and shorter card (384 wide), 4 x 3 pinned tiles over three recent files.
- **Smoother launches**: starting an app from the Start menu or the Dock no longer freezes GlassIsland for 40+ ms; the shell call runs on a background thread (`ShellAsync`), so the card keeps animating closed.
- **Haptic press**: Start menu tiles, chips and buttons squash while held and spring back just past full size on release; Quick settings tiles do the same, and a switch gives a small pop as it turns on or off.
- **Start menu (Orbit), redesigned**: the search field sits at the top with your account picture and the time beside it; chips switch between All, Pinned, Recent and Tools (while typing they become search scopes: All, Files, Settings, Web); pinned apps show as a 4 x 4 grid of glass tiles over a "Recent & Shortcuts" card; a bar along the bottom holds Power, Sleep, Lock, Settings and "Show all apps". The card keeps one height while open, so the field no longer moves as you type.
- **Quick settings, redesigned**: Wi-Fi and Bluetooth are two capsules that fill with the accent colour when on (the icon switches the radio, the rest opens its page); the other switches are a 3 x 3 grid of tiles that fill when on (Hotspot and Airplane mode join them); Display and Sound use a slim slider with the level beside the title; Screenshot moves to the footer.
- **Settings**: a search box (type anywhere, or Ctrl+F; Esc clears it) finds options on every tab by name or description. Quick looks, Island style, Launcher style and Dock look are picked from small preview pictures. Options that don't apply are hidden (Refraction without liquid glass, opacity with it, Notch look for the floating island, Magnification for the Fluent dock, Launchpad grid and icon scale for the other launcher styles, dock options while the dock is off).
- **Music card**: drag the progress bar to jump in the track (it thickens and shows a knob under the pointer; only when the app allows seeking). A speaker button at the top right lists your audio outputs; pick one to switch.
- **Second bubble**: when a timer or live activity holds the resting pill while music plays (or a timer and an activity run together), a small round bubble beside the pill shows the other one: the album art, or the activity's ring. Click it to open that.
- **Hidden tray icons** (bottom pill's "^"): a small glass grid of the icons (Discord, Steam...) instead of a text list; the name shows above while you point at one. Left-click and right-click go to the app as on Windows' own tray. Right-clicking "^" still gives the text list.
- **Notification panel**: with notifications to show, the month calendar folds into a one-line "Today" strip (weekday and date) so the list gets the room; click it for the month, and click the month's title to fold it again. With no notifications the month shows in full, as before.
- **Control Center and the notification panel open on the screen you're on** (the one under the pointer), instead of always on the main display.
- **Dock progress rings**: a small dial on an icon's corner while something of it is in progress. Browser downloads show on the Downloads stack; a live activity can name its app with `"app": "code.exe"` (or an AUMID) to show on that app's icon. The ring turns one step per update, so it adds no animation of its own.
- **Dock folder stacks**: right-click a pinned app → "Add to new folder" or "Add to <folder>". The folder tile shows its first four apps; click it for a grid of all of them. Right-click the folder to take an app out or ungroup it. A folder app that is running shows on the dock by itself. Saved as `[Dock] Folders=Name>pin>pin|...`.
- **Window previews**: a "New window" tile after the previews, and closing a window (its ✕ or a middle-click) keeps the other previews open.
- **Hidden dock** (auto-hide or "hide when covered"): it comes back when the pointer rests at the bottom edge for a moment (180 ms), not on every brush past it.
- **Fluent dock** (Dock → Look: Fluent): icons stay still (no magnify, no bouncing); a soft tile lights up under the mouse and the icon lifts 2 px on a quick, non-bouncy spring; open apps get a short grey bar, the app in front a longer accent bar, and the bar pulses while an app launches. Flat glass body with the same edge as the status pill. Its Start button is an Orbit mark (an accent ring with a planet and a moon) and Search a plain lens, both without the Mac-style tiles. Dock icons are now drawn pixel for pixel at the size they are shown, even when the dock shrinks them to fit
- **Split taskbar** (Settings → Top bar → Pill position: Bottom right, with "Replace the Windows taskbar" and the dock on): Wi-Fi, sound, battery, tray icons and the clock sit in their own pill at the bottom-right end of the screen, apart from the apps in the dock. The dock stays left of the pill and shrinks its icons when there are more apps than fit; Control Center and notifications rise from the bottom. At the bottom the pill matches the dock (same height, rounding and glass), keeps tray icons behind a "^" like Windows, and stacks the time over the date
- **Orbit start menu** (Settings → Launcher → Style: Orbit): a compact glass hub that rises from the Start button and reveals itself bottom-up: the time with the date and a greeting, Settings and Power buttons, a 4 × 3 grid of pinned apps with "All apps", Files / Settings / Tools / Web scope pills, and the search field at the bottom (accent edge while typing). Typing swaps the header and grid for up to 7 results; Windows settings stay out of app results (use the Settings pill). "All apps" opens inside the hub as a scrolling A–Z list with accent letter marks, instead of the full-screen grid
- Orbit: the hub is compact (336 px wide). "All apps" opens inside it as letter sections of app tiles (4 across) with an A–Z jump rail; the dock's Start button opens the hub instead of the full-screen grid (that grid was what made opening feel slow)
- The dock and the bottom pill no longer hide while the start menu or search is open (Windows took the menu's full-screen click-catcher for a full-screen app)
- **Dock → Search button** (`[Dock] Search`, on by default): turn off to drop the Search icon next to Start
- Control Center: Wi-Fi, Bluetooth and the other toggles fade between off and on (switch knobs slide) instead of snapping; presses no longer wobble; the hover box no longer stretches between items; labels are a size smaller; it opens with a quicker, calmer morph and reads audio devices, mic and power mode after its first frame
- Smoother at high refresh rates: a window the compositor isn't ready for skips that frame instead of blocking every other window. Now covers the island, dock, tray pill, panels and dock popups (the island alone logged thousands of 7–16 ms blocks, the source of on-and-off lag)
- Island: several live activities at once show as dots beside the ring instead of "+2"; scroll over them to step through, click to open the one shown
- Island colours: a live activity without its own colour uses your accent; meeting reminders are no longer red (red is kept for warnings such as low battery and runaway apps)
- Island cards: titles are a step bolder and larger than the line beneath them
- Music card: the music app's own volume shows at the top right (read a moment after the card opens, so the open stays smooth)
- Island → While resting show → **Smart**: the time, or in the hour before a meeting its name and a countdown ("Standup · 12m", amber in the last 10 minutes); music still takes over while it plays
- Island: a more deliberate open. Growing taller, the width leads, the height follows a beat later, and the new content fades in once there is room, instead of everything scaling at once
- Island, Fluent look: the extra rim light is gone; the accent outline and indicator bar define the edge
- Fixed: the resting clock stopped at the minute it first showed
- Start search: type `clip` (or `clip <words>`) for the clipboard history; copied text that matches also shows in normal searches. Enter pastes it into the app you were in, Shift+Enter pastes it as trimmed plain text
- Start search: Tab on a result shows its actions in place: colours copy as HEX, RGB or HSL; sums copy with or without the sum; apps open, run as administrator, pin, or go to the Dock; files open, show in their folder, or copy their path; `kill <app>` shows each process's memory and offers End task now. Tab or Esc goes back
- Live activities: up to two buttons (`button` / `buttonAction`, `button2` / `button2Action`). Button actions can also be `copy:<text>` (puts the text on the clipboard) and `focus:pid:<n>` or `focus:title:<text>` (brings that window forward); `tools/glassisland-activity.ps1` takes `-Button`, `-ButtonAction`, `-Button2`, `-Button2Action`
- First-run setup is one screen with three profiles: Minimalist (island and Start search, Windows' taskbar untouched), Full workspace (top bar, dock, island, Start search) and Performance (square corners, crisp edges, no blur, no desktop capture, calm effects). Skip keeps your settings as they are
- Dock: scroll over a running app's icon to change that app's own volume (5% a notch); the tooltip shows the level, or "No sound playing"
- Dock window previews: middle-click a preview to close that window
- Island music card: scrolling over the expanded card changes the music app's own volume (with a level bar) instead of the system volume; elsewhere on the island it is still the system volume
- Focus: the island gets an amber edge while Focus is on; when Focus ends, the island says how many notifications were held. `[Focus] Allow=` (in settings.ini, `;`-separated app names) lets chosen apps through
- Island → Display: put the island on the main display or the 1st/2nd/3rd display from the left
- The Start menu, Control Center and notification center are prepared in the background a moment after startup, one per tick and only while nothing is animating, so their first open no longer pauses to set up
- Notification center: the weather card (11 colour emoji) is drawn once into a cached image instead of every frame; it cost ~50 ms a frame and froze everything while the panel animated
- Over maximized windows the floating island shrinks to a quarter of its size (half as wide and tall, no content); over fullscreen games and video it still hides, and the notch keeps its thin sliver
- **Calmer island**: Island → Effects: Calm turns off the bounce, squash, shine and music glow; Island → Quick looks applies Clean, Fluent or Notch in one click
- Taskbar buttons: clicks are only taken when they really land on the taskbar, and an auto-hidden taskbar is looked up once it has slid in
- **Taskbar buttons open GlassIsland** (opt-in, `[Shell] TaskbarButtons=1`, on in the Windows 11 Glass preset): with Windows' own taskbar, a left click on Start opens the launcher, on Wi-Fi / volume / battery the control center (now opening above a bottom taskbar), and on the clock the notification center. Right clicks still go to Windows
- **Fluent glass look** (opt-in, `[Appearance] Look=1`): accent-coloured edge and a taskbar-style indicator bar under the floating island (album colour while music plays). The "Windows 11 Glass" preset now uses it: no top bar, no dock, Windows' own taskbar keeps every app
- **Sharp preset** (opt-in): square corners and 1 px hairline edges (white 14% dark / black 12% light) instead of the island's soft shadow; new `[Appearance] Hairlines` setting, default off
- Launcher: ranking boost for apps in the same category as the foreground app; `hsl()` colours
- Clipboard entries are classified as Link / Color / Code / Text / Image / Files
- `Animation.h` spring presets (Micro-Snap, Surface Morph, Shelf Catch) and staggered reveal helper
- Background workers are tracked and given a bounded shutdown at exit

## Phase 1 (this build)
- Spring-physics animation engine (`src/Spring.h`); interrupted motions keep their velocity
- GPU renderer: D3D11 → composition swap chain → DirectComposition (`src/Renderer.*`)
- Glass pill island with a soft shadow, gloss, rim light, a cursor-following highlight
  and a "liquid squash" while it stretches (`src/Island.*`)
- States: **Idle** → hover = **Peek** (time) → click = **Expanded** (time, date, live RAM)
- Clicks outside the pill pass through to the desktop; the island never steals focus
- Tray icon (drawn in code) with menu: Show island, Start with Windows, Edit/Reload settings, Quit
- Single instance, per-monitor DPI, recovers if the GPU device is lost
- Settings: `%APPDATA%\GlassIsland\settings.ini`

## Phase 2 (this build)
- **Media** (`src/Media.*`): any app using Windows media controls (Spotify, browsers, Media Player).
  Idle pill shows album art + equalizer while playing; hover shows title/artist; click opens
  the card with art, live progress, and previous / play-pause / next buttons
- **Adaptive tint**: the album's dominant colour tints the progress bar and equalizer
- **Volume** (`src/Audio.*`): Core Audio callbacks, with icon, bar and percentage (mute aware)
- **Brightness / battery**: power-setting notifications show brightness, "Charging",
  "Low battery" (20% and 10%) and "Fully charged"
- Liquid "boing" impulse on every interaction; tap the volume pill to dismiss it
- **Idle memory trim**: 8 s after the island rests, unused memory goes back to Windows
- Everything is event-driven; nothing polls
- Toggles in `settings.ini`: `[Activities] Media/Volume/Brightness/Battery`, `[Performance] TrimWhenIdle`

## Phase 3 (this build): liquid glass
- `shaders/GlassPS.hlsl`: rounded-rect lens with edge refraction, slight centre magnification,
  colour fringing, mip-map frosting, adaptive darkening (bright backgrounds get darker glass),
  Fresnel rim light and a soft shadow. Shaders compile at build time (no compiler DLL at runtime)
- `src/Backdrop.*`: DXGI Desktop Duplication captures only the area behind the island, and
  only when Windows reports it changed; ~30 fps while you use the island, ~5 fps at rest,
  paused during full-screen games and presentations
- The renderer runs on the GPU that drives the display (needed for capture; no cross-GPU copies)
- The island is hidden from screen capture so the glass never sees itself. Tray menu:
  **Show island in screenshots** keeps it visible and refreshes the glass when you touch it;
  **Liquid glass** off = flat dark glass and no capture at all
- `settings.ini` `[Glass]`: `Liquid`, `Refraction`, `Frost`, `Darkness`, `VisibleInScreenshots`

## Phase 4 (this build): floating glass dock
- Liquid-glass dock at the bottom: launcher tile (opens Start), your pinned taskbar apps
  (read from Explorer's own pin folder), then other running apps after a separator.
- Hover magnification with a smooth falloff, a tooltip that glides between icons,
  springy press, launch bounce until the window appears, attention hop when an app flashes.
- Running dot under open apps; the focused app gets a wider bar.
- Click: launch / focus / minimize (click again) / cycle windows. Right-click: window list,
  New window, Close. Right-click the launcher or empty glass for the GlassIsland menu.
- Reserves its strip so maximized windows stop above it; hides for full-screen apps.
  Windows' own (auto-hidden) taskbar still slides up at the very bottom edge.
- One shared GPU device and one desktop capture feed both the island and the dock.
- Window tracking uses the shell hook (events only, no polling).
- `[Dock]` settings: `Enabled`, `IconSize` (28-72), `Magnify` (1.0-2.2), `ReserveSpace`.
  The tray menu has a "Glass dock" toggle.

## Phase 5 (this build): shelf, privacy, gestures
- **Drop shelf**: drag files onto the island to hold them; it opens into a shelf with
  thumbnails. Drag a file back out to drop it anywhere, click to open, right-click to
  remove, trash button clears all. A tray badge with the count shows on the resting pill.
- **Privacy dots**: a green (camera) / orange (microphone) dot pops out beside the pill
  while any app uses them (registry change notifications, no polling).
- **Scroll on the island** = volume (2% per notch). **Sideways swipe** = next/previous track.
- **Audio-reactive equalizer** in the media views (`[Activities] ReactiveBars=1`);
  sampled ~25x/s only while the bars are visible and music plays.

## Phase 6 (this build): settings, installer, polish
- **Settings window** (tray menu > Settings…, or `GlassIsland.exe --settings`): every option
  with sliders and checkboxes. Changes apply instantly; glass sliders preview while dragging.
- **Installer**: `.\package.ps1` builds `dist\GlassIsland-Setup.exe` (installer) and
  `dist\GlassIsland.exe` (portable). Setup installs per user (no admin) to
  `%LOCALAPPDATA%\Programs\GlassIsland`, adds a Start menu shortcut and an entry in
  Settings > Apps with Uninstall, and offers "start with Windows". Re-running Setup upgrades
  in place (it closes the running copy first).
- App icon (generated by `tools/make_icon.py`) and version info.
- Performance: equalizer sampled at 20 Hz, dock settings apply without reloading icons,
  memory is also trimmed after the dock settles.

## Build
Requires Visual Studio Build Tools (C++ workload).

```powershell
./build.ps1 -Run
```

The output is `build\Release\GlassIsland.exe`.

## Phase 7 — Replace mode (top bar)

`[Shell] ReplaceTaskbar=1` (tray menu → *Replace Windows taskbar*, or the Settings checkbox) hides
Windows' taskbar and shows a liquid-glass top bar: launcher button, name of the app in front, other
apps' tray icons, network / volume / battery, and the clock. The island hangs from the bar like a notch.

The taskbar always comes back:
- **Ctrl+Shift+Win+T** turns replace mode off at any time.
- Quitting, sign-out and turning the option off restore it.
- If GlassIsland crashes or is killed, a tiny watchdog process (`--watchdog <pid>`) restores it;
  the next start also checks `HKCU\Software\GlassIsland\Shell\Hidden`.

Tray icons: GlassIsland runs its own `Shell_TrayWnd` tray host, so apps add their icons to the bar;
on exit it hands them back to Explorer (TaskbarCreated broadcast). Explorer itself is never modified.
For now the launcher button sends Win, status icons Win+A, the clock Win+N (own launcher: Phase 8).

## Phase 8 — Launcher (Start replacement)

A lone tap of **Win** (or **Ctrl+Esc**, or the bar's launcher button) opens a liquid-glass launcher
that drops from the top of the screen. Win+<key> shortcuts still go to Windows.

- **Home:** pinned apps (right-click any app → Pin/Unpin; stored in `[Launcher] Pins`) and recent files.
- **All apps** (button or Tab): every app from `shell:AppsFolder`, A–Z, smooth scrolling.
- **Search** as you type: apps, ~45 Settings pages, files via Windows Search, a calculator
  (`12*(3+4)/2`, `sqrt(2)`, Enter copies) and a web search (`[Launcher] WebSearch`).
- Keys: ↑/↓ select, Enter open, Esc clears → goes back → closes, Ctrl+A / Ctrl+V / Ctrl+Backspace.
- Footer: account, Settings, File Explorer, Power (lock, sleep, sign out, restart, shut down).

`[Launcher] WinKey=0` (or the Settings checkbox) gives the Win key back to Start.
The hook runs on its own thread and ignores synthetic keys; if GlassIsland quits, Win is Start again.

## Phase 9 — Control center (quick settings replacement)

**Win+A** (or the bar's status icons) drops a Mac-style glass panel from the top-right corner:
Wi-Fi, Bluetooth, Hotspot and Airplane mode; Dark Mode; Screenshot; Night light; Display and Sound
sliders (drag or mouse wheel); the output device picker (the Sound module morphs open into it);
what's playing; battery and Settings. Right-click a control for its Settings page; Esc goes back, then closes.
`[ControlCenter] WinA=0` (or the Settings checkbox) gives Win+A back to Windows.

## Phase 10 — Connectivity

- **Wi-Fi page:** click the *Wi-Fi* name (the icon toggles the radio). Nearby networks via WlanAPI,
  sorted connected → saved → signal. Click a saved or open network to connect, the connected one to
  disconnect; a new secured network opens Windows' own list so it can ask for the password.
  On Windows 11 24H2+ network names need *Location* access; the page links to it if it is off.
- **Bluetooth page:** paired devices and whether they are connected; a click opens Bluetooth settings
  (Windows has no public API to connect a paired device).
- **Hotspot:** a real switch (NetworkOperatorTetheringManager) shared from the current internet
  connection; shows how many devices are connected. "No internet" when there is nothing to share.
- **Airplane mode:** a real switch, the same system radio state Windows' own tile uses.

## Phase 11 — System tiles

A row of tiles under the connectivity module (blue disc = on; right-click for the Settings page):

- **Power mode:** cycles Best efficiency → Balanced → Best performance (Windows' power mode overlay).
  Shows "Power mode" and opens Settings when the active plan has no overlays (e.g. a custom plan).
- **Microphone:** mutes / unmutes the default input device.
- **Night light:** now a real switch (the state Windows' night light service watches).
- **Cast** (Win+K) and **Project** (Win+P) open Windows' own flyouts.

## Phase 12 — Top bar polish

- **App menu:** click the app name for Minimize, Maximize/Restore, Close window, Show in File Explorer,
  Task Manager and **Quit <app>** (closes all of its windows, like Cmd+Q).
- **Live network icon:** follows network and Wi-Fi signal events (no polling); Wi-Fi shows 1–3 bars.
- **Battery percentage** next to the battery (`[Bar] BatteryPercent`, also in Settings).
- **Privacy dots:** orange while an app uses the microphone, green for the camera; click for the
  privacy page. In replace mode they sit in the bar, otherwise on the island.
- **Scroll over the volume icon** to change the volume (2% per notch).

## Phase 13 — Notification center

Click the clock (or **Win+N**) and a full-height glass column slides in from the right:

- Your real notifications, newest first, **grouped by app as stacks**; click a stack to fan it out
  ("Show less" or Esc folds it back). Click a notification to open its app.
- Hover a card for the ✕ in its corner; **Clear all** in the header; the gear opens notification settings.
- A **month calendar** at the bottom (today in red; arrows change month, the title jumps back).

How: Windows keeps its notifications in a per-user store (`%LOCALAPPDATA%\Microsoft\Windows\Notifications\wpndatabase.db`).
GlassIsland reads it **read-only** through Windows' own `winsqlite3.dll` and re-reads when Windows writes
to it, so no package identity, certificate or admin rights are needed. Dismissing hides a notification in
GlassIsland only (`[Notifications] Dismissed / ClearedBefore`); Windows' own list is never modified.
`[Notifications] WinN=0` (or the Settings checkbox) gives Win+N back to Windows.

## Phase 14 — Island 2.0

- **Smaller at rest.** `[Island] Size` = 0 small (110×24, default), 1 medium (168×32), 2 large (200×36).
- **Resting content.** `[Island] IdleContent` = 0 nothing, 1 clock, 2 battery (cell + percent, green while charging, red at ≤20%), 3 CPU pulse dot (green → amber above 50% → red above 85%).
- **Hide while idle.** `[Island] HideWhenIdle=1` shrinks the pill to a drop and fades it out completely. A thin strip at the top edge still wakes it on hover; media, OSDs, notifications, the shelf and camera/mic use bring it back.
- **Live activities** (an `Activity` view, 380×56):
  - *New notification:* the newest toast in Windows' store pops out with its app icon, title and body for 4.5 s (it stays while hovered). Click opens the app. Off when the notification center is open. `[Island] Notifications`.
  - *Heat alert:* `CpuWatch` samples `GetSystemTimes` every 3 s. Only when the whole machine is above 60% does it scan processes (`GetProcessTimes`). One app using ≥50% of the machine for 3 samples in a row (~10 s) shows "<App> is working hard · NN% CPU" with **Quit**: it posts WM_CLOSE to the app's windows, and ends the process if it has none. Clicking the card opens Task Manager. One alert per app every 10 min. `[Island] HeatAlert`.
  - *Charging* keeps the Phase 2 battery fill animation.
- Settings window: a new dropdown control (`Kind::Choice`) for size and resting content, plus checkboxes for hide, notifications and the heat alert.
- Cost: the CPU sampler only runs when the heat alert or pulse dot is on. On a calm PC it is one syscall every 3 s.

## Phase 15 — Pulse (system monitor)

- **`SysMonitor`** (worker thread, below-normal priority) samples only while something on screen needs it, and sleeps on an event otherwise.
  - **Bar mode** (every 2 s): total CPU from `GetSystemTimes`, RAM from `GlobalMemoryStatusEx`, GPU from the PDH `\GPU Engine(*)\Utilization Percentage` counter. Like Task Manager, it reports the busiest engine type per adapter.
  - **Panel mode** (every 1 s) adds:
    - per-core CPU (`\Processor(*)\% Processor Time`);
    - video memory for the adapter with the most dedicated memory, matched by LUID through DXGI (integrated GPUs report shared memory);
    - commit charge (`GetPerformanceInfo`);
    - network (`GetIfTable2`, hardware interfaces only);
    - disk (`\PhysicalDisk(_Total)` read/write bytes/s).
  - **Apps mode** (panel or dock hover): a ToolHelp scan with `GetProcessTimes` plus the private working set (`PROCESS_MEMORY_COUNTERS_EX2`). Processes are grouped by image path and named by their FileDescription, with per-process GPU from the engine counters.
  - All counters are added with `PdhAddEnglishCounterW`, so they work on any Windows language. Measured cost with the bar graphs on: about 60 ms of CPU per 20 s, and 17 MB.
- **Top bar:** CPU, GPU and RAM sparklines (last 24 samples). The colour goes from green to amber (above about 50%) to red (above about 85%). Click to open Activity. `[Pulse] Bar`.
- **Activity panel** (`PulsePanel`, 460 DIP, drops from the graphs):
  - CPU card: big %, a 60-sample graph and per-core bars.
  - GPU card: 3D / video engines and a VRAM bar.
  - Memory ring with used/total and committed memory.
  - Network ↓↑ and disk R/W graphs.
  - **Top apps**: sortable by CPU, Memory or GPU. **Quit** appears only for apps with a visible window, and posts WM_CLOSE so they can save or ask first.
  - **Free up RAM** trims every process's working set (same as EmptyWorkingSet; nothing is closed) and reports how much memory became available.
  - **Task Manager** button.
  - Its backdrop is the 7th glass target (`Backdrop::kMaxTargets = 7`).
- **Dock:** hovering a running app's icon shows "Claude · 0% CPU · 536 MB", refreshed every 2 s while hovered. `[Pulse] DockStats`.

## Phase 16 — Dock 2.0

- **Real taskbar pins.** The dock reads Explorer's own ordered pin list: `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Taskband\Favorites`.
  - The format is repeated `[0x00][DWORD size][ITEMIDLIST + extra]`, ended by `0xFF`.
  - An item with a file-system path is a `.lnk` from the User Pinned folder (same handling as before). Any other item is an AppsFolder entry for a Store app (Microsoft Store, Outlook, Teams, Armoury Crate, ChatGPT…), launched through `shell:AppsFolder\<AUMID>`.
  - If the value is missing, the dock falls back to the pin folder.
  - A `RegNotifyChangeKeyValue` thread reloads the dock when you pin or unpin something (600 ms debounce).
- **Auto-hide.** `[Dock] Hide` = 0 always show, 1 auto-hide (default), 2 hide when the active window overlaps the dock.
  - A spring (`m_showA`) slides the whole dock below the screen edge.
  - While hidden, the window region is a 2-DIP strip along the bottom edge; touching it brings the dock back.
  - The dock hides 450 ms after the mouse leaves the dock and its popup, or after a menu closes.
  - In mode 2, a 700 ms check compares the foreground window's frame (`DWMWA_EXTENDED_FRAME_BOUNDS`) with the dock body.
  - Space is reserved for maximized windows only in "always show" mode.
- **Live window previews** (`DockPopup`). Hover a running app for 550 ms (80 ms when moving between apps) to get a glass card with live DWM thumbnails (`DwmRegisterThumbnail`) of up to 6 windows, each with its title.
  - Click a thumbnail to switch to that window. The ✕ in its title row closes it (WM_CLOSE). Minimized windows show as "Minimized".
  - The ✕ is in the title row because DWM draws thumbnails above our own content.
  - `[Dock] Previews`.
- **Stacks.** After the running apps, a separator, then **Downloads** and **Recycle Bin**. `[Dock] Stacks`.
  - Clicking Downloads opens a grid of the 12 newest files (real thumbnails for images and PDFs, icons otherwise) with "Open in File Explorer".
  - The Recycle Bin icon follows full/empty (`SHQueryRecycleBin`). Its right-click menu has *Empty Recycle Bin…*, which uses Windows' own confirmation.
- **Badges.** Red count badges from the notification center's current toasts, matched by AUMID. `[Dock] Badges`.
- **Window dots.** One dot per window (up to 3); a single window's dot still stretches when focused.
- **Separators** between groups: launcher + pins | running | stacks.
- **Frame pacing:** while only the popup animates, the app waits on the popup's swap chain, because the dock's own frame signal stops while the dock is idle.
- **Measured:** 16 ms CPU per 20 s and 14 MB at rest, with the bar graphs on and the dock hidden.

## Phase 17 — Top bar, glass menus, hot corners

- **No app name by default.** The top bar's left side is just the launcher button. To show the active app's name again (with its window menu), use `[TopBar] AppName=1` or Settings → "Show the active app's name in the top bar".
- **Glass menus everywhere** (`GlassMenu`). This is a drop-in replacement for `TrackPopupMenuEx(..., TPM_RETURNCMD)`. Callers still build an ordinary `HMENU`; `GlassMenu::Track` reads it (text, `\t` shortcuts, separators, `MF_CHECKED`, `MF_GRAYED`) and draws it as a liquid-glass card.
  - Covers all of GlassIsland's menus: tray, dock items, stacks, launcher app/file/power, and the top-bar app menu.
  - The card springs open from the click point. A highlight glides between items.
  - Keys: ↑ ↓ Tab, Enter or Space to choose, Esc or ← to close. Clicking elsewhere also closes it.
  - Actions that can't be undone (Quit, Shut down, Empty, Uninstall, Close all) are shown in red.
  - Placement follows the `TPM_*ALIGN` flags and stays inside the monitor's work area.
  - Menus with submenus fall back to the native menu (none exist today).
  - Like `TrackPopupMenu` it runs a modal loop. `GlassMenu::SetBackground` lets that loop keep ticking the app's other animating windows, so the dock and its preview settle while a menu is open.
- **Hot corners** (`HotCorners`). A dedicated thread holds a `WH_MOUSE_LL` hook; each move costs one `MonitorFromPoint`, and the hook is not installed when every corner is set to Nothing.
  - Entering a corner (2 px, any monitor) posts `WM_APP_HOTCORNER`. The action fires only if the cursor is still in the corner 140 ms later, so a flick across it does nothing.
  - Never fires while a mouse button is held (dragging), while a glass menu is open, or when `SHQueryUserNotificationState` reports a fullscreen game, video or presentation.
  - Actions: Nothing, Launcher, Control center, Notification center, Activity, Task view, Show desktop, Lock screen.
  - Defaults: top right opens the notification center, bottom right shows the desktop. `[HotCorners] TopLeft/TopRight/BottomLeft/BottomRight`.
- **Measured:** 10–17 MB at rest. Idle CPU is within noise with hot corners on or off.

## Phase 18 — Fullscreen, more monitors, lite mode, startup
- **Hides for fullscreen apps.** When the foreground window covers its whole monitor (games, video, presentations, F11), everything on that monitor hides: the island, top bar, dock and open panels. Desktop capture also pauses. Everything comes back when that app leaves fullscreen.
  - Detection: a foreground WinEvent hook, a re-check 700 ms later (games resize after activating), the app-bar fullscreen notification, and `SHQueryUserNotificationState`. Maximized windows with a title bar don't count.
  - `[Fullscreen] HideAll=1` (default).
- **Game overlay** (`GameOverlay`, off by default). A small click-through pill at the top-left of the fullscreen monitor showing CPU, GPU, RAM, VRAM, battery and the clock, colour-coded by load. It is redrawn once per Pulse sample, so the cost is close to zero. `[Fullscreen] Overlay=1`.
- **A top bar on every monitor.** Secondary monitors get their own bar with the same launcher, status, clock and control-center buttons. These bars use frosted glass (the desktop capture covers the primary monitor only), and tray icons stay on the primary bar. The bars are rebuilt when monitors change. `[TopBar] AllMonitors=1`.
- **Dock follows the mouse.** With more than one monitor, touching another monitor's bottom edge moves the dock there, together with its work-area reservation. The hot-corner hook watches for this, so there is no extra cost. `[Dock] FollowMouse=1`.
- **Lite mode.** Turns off liquid glass (and its desktop capture), dock magnification and live window previews. `[Performance] LiteMode`: 0 off, 1 while Windows battery saver is on (default; follows it live), 2 always.
- **Reduce motion.** No magnification wave, and springs settle faster. `[Performance] ReduceMotion`: 0 follows Windows' "Animation effects" setting (default), 1 always, 2 never.
  - Lite mode and reduce motion never change your saved settings. The app derives the settings it actually uses from them.
- **Faster startup.** About 240 ms until the windows exist, and about 730 ms until fully idle (before: about 2.5 s).
  - `ABM_SETPOS` (Explorer moves every maximized window) now runs on a worker thread and is held until startup is idle.
  - The Explorer watchdog starts asynchronously.
  - Dock icons load within a 6 ms-per-frame budget.
  - The tray host starts only after the work-area reservations reach Explorer.
- **Measured:** 11–19 MB at rest. Idle CPU is the same as Phase 17 (about 2% of one core with liquid glass on a busy screen, near zero in lite mode).

## Phase 19 — Light mode and the glass Settings app
- **Light mode** (`Theme.h`). `[Appearance] Theme`: 0 Auto (follows Windows' "Choose your Windows mode" and switches live when Windows does), 1 Dark, 2 Light.
  - The glass shader gets a `light` flag. Liquid glass is then whitened instead of darkened, with adaptive whitening: more white over dark wallpapers, so dark text stays readable. The non-liquid fallback is a light gradient with a softer shadow.
  - Every glass window draws its content with `Theme::Ink()` (white on dark glass, near-black on light glass) and its solid fallback card with `Theme::Card()`. The bar, dock, dock previews, launcher, control center, notification center, Pulse and glass menus all follow the theme.
  - The island stays dark in both themes (`Renderer::SetAlwaysDark`), like a notch.
  - Known limit: tray icons are bitmaps drawn by their apps for Windows' own theme. With Windows in dark mode and GlassIsland forced to Light, some tray icons stay white.
- **New Settings app** (`SettingsWindow`, replaces the old grey dialog).
  - An acrylic window (DWM system backdrop, rounded corners, shadow) drawn with Direct2D on the shared GPU device.
  - Frameless, with its own minimize and close buttons. Drag it by the title area.
  - Tabs: Appearance, Island, Top bar, Dock, Shortcuts, Performance, General. A selection pill glides between them, and each page fades and slides in.
  - Controls:
    - Animated switches; a whole row toggles.
    - Sliders that drag with a value readout.
    - Segmented controls for short choices.
    - Glass dropdown menus (`GlassMenu`) for long choices.
    - An "Open settings file" button.
  - **Live preview.** Every change is written to `settings.ini` and applied at once, so the real bar, dock and panels are the preview. Sliders preview while dragging, except icon size and magnification, which apply on release.
  - The Appearance tab also has a miniature desktop that redraws with the theme, tint, opacity and island size. Hovering its dock plays the magnification wave at your icon size and magnification.
  - Controls follow the settings whoever changes them (tray menu, control center, Windows' dark-mode switch).
  - Keys: ↑ ↓ change tab, Ctrl+Tab cycles tabs, PgUp / PgDn / Home / End scroll, Esc closes. The mouse wheel scrolls with a spring.
  - Created on demand and fully released on close (window, swap chain, brushes, text formats). Open it with `GlassIsland.exe --settings` or Settings… in the menu.
- **Measured:** 10–16 MB with the Settings app open or closed. It draws only while something moves.

## Bonus — Clipboard shelf, Quick Look, wallpaper accent
- **Clipboard shelf** (`ClipboardHistory`, `[Clipboard] History=1`). The expanded island gets a clipboard button that opens your last 10 copies as cards: text snippets, picture thumbnails and copied files.
  - Click a card to copy it again. It moves to the front, the island says "Copied" and folds away. Scroll to page through, right-click a card to forget it, or use the bin to clear them all.
  - **Memory only.** Nothing is written to disk, and turning the setting off forgets everything at once.
  - Copies that apps mark as private are never recorded. This covers password managers and anything else that sets `ExcludeClipboardContentFromMonitorProcessing`, `CanIncludeInClipboardHistory = 0` or `Clipboard Viewer Ignore`.
  - Pictures are kept as PNG, and at most 3 of them. Text copies over 512K characters are skipped.
- **Quick Look in the launcher** (`QuickLook`). There are three ways to open it:
  - press Space while hovering a recent file;
  - press Shift+Space on a selected file or folder result;
  - choose "Quick Look" from a file's right-click menu.

  A card springs up over the launcher showing:
  - the file's name, type, size and modified date;
  - for text and code files, the first lines in a monospace font;
  - for everything else, the shell's large thumbnail (photos, video frames, PDF pages, or the icon).

  Keys: Space or Esc closes it, Enter opens the file, Ctrl+Enter shows it in its folder, and ↑ ↓ steps through the search results with the preview following. Previews load on a worker thread, and the memory is released when the card closes.
- **Wallpaper-tinted accent** (`WallpaperAccent`, `[Appearance] WallpaperAccent=1`). Switches, sliders, selections and the island's status dot take the most vivid colour of your wallpaper.
  - How the colour is picked: the wallpaper is sampled at 64×64 and grouped into 24 hue buckets weighted by saturation and brightness. The colour is then tuned to stay readable on dark and light glass.
  - Grey or monochrome wallpapers keep the default blue.
  - The result is cached per wallpaper (path and timestamp) in `settings.ini`, so startup never decodes an image.
  - A new wallpaper is sampled in the background, and a slideshow is checked every 10 minutes.
  - It can be turned off in Settings → Appearance; the change applies live.
- **Fix:** picking an item in a glass menu could return "nothing". Hiding the menu deactivates it, and that deactivation overwrote the pick. This was most visible in the launcher's right-click menus. The first result now wins.
- **Measured:** about 10–14 MB with a few clips held. The clipboard listener costs nothing while idle.

## Phase 20 — The notch, a corner bar, sharper icons (v0.7)
- **The island is a notch** (`[Island] Style`: 0 Notch, the default; 1 Floating, the old glass pill).
  - It is solid black and fixed to the very top edge of the screen. Like the cut-out of a MacBook screen, it meets the edge with two concave "shoulders" and has small rounded corners at the bottom.
  - It never drops down as a whole: everything pours out of the edge.
  - **Liquid motion.** The width leads and the height follows, so the island first widens along the edge and then flows down. While it grows downwards it gets slightly narrower and rounder at the bottom, like a drop of ink being pulled. When it snaps back up, the shoulders flare out for a moment, as if the edge swallowed it. The springs overshoot slightly and settle, as in Apple's Dynamic Island.
  - A soft shadow deepens the further it drops.
  - **Staged content, as on the iPhone.** Outgoing content fades out quickly, and incoming content waits until the shape has nearly arrived, so two layouts never overlap mid-morph.
  - No glass shader pass in this style, so it costs less to draw.
- **The top bar is a corner pill** (`[TopBar] Style`: 0 Corner pill, the default; 1 Full width).
  - Only a rounded glass capsule in the top-right corner is drawn and clickable. It starts with the launcher button (and the app name, if shown), then the tray, Pulse, Wi‑Fi, sound, battery and clock.
  - When items come and go, its left edge glides with a soft spring.
  - The strip at the top is still reserved, so maximized windows don't slide under the pill.
  - Both styles switch live from Settings.
- **Icons.**
  - Status icons (`Icons.h`): Wi‑Fi, sound, battery and brightness are now drawn as vectors instead of font glyphs. They are crisp at any scaling and show levels smoothly. Wi‑Fi arcs fill by signal strength, and speaker waves appear one by one. The battery is Mac-style, with a thin outline, a nub, a red fill when low and a lightning bolt while charging. The island's volume and brightness OSD use the same icons, and the sun's rays grow with the brightness.
  - Dock (`[Dock] IconTiles=1`): each icon is measured once. Full-bleed icons stand on their own; small, wide or odd-shaped ones (many classic desktop apps) sit on a uniform rounded glass tile, as in macOS Tahoe's icon grid.
  - App icon (`tools/make_icon.py`): a night-sky squircle with a black notch pouring light out of its top edge, and a frosted pill below.
- **Research notes** (macOS motion):
  - Apple's motion is spring-based. Speed is set by stiffness and bounce by the damping ratio; a spring doesn't have to bounce.
  - Dynamic Island morphs overshoot slightly and rebound, and content is staged around the shape change.
  - Mac notch apps such as NotchNook and boring.notch expand from the notch on hover. A common complaint about them is a choppy collapse, so GlassIsland's collapse uses the same spring as its expansion.
- **Measured:** about 13 MB, with idle CPU unchanged.
- **20.1 — thinner notch, Mac-style dock tiles.**
  - The resting notch is slimmer: 124×16, 164×20 or 196×24 DIP for small, medium and large. One-line views (clock peek, volume/brightness, alerts, now playing) are slimmer in notch style too. The Floating style keeps its old sizes.
  - The dock's Start item is now a Launchpad-style tile: a light rounded square with a 3×3 grid of colourful app squares.
  - Windows Settings in the dock is drawn like the Mac's System Settings: a silver gear with fine teeth, a dark ring and a small inner gear, on a graphite tile. It is detected by `SystemSettings.exe`, the `ImmersiveControlPanel` app id or an `ms-settings:` link.
  - Both are vectors, so they stay sharp at full magnification.
- **20.2 — tabs in the notch, a timer, dock Search, no stray Start menu.**
  - **Tabs.** The open island has a segmented tab bar along its bottom: **Now** (clock, or the playing song), **Clipboard** (copy history), **Shelf** (held files) and **Timer**. The highlight glides between tabs on a spring. Empty tabs say what goes there. The old small shelf, clipboard and back buttons are gone. On opening, the island shows held files first, then a running timer, otherwise Now.
  - **Timer.** Presets for 1, 5, 10, 15 and 25 minutes, then a big orange countdown with pause/resume and cancel. While it runs, the resting notch becomes a live activity, like the iPhone's timer: a draining orange ring and the time left. The Timer tab shows an orange dot. When it ends, the notch chimes and shows "Timer done".
  - The "GlassIsland" / "v0.7 · GlassIsland" labels are gone from the clock peek and the open island.
  - **Dock Search.** A Spotlight-style magnifier tile next to Start opens the launcher with typing going straight to search.
  - **No stray Windows Start menu.**
    - The dock's Start tile used to send a synthetic Win key press, and the Win-key hook let synthetic keys through, so that button opened Windows' own Start menu. It now opens the launcher directly.
    - The hook also catches Win taps that other software sends (the touch keyboard, vendor hotkey tools, key remappers).
    - It re-installs itself every 15 s while no key is held, because Windows silently drops a low-level hook that once answered too slowly (a stalled PC, waking from sleep).
- **20.3 — top bar reveal over fullscreen apps.** While a fullscreen app (video, F11 browser, borderless game, presentation) hides the bar, resting the mouse on the very top edge for about 150 ms slides the bar down over the app, like the Mac's menu bar. It stays while the mouse is on it or one of its panels has focus, and slides back up about 0.4 s after the mouse leaves. It never appears while the app hides the cursor (games, playing video) or while a mouse button is held. It works on every monitor's bar. The window itself never moves (window moves are not synced with the display and stutter): the drawing and the glass slide inside it, in step with the screen refresh.
- **20.4 — the bar hides for maximized windows; more notch options.**
  - **Hide when a window is maximized** (`[TopBar] HideMaximized`, on by default, Settings → Top bar).
    - While a visible maximized window is on a monitor, that monitor's bar hides. Touching the top edge slides it down, as over fullscreen apps.
    - In this mode the bar doesn't reserve its strip, so maximized windows use the whole screen height. Windows never jump in size when focus changes.
    - Detection is event-driven, not polled: a WinEvent hook on top-level show, hide and move events, with one check 120 ms after the last event. Minimized, cloaked (other virtual desktops) and tool windows don't count.
  - **Notch look: Black | Frosted** (`[Island] NotchLook`). Frosted draws the notch with the glass shader: a heavy blur of what's behind it, a darker tint so content stays readable, and its top corners above the screen edge so it still meets the edge flat.
  - **Open on hover** (`HoverOpens`): resting the mouse on the notch opens it fully instead of peeking.
  - **Remember the last tab** (`RememberTab`): the island reopens on Clipboard, Shelf or Timer if you left it there.
  - **Glow with the music** (`MusicGlow`, on): while music plays, the notch's edge glows in the album art's colour.
- **20.5 — slim notch.** While a fullscreen app or a maximized window is in front on the main monitor, the resting notch shrinks to a thin 84×7 DIP sliver with no content. Hovering still opens it as usual. The notch now stays as this sliver over fullscreen apps instead of disappearing; the Floating style still steps aside completely.
- **20.6 — housekeeping.**
  - **Desktop capture backs off.** When Windows refuses screen capture (lock screen, UAC prompts, protected content), GlassIsland used to retry and log every second. The log held about 12,000 such lines. It now waits 1, 2, 4 … up to 15 s between tries and logs once per streak, plus once when capture is back.
  - **The log rolls over at 1 MB** (`log.txt` → `log.old.txt`) instead of growing forever. "Fullscreen on/off" is logged only when it really changes, not on every settings change.
  - **The clock peek shows a short date** ("Thu 10 Dec") where a lone accent dot was left over from the old label; that dot looked like a recording light.
  - **Scroll over a running timer** (its tab or the resting live timer) to add or take off a minute.
- **20.7 — Launchpad, windows stay below the bar, timer polish.**
  - **Launchpad** (`[Launcher] Style`: 0 Launchpad, the default; 1 the old panel; Settings → Shortcuts).
    - The launcher is now a full-screen grid of every app over the dimmed, heavily frosted desktop, like the Mac's Launchpad. Pinned apps come first, then everything A-Z.
    - It has 7×5 apps per page and zooms in as it opens. Page dots, the wheel or a touchpad swipe (small steps are added up), ←/→, PgUp/PgDn and Home/End turn pages, with a rubber-band at the ends.
    - Esc or a click on empty space closes it. Right-click still pins or unpins, runs as admin or opens the file location.
    - Typing searches apps, settings, files, maths and the web in a frosted column under the small search capsule, with Quick Look (Space) as before.
  - **Windows stay below the top bar.** With "hide when maximized", a window dropped with its title bar under the bar is nudged just below it (one `EVENT_SYSTEM_MOVESIZEEND` hook). Windows snapped to the full screen height count like maximized ones, so the bar hides for them too.
  - **Timer.** Hovering a running timer keeps showing it instead of switching to the clock, so scrolling there adjusts it. The "Timer done" alert was verified: bell, "N-minute timer finished", and a chime.
- **20.8 — Dock stops bobbing at the screen edge.** With auto-hide on, a mouse resting on the very bottom edge made the shown dock hide and re-appear over and over, because the dock's hit area stopped a few pixels above the edge. The shown dock's area now reaches the edge, and the reveal strip along the whole bottom edge stays part of it, so the dock stays put until the mouse moves up and away.
- **20.9 — Dock hides only for full-screen windows.** New dock visibility mode, "Hide for full-screen windows" (`[Dock] Hide=3`, now the default). The dock stays shown on the desktop and beside normal windows, and slides away only while a maximized window (or one snapped to the full screen height, or a fullscreen app) is on its screen. Touching the bottom edge still brings it up over that window. It reuses the maximized-window watcher of the top bar and notch, and re-checks when the dock follows the mouse to another monitor.

## Phase 21: zero lag

Every window (island, dock, bars, panels) shares one UI thread, so anything slow on it drops frames everywhere. Phase 21 measured those stalls first, then removed them one by one.

- **Stall tracer** (`[Debug] FrameLog=1`). Logs every message or frame that holds the UI thread for more than 12 ms, naming the message, window or frame, plus EndDraw/Present times and CPU cycles for slow frames. It is off by default and costs nothing then.
- **Results** for the same scripted workload (notch open and tabs ×3, dock sweep ×3, maximized window, top-bar reveal):

  | | Stalls | Worst |
  |---|---|---|
  | Before | ~70 | 67 ms |
  | After, screenshot-visible mode | 0 | — |
  | After, live glass | 2 | 15 ms (under one 60 Hz frame) |

- **Snapshot glass no longer blocks.** In snapshot mode, waking a panel used to wait inline (two `DwmFlush` calls plus up to 60 ms of capture), about 33 ms each time. It now hides from capture, carries on, and finishes the grab from a timer.
- **Dock icons load on a worker thread.** `IShellItemImageFactory::GetImage`, which takes 10–80 ms per icon, runs on its own STA thread, and icons arrive by message.
- **Recycle-bin and Wi-Fi checks run on worker threads.** `SHQueryRecycleBin` used to run on every dock hover. The route, interface and WLAN signal queries now use their own WLAN handle.
- **No needless dock re-layout.** Windows sends `ABN_POSCHANGED` for every appbar change anywhere. The dock now re-places itself only when its rect or DPI actually changed (each re-place cost ~30 ms).
- **Faster maximized-window scan.** Only windows about as tall as their screen are asked for their exact DWM frame, so the scan went from ~60 ms to a few ms.
- **No throttling by Windows.** The process opts out of EcoQoS (efficiency cores, low clocks), the UI thread runs at above-normal priority (it sleeps while idle), and the GPU thread priority is +2, so a busy game or video doesn't starve the glass.
- **Feels instant.** A plain click on the closed island opens it on press rather than release, about 100 ms sooner. Hover waits 70 ms of "hover intent" before peeking, so sweeping the mouse along the top doesn't pop it open; the glow still answers at once.
- **Considered and not needed:** pacing every window from `DCompositionWaitForCompositorClock`. The waitable swap chains already pace each window, and the tracer found no pacing stalls. Startup is ~0.25–0.45 s to first frame; the 1.2 s in the log is measured after the boot animation has settled.
- **21.1: top-bar icons show hover and "open".**
  - The hover pill is brighter (20% instead of 14%).
  - Like the Mac menu bar, the icon whose panel or menu is showing keeps a brighter pill with a fine rim until that panel closes. This covers Wi-Fi/sound/battery (Control Center), the clock (Notification Center), the Activity graphs, the launcher and the app menu.
  - Tray icons (Bluetooth, apps) stay lit while the flyout that came to the front after the click is still in front.
  - The Control Center and Notification Center now open below the bar even when it reserves no strip ("hide when maximized"). Before, they opened over the bar and covered the icon that opened them.
- **21.2: Control Center hover.**
  - Every control (Wi-Fi/Bluetooth/Hotspot/Airplane rows and their "more" arrows, Dark Mode, Screenshot, Night light, Performance, Mic, Cast, Project, the sound-device link, media buttons, the gear) shows a soft highlight box with a fine rim under the mouse.
  - The box glides from control to control and fades out when the mouse leaves, and the cursor becomes a hand.
  - Sliders get no box; their own knob and fill already answer.

## v1.0 — Phase 1: native zero-lag glass

- **Native glass is the default** (`[Glass] Liquid=0`, `Native=1`). Every glass surface (top bar, dock, dock previews, launcher/Launchpad, Control Center, Notification Center, Activity panel, glass menus, frosted notch) now uses the compositor's own live blur.
  - **How it works:** each window gets a Windows.UI.Composition `DesktopWindowTarget` *below* its DirectComposition swap chain. A `SpriteVisual` there carries a `HostBackdropBrush`, clipped to the glass shape with a `CompositionRoundedRectangleGeometry` (`src/NativeGlass.*`, after `DWMWA_USE_HOSTBACKDROPBRUSH`). DWM's `DWMWA_SYSTEMBACKDROP_TYPE` was not used: it fills the whole window rectangle, so it can't follow the notch, the dock's magnification headroom or the panels' shadow margins.
  - **Where it plugs in:** `Renderer::DrawGlass` drives it, so no surface needed its own change. The shader's third mode (`hasBackdrop = 2`) draws only the tint, rim light and drop shadow over the compositor's blur.
  - **Behaviour:** blur is real time, on every monitor, and needs no desktop capture, copies or mip-maps. The compositor itself falls back to a solid colour when transparency effects are off or battery saver is on.
- **Liquid glass** (captured desktop, refraction and colour fringes) is opt-in under Settings → Appearance → Glass. With it off, `Backdrop` is shut down: no duplication, no capture thread, no textures.
- **Screenshots:** "Visible in screenshots" off still hides GlassIsland from screenshots and recordings with native glass.
- **Measured:** the same scripted workload as Phase 21 gives 0 UI-thread stalls, and the process runs 22 threads instead of 25 (no capture thread).
- **Pacing:** already refresh-rate independent. Each window waits on its own swap chain's vsync (frame-latency waitable), springs use the real frame time (120/144/240 Hz work as is), and the loop sleeps in `GetMessage` once every spring has settled (0 frames when idle). The Phase 21 tracer found no remaining blocking shell, WLAN, icon or recycle-bin work on the UI thread; PDH and the WinRT media/notification watchers already run on their own threads.

## v1.0 — Phase 2: bulletproof on Windows 11

- **Crash-safe settings:** every write goes through `IniWrite` (`src/Settings.cpp`).
  - It copies `settings.ini` to `settings.ini.tmp`, makes the change there, flushes it to disk, then swaps it in with `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`.
  - A crash or power cut leaves either the old file or the new one, never half of each.
  - At startup a good file is copied to `settings.ini.bak`. An emptied or damaged `settings.ini` is restored from it, and a stale `.tmp` is removed.
  - First-run defaults are written the same way, and now start with native glass (`Liquid=0`, `Native=1`).
- **Crash handling** (`src/Crash.*`). An unhandled crash of any kind (access violation, stack overflow, `std::terminate`, pure call, `abort`, bad CRT parameter):
  1. restores Windows' taskbar first,
  2. writes a minidump to `%APPDATA%\GlassIsland\crashes\` (newest 5 kept). The dump is written from a helper thread made at startup, so a stack overflow still gets one.
  3. restarts GlassIsland. The new instance waits for the old one to exit (`--after <pid>`).
- **Crash-loop safe mode:**
  - A second crash within 15 s restarts with `--safe-mode`: no taskbar replacement, no keyboard or mouse hooks, no hot corners, no glass shaders.
  - At most 3 restarts in 5 minutes, and never a restart from safe mode.
  - Safe mode shows a banner in the island with a **Restart** button, plus a tray item "Safe mode: restart normally".
  - After a single crash, the island says "GlassIsland restarted" and the log names the dump.
  - `--test-crash <s>` crashes on purpose, for testing; it's ignored in safe mode.
- **Sleep / wake, lock / unlock, display changes:**
  - Before sleep or lock, open panels close.
  - After wake (`PBT_APMRESUME*`), unlock (`WM_WTSSESSION_CHANGE`) or a display change, a debounced recovery runs 1.5 s later. It:
    - recreates the GPU device if a driver reset removed it,
    - re-installs the keyboard and mouse hooks,
    - sends the bar and dock work-area reservations (`ABM_SETPOS`) again,
    - hides Explorer's taskbar again in replace mode,
    - restarts desktop capture (liquid glass only),
    - re-checks maximized and fullscreen windows.
- **Hooks:**
  - Both low-level hooks run on their own time-critical threads and only post messages, so a busy UI thread can never lag the keyboard or mouse.
  - The keyboard hook re-installs itself every 15 s.
  - Everything that isn't reserved by Windows uses `RegisterHotKey`, including the Ctrl+Shift+Win+T rescue. The hooks remain only for Win, Win+A, Win+N and Ctrl+Esc, which Windows won't give to `RegisterHotKey`.
- **Tested:**
  - `--test-crash 4` crashed twice: two dumps (about 550 KB each), the taskbar came back, and the second restart came up in safe mode.
  - Ctrl+Shift+Win+T wrote through `IniWrite` (still UTF-16, no `.tmp` left).
  - Simulated wake and display change: the bar, dock, hidden taskbar and work area were all correct afterwards.

## v1.0 — Phase 3: Live Activities

Live Activities are cards in the notch that can update in place. A card with a progress value stays in the closed notch as a ring until it finishes, even over a maximized window. Click the ring to see the card again. Each source runs on its own thread and posts one message (`WM_APP_LIVE`) to the UI thread (`src/Live.h`). Turn sources on or off under Settings → Island → Live Activities.

### Pipe API: `\\.\pipe\GlassIsland`
- **Protocol:** one JSON object per line; each line gets a reply line, `{"ok":true}` or an error.
- **Access:** local clients of the same user only (`PIPE_REJECT_REMOTE_CLIENTS`, owner-only DACL).

| field | meaning |
|---|---|
| `id` (required) | the same id updates the same activity |
| `title`, `subtitle` | text (at most 120 / 160 characters) |
| `progress` | 0..1: a ring that stays until it reaches 1 (or `"indeterminate": true`) |
| `compact` | short text beside the ring at rest (default: the percentage) |
| `accentColor` | `"#RRGGBB"` |
| `icon` | path to a PNG/JPG/ICO file |
| `durationMs` | how long the card stays (1500..60000) |
| `action` | on click: an `https://` link, a folder, a document, or `reveal:<path>`. Anything that runs code (.exe, .ps1, .lnk...) is only shown in File Explorer, never started. |
| `button`, `buttonAction` | a button on the card (at most 24 characters) and what it does |
| `button2`, `button2Action` | a second button, left of the first |
| `announce` | `true`: drop the card down again even if it already exists |
| `dismiss` | `true`: remove it |

- **Example script:** `tools/glassisland-activity.ps1`:
  ```powershell
  .\tools\glassisland-activity.ps1 -Id render -Title "Rendering" -Subtitle "clip.mp4" -Progress 0.4 -Accent "#30D158"
  .\tools\glassisland-activity.ps1 -Id render -Progress 1 -Title "Render finished" -Announce
  ```
- **Stale activities:** an activity not updated for 10 minutes is dropped, in case the script died.

### Built-in sources
- **Downloads** (`src/Downloads.cpp`): watches the Downloads folder with `ReadDirectoryChangesW` and only polls sizes while something downloads.
  - Partial `.crdownload` / `.part` / `.download` / `.opdownload` files, and `.tmp` files over 1 MB, show a ring with the size and speed. Browsers don't record the total size, so the ring steps round rather than filling.
  - When the browser renames the file to its final name, the card becomes "Downloaded"; clicking it shows the file in File Explorer.
- **Bluetooth** (`src/BluetoothWatch.cpp`): watches paired classic and LE devices with a WinRT `DeviceWatcher`.
  - On connect, a card shows the name and the battery level, read from the device's PnP nodes (`DEVPKEY_Bluetooth_Battery`) when Windows knows it.
  - Battery is checked every 5 minutes, with a warning at 20% and at 10%.
- **USB drives** (`src/Drives.cpp`): on `WM_DEVICECHANGE`, a USB/SD volume shows its label, size and free space. Clicking the card opens the drive.
  - **Eject** finds the disk's device and asks Windows to eject its parent (`CM_Request_Device_EjectW`, like Safely Remove Hardware).
  - The card then says "Safe to remove", or which program is in the way.
- **Calendar** (`src/Agenda.cpp`): reads local `.ics` files, by default `%APPDATA%\GlassIsland\calendars\*.ics`; `[Calendar] Ics=` takes `;`-separated paths with wildcards.
  - Supports DTSTART/DTEND/DURATION, all-day events, and RRULE DAILY/WEEKLY (with BYDAY)/MONTHLY/YEARLY with INTERVAL, COUNT, UNTIL and EXDATE. TZID times are read as local time.
  - About 10 minutes before an event, the notch shows "In 10 min: <event>".
  - The Notification Center shows an **Up Next** card above the month calendar with the next three events of today and tomorrow.
  - Windows' own calendar isn't read: an unpackaged app can't open the appointment store, and the Mail & Calendar app has been retired.

**Tested:**
- A pipe activity: card, ring at rest ("70%"), finished card with a check.
- A fake download: ring with size and speed, then the Downloaded card.
- A test `.ics` file: "In 8 min: Design review" in the notch, and Up Next with a timed event and a recurring one.

**Not tested here:** USB (no removable drive was connected) and Bluetooth connect (no device connected). The Bluetooth watcher started without errors.

## v1.0 — Phase 4: power-user shell

- **Per-app volume.** Control Center → Sound (the chevron) lists every app playing sound on the default speaker, with its icon, a volume slider, a mute button and a live level meter. Apps that start or stop appear or disappear within 2 seconds. Built on Core Audio (`IAudioSessionManager2`, `ISimpleAudioVolume`, `IAudioMeterInformation`); the meters poll at 20 Hz only while that page is open.
- **Focus.** A Focus tile in the Control Center turns Windows' own Do Not Disturb on or off (the shell's quiet-hours state, so Windows and GlassIsland agree). While it's on, notifications are still collected in the Notification Center but no longer drop out of the notch. Optional: `[Focus] Pomodoro=1` (Settings → Island) starts a 25-minute notch timer with Focus and turns Focus off when it ends. Right-click the tile for Windows' notification settings.
- **Virtual desktops.** With more than one desktop, the full top bar shows one dot per desktop and the current desktop's name. Scroll over it, or scroll sideways / two-finger swipe anywhere on the bar, to switch; click it for Task View. `[Dock] CurrentDesktopOnly` (on by default, like Windows) decides whether the dock's running dots include windows on other desktops. The state is read from Explorer's registry keys and watched with `RegNotifyChangeKeyValue`: no polling.
- **Weather.** The top bar shows the current conditions ("☀ 20°"); click it (or open the Notification Center) for a card with the next 6 hours and 5 days. Location comes from Windows' location service, rounded to about 1 km, and is sent to `api.open-meteo.com` (free, no account) every 30 minutes; nothing else leaves the PC. Units follow Windows' home region (`[Weather] Units`: 0 auto, 1 °C, 2 °F). Turn it off under Settings → Top bar → Weather.
- **Snap at the notch.** Drag a window by its title bar into the top centre: four drop targets appear below the notch (Left half, Maximize, Centre, Right half). Drop on one to place the window; move away to dismiss. `[Window] SnapToNotch`. Windows' own snap bar (also at the top centre) can still appear; GlassIsland's targets sit just below it.

**Tested here:** the weather pill and forecast card (live data, °C from the Egypt home region); Focus on and off (Windows accepted it; the notch confirmed); the mixer listing a real app with its icon within 2 s; a test window dragged to the notch and dropped on Left, which filled the left half of the screen.

**Not tested here:** switching virtual desktops (this PC has one desktop, and making another would move your windows), the mixer's mute and slider with a real app producing sound (tested with a silent sound only), and the Pomodoro option.

## v1.0 — Phase 5: productivity tools

- **Text Extractor** (OCR): from the Launcher ("text extractor", "ocr") or the Control Center footer (Aa button).
  The screen freezes and dims; drag a box round any text. `Windows.Media.Ocr` reads it (your Windows languages, else
  English), the text goes to the clipboard and the notch says **Text copied**. Esc cancels.
- **Color Picker**: Launcher ("color picker", "eyedropper") or the Control Center footer (palette button).
  A 12× loupe follows the cursor; click (or Enter) copies the colour, right-click switches HEX → rgb() → hsl(),
  arrow keys nudge one pixel. The notch says **Colour copied**.
- Win+Shift+T / Win+Shift+C open the tools too, when no other app has those shortcuts (the log says if they're taken).
- **Clipboard pins and search**: hover a clipboard card and click its pin to keep it; pinned snippets stay first,
  never roll off, survive **Clear**, and are saved under `[Clipboard] Pins / Pin0…` (text only, up to 20).
  The 🔍 button in the Clipboard tab filters as you type; Enter copies the first match, Esc closes.
- **Launcher conversions**: `15 kg to lbs`, `42 c to f`, `10 km in miles`, `1 gib to mb`, `100 mph to kmh`
  (length, mass, temperature, volume, speed, data, area, time); `0xff to dec`, `255 to hex`, `255 to bin`, `0b1010 to dec`;
  `time in Tokyo`, `what time is it in London` (about 90 cities). Enter copies the result.
- **Shelf actions**: files held in the notch shelf get buttons — **Zip** (Windows' own `tar.exe`, saved next to the
  files), **Copy paths**, and for pictures **→ PNG**, **→ JPG** and **→ WebP** (only when Windows has a WebP encoder),
  done with WIC next to the originals. Progress and the result show in the notch; click the result to see the file.
- Open notch, activities and cards now stay above the top bar's corner pill.

## v1.0 — Phase 6: setup, presets, Arabic

- **Setup assistant.** On a fresh install (no `settings.ini`), or with `--wizard`, three questions:
  layout (notch + dock, or notch only), shell (alongside the taskbar, or replace it) and glass
  (native blur or liquid glass). Settings → General → Setup assistant runs it again.
- **Presets** (Settings → General): macOS Style, Minimal Notch, Gaming (zero overhead) and
  Windows 11 Glass each set a whole look in one click.
- **Back up settings:** Export… / Import… save or load a `.glassisland` file (a copy of
  `settings.ini`). Imports are checked before they replace anything.
- **Arabic and right-to-left.** Settings → General → Language: Windows' language, English or
  العربية. Arabic mirrors the Settings window, setup assistant, notch, Control Center,
  Notification Center, Launcher and menus. Translations live in `lang/ar-EG.lang` (built in);
  a copy in `%APPDATA%\GlassIsland\lang\` overrides it, one `English = translation` per line.
- The update checker was left out on purpose: GlassIsland never contacts GitHub.

## v1.0 — Top edge, search and motion polish

- **The notch and the bar share the top edge.** Each publishes its live edges (`src/TopEdge.h`)
  and they keep a 12-DIP gap:
  - The corner pill and the full-width bar drop tray icons, graphs and weather that would sit
    under the notch, and bring them back as it shrinks. The hidden tray icons are behind a
    **»** button that lists them.
  - In the full-width bar the app name shortens before it reaches the notch.
  - The notch never grows into the clock, battery, sound or network icons.
- **Design tokens** in `src/Theme.h`: panel / card / row radii, a 4-8-12-16-20 spacing rhythm,
  three ink tiers, rim and hairline colours. The notch is now obsidian `#08080B` with a faint
  highlight along its bottom edge.
- **Steady digits:** short labels with numbers (clocks, timers, battery %, graphs) use tabular
  figures, so a ticking clock never jitters.
- **Search:**
  - the letters a result matched light up in the accent colour ("vsc" → **V**isual **S**tudio **C**ode);
  - `#3b82f6` or `rgb(59, 130, 246)` shows the colour and converts it (Enter copies);
  - `20% of 450`, `1080 px to rem`, `2 rem to px`, `12 pt to px`;
  - `> ipconfig` runs a command in a new Command Prompt window;
  - `kill notepad` asks a running app's windows to close (it can still ask to save);
  - Chrome, Edge and Brave bookmarks show up as results. They're read from the local
    `Bookmarks` files in the background; nothing leaves the PC.
- **Launchpad entrance:** icons scale from 0.88 and fade in, rippling out from the centre;
  skipped with Reduce motion.
- **Everything search:** when voidtools Everything is running, file results come from it over its
  IPC (whole PC, a few milliseconds); otherwise Windows Search is used as before.
- **Launchpad filter pills** under the search field: All, Pinned, Productivity, Dev Tools,
  Media & Games, System. Apps are grouped by words in their names; a new group ripples in.
- **Dock:** the running indicator is a 12 × 3 pill with an accent glow when the app is in front
  (6 wide otherwise); the pinned | running divider is a 1 × 18 hairline.
- Not done: "Pin to Dock" (the dock mirrors the Windows taskbar's pins, which apps can't add to)
  and the update checker (left out on purpose).

## v1.0 — New Start menu: macOS 26-style Spotlight

- **Win key / dock Search / top-bar button** open Spotlight: one wide glass bar floating near
  the top of the screen. Empty, it shows quick buttons — **Apps** (the Launchpad grid),
  **Files** (`file:`), **Settings** (`set:`), **Tools** (Text Extractor, Color Picker) and
  **Web** (`web:`).
- As you type, the same piece of glass grows down into a card: results on the left with the
  matched letters highlighted, a live preview of the selected one on the right (app icon and
  name, a calculation, a colour swatch, or the file's own preview). Typing and the arrow keys
  keep working while a file preview shows.
- **The dock's Launchpad tile** opens the app grid directly.
- New default `[Launcher] Style=2`; Settings → Shortcuts → Launcher style switches back to the
  full-screen Launchpad (0) or the panel (1).
- **Floating app grid:** the Launchpad grid (Apps button / dock tile) is now a rounded glass card
  floating in the middle of the screen instead of covering it; pages slide inside the card and a
  click outside it closes it.
- **Installer fix:** Setup now also waits for the taskbar watchdog (a second process running the
  same file) to exit, and retries the copy for a few seconds if the file is still held, instead
  of failing and leaving GlassIsland closed.
- **No shadow** around Spotlight and the floating app grid (`Renderer::SetNoShadow`).
- **Your own dock:** right-click a pinned app → **Remove from Dock**; right-click a running app →
  **Keep in Dock**; right-click an app in Spotlight / the app grid → **Add to Dock**. Saved as
  `[Dock] Hidden=` (taskbar pins hidden from the dock only) and `[Dock] Added=` (your own pins);
  the Windows taskbar's pins are not changed.

### Corners setting, tighter shadows and the Bento app grid (v1.0)
- **Settings → Island → Corners:** Sharp (square), Crisp (2 px), Soft (6 px, 12 px on panels; the default) or Rounded (the original look). One setting drives every surface: notch, bar, dock, panels, cards, menus and the glass shader. All but Rounded also straighten the notch's shoulders.
- **Shadows:** the glass shadow is shorter and sits below the surface (about `0 4px 12px` at 24%); the notch's shadow only drops straight down, so it never spreads toward the top bar.
- **Notch / bar gap:** 16 px, counting the corner pill's own left end, so its background never runs under the notch.
- **Bento app grid:** search on the left with tabs underneath (All, Pinned, Creative & Dev, Productivity, System) and a gliding accent underline; the app grid on the left; a rail on the right with the date and time, 4 recent files, tool tiles (Text Extractor, Color Picker, Clipboard, Settings) and power buttons (Lock, Sleep, Hibernate, Restart, Shut down). The Clipboard tile opens the notch on its Clipboard tab.

### Faster dock, sharper icons
Measured with `[Debug] FrameLog=1` while sweeping the mouse along the dock (3 passes):
- **Before:** dock frames took up to 20 ms to draw, with a 78 ms freeze. Every frame resampled each full-size (up to 256 px) icon with the most expensive filter, and re-built the 36-tooth Settings gear outline on the CPU.
- **Now:** no slow frames or freezes in the same test, nor while opening the notch or sweeping the top bar.
- **How:** each icon gets a second copy, scaled once with high quality to its resting size and drawn 1:1 at device pixels (sharper, nearly free). Magnified icons use the big copy with a cheap linear filter. The Settings gear is drawn once into bitmaps.
- **Look:** each icon sits on a soft contact shadow, like the Mac dock.

### Song lyrics in the notch
- While a song plays, the resting notch widens into a lyrics pill showing the current line; hovering or opening the notch shows the line in the album colour in place of the artist. Lines fade in as the song reaches them, with one timer per line, so nothing redraws in between.
- Lyrics come from [LRCLIB](https://lrclib.net) (free, no account). Only the song's title, artist and length are sent, once per song, on a background thread. Exact match first, then a search, since players often add "(Official Video)" and similar to titles.
- Songs that only have untimed lyrics there get their lines spread evenly across the song (approximate timing).
- Off: Settings → Island → Song lyrics, `[Island] Lyrics=0`.

### Wi-Fi page: no wait for networks
Windows takes 2–4 s to scan for networks. The scan now starts when the Control Center opens rather than when the Wi-Fi page does, so the list is usually complete by the time you click the arrow. A "Searching for networks…" row shows while a scan is running.

### Open the island only on click
On by default (`[Island] ClickOnly=1`, Settings → Island → Open only on click). Hovering just lights the island up; a click opens it, and a second click (or moving the mouse away) closes it. Turn it off to get the old hover peek back.

### Quiet while you work
On by default (`[Island] QuietWhileBusy=1`, Settings → Island → Quiet while you work):
- While you type (any key in the last 1.5 s), cards don't pop out of the notch: they wait and show once you pause. If you type non-stop, they show after 20 s at most.
- Over a fullscreen app, notification cards don't pop out at all; they stay in the Notification Center.
- GlassIsland's own notices (crash recovery, safe mode) always show.
- Cards also stay up for less time: notifications 3.5 s (was 4.5), other cards 6 s (was 9).
- Idle cost, measured on the installed copy: about 16 ms of CPU every 15 s, 22 MB of RAM in use.

### Wi-Fi icon: one click opens, the next closes
The top bar's Wi-Fi icon opens the Control Center straight on the Wi-Fi list (or the Control Center itself when Wi-Fi is off). Clicking the icon again closes it. Before, that second click closed the panel by taking focus away and then reopened it at once; the panel now ignores a reopen within 350 ms of closing. Sound and battery icons toggle the same way.
# Maintenance and reliability

- Extracted launcher search, conversion, Live Activities JSON parsing, Settings field data and setup wizard, Island live activity and clipboard views, dock rendering, and top-level window tracking into focused source files.
- Added CTest coverage for real settings INI loading and legacy-key migration, conversions, launcher matching/color parsing, and malformed or valid Live Activities JSON.
- Owned the dock's icon and recycle-bin workers and added shutdown cleanup for queued icon results. The wallpaper accent worker is also joined during app shutdown.
- Made the build script recover when a generated CMake cache belongs to another checkout.
- Reorganized the README, kept the previous detailed feature history, and added a compatibility checklist.

# GlassIsland feature history

