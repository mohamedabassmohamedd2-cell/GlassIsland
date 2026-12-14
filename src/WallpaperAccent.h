#pragma once
#include <windows.h>
#include <string>

// "Wallpaper-tinted accent" (bonus phase): the most vivid colour family of the
// desktop wallpaper, tuned to stay readable as a UI accent (switches, sliders,
// selection, the status dot). Runs once per wallpaper change on a 64x64 sample.
namespace WallpaperAccent {
// Signature of the current wallpaper (path + last write time): cheap change detection.
std::wstring Signature();
// false when there is no image wallpaper (solid colour, or the file can't be read)
bool Compute(float out[3]);
}  // namespace WallpaperAccent
