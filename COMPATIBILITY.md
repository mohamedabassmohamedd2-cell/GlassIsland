# Compatibility checklist

Run this checklist on a disposable test profile or machine before a release. Record the Windows build, GPU, display count, scaling, and result for each item. A successful compile does not verify these desktop integrations.

## Verification record

- Observed environment: Windows 11 Home Single Language, x64, build 26300; one 1536×864 display; system DPI 96.
- Release build and automated unit tests passed on this environment.
- The interactive checklist below has not been exercised across display configurations or with taskbar replacement enabled.

## Platform and display

- [ ] Windows 11 current supported release; record exact build number.
- [ ] Confirm behavior on a secondary Windows build before claiming compatibility.
- [ ] One display at 100%, 125%, 150%, and 200% scaling.
- [ ] Mixed DPI across two or more monitors; move a window and GlassIsland surfaces between monitors.
- [ ] Add, remove, rotate, and change resolution of a display while running.
- [ ] Sleep, resume, lock, unlock, sign out, and restart Explorer.

## Shell integration and recovery

- [ ] Normal mode: taskbar, tray icons, launcher, dock, and top bar remain usable.
- [ ] Enable taskbar replacement, then disable it from Settings and from the rescue hotkey (Ctrl+Shift+Win+T).
- [ ] Quit normally while replacing the taskbar; verify Explorer's taskbar and tray return.
- [ ] Force-terminate the process in a disposable session; verify watchdog restoration and next-start recovery.
- [ ] Restart Explorer while replacement is enabled; verify tray icon handoff and taskbar state.
- [ ] Check startup, upgrade, uninstall, and failed-install recovery with the per-user installer.

## Graphics and input

- [ ] Liquid glass enabled/disabled; verify capture exclusion and screenshot visibility preference.
- [ ] GPU device reset or driver restart; verify renderer recovery or a safe fallback.
- [ ] Fullscreen game/video, presentation, and maximized windows; verify hide/reserve-space behavior.
- [ ] Win, Win+A, Win+N, scrolling, touch/trackpad gestures, and rescue hotkey; check for conflicts with Windows shortcuts.
- [ ] Verify click-through and focus behavior for notch, dock, launcher, menus, and panels.

## Permissions and optional services

- [ ] Wi-Fi scan with Location permission on and off; verify the app explains the permission requirement.
- [ ] Camera/microphone privacy indicators with permissions on and off.
- [ ] Weather enabled and disabled; confirm location/network errors fail gracefully.
- [ ] Lyrics enabled and disabled; confirm network failure does not block playback or shutdown.
- [ ] Live activity pipe enabled; verify only the current user and SYSTEM can connect.
- [ ] Notification database unavailable or locked; verify other features continue working.

## Accessibility and language

- [ ] English and Arabic; check right-to-left layout and text clipping.
- [ ] Keyboard-only navigation and focus indication in Settings, launcher, control center, and notification center.
- [ ] Windows text scaling, high contrast, and reduce-motion settings.
