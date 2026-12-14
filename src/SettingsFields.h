#pragma once
#include "Settings.h"
#include <cstddef>

namespace SettingsCatalog {
enum class Kind { Header, Toggle, Slider, Choice, Startup, Preview, OpenFile, Buttons };
struct Field {
    int tab;
    Kind kind;
    const wchar_t* label;
    const wchar_t* section = nullptr;
    const wchar_t* key = nullptr;
    bool Settings::*b = nullptr;
    float Settings::*f = nullptr;
    float lo = 0, hi = 1, step = 0.01f;
    float display = 1;
    const wchar_t* fmt = L"%.2f";
    bool live = true;
    int Settings::*i = nullptr;
    const wchar_t* options = nullptr;
    const wchar_t* help = nullptr;
    int action = 0;
    // shown only when this says so (e.g. Refraction only with liquid glass); null = always
    bool (*shown)(const Settings&) = nullptr;
    int picture = 0;  // > 0: the options are drawn as small preview pictures (see SettingsWindow::DrawPicture)
};
struct Tab { const wchar_t* name; wchar_t glyph; };
inline constexpr int kTabCount = 7;
extern const Tab kTabs[];
extern const wchar_t* kCorner;
extern const Field kFields[];
extern const int kFieldCount;
}
