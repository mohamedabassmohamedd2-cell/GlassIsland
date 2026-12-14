#pragma once
#include <windows.h>

// Per-user install without admin rights and without a separate installer tool:
//  - run the exe under a name containing "Setup" (GlassIsland-Setup.exe) -> installs to
//    %LOCALAPPDATA%\Programs\GlassIsland, adds a Start menu shortcut and an entry in
//    Settings > Apps (with Uninstall), then starts the installed copy.
//  - "GlassIsland.exe --uninstall" (what Settings > Apps runs) removes all of that.
namespace Installer {
constexpr UINT kQuitMsg = WM_APP + 8;  // posted to a running instance's host window

// Returns true if this launch was an install/uninstall run (the process should then exit).
bool HandleCommandLine(int& exitCode);
}
