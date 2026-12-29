#pragma once
#include <windows.h>
#include <functional>
#include <memory>

#include "Media.h"

// Three stand-alone windows, each opened from the Start menu and gone when closed:
// a teleprompter under the camera, a camera mirror, and a full-screen listening room.
// All on the UI thread; only the camera reader and the lyrics fetch run elsewhere.
namespace Studio {
void Init(HINSTANCE instance);
void ToggleTeleprompter();  // text comes from the clipboard (Ctrl+V reloads it)
void ToggleMirror();        // the camera is held only while the window is open
void ToggleListeningRoom();
struct Player {
    std::function<MediaInfo()> media;
    std::function<void()> playPause, next, previous;
};
void SetPlayer(Player player);
void CloseAll();
}  // namespace Studio
