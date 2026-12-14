#pragma once

#include <algorithm>
#include <cwchar>

namespace SettingsParse {
inline float Float(const wchar_t* text, float fallback, float minimum, float maximum) {
    if (!text || !*text) return fallback;
    wchar_t* end = nullptr;
    const float value = std::wcstof(text, &end);
    if (end == text) return fallback;
    return std::clamp(value, minimum, maximum);
}
}
