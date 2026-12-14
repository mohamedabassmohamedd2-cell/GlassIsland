#include "LauncherSearch.h"
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <cwchar>

namespace LauncherSearch {
// Higher = better. Prefix > word start > substring > initials ("vsc") > in-order letters.
static float MatchScore(const std::wstring& hay, const std::wstring& q) {
    if (q.empty() || hay.empty()) return 0.f;
    if (!hay.compare(0, q.size(), q)) return 100.f - std::min<float>(static_cast<float>(hay.size() - q.size()), 30.f) * 0.3f;
    size_t first = hay.find(q);
    for (size_t p = first; p != std::wstring::npos; p = hay.find(q, p + 1))
        if (p > 0 && !iswalnum(hay[p - 1])) return 80.f - std::min<float>(static_cast<float>(p), 20.f) * 0.2f;
    if (first != std::wstring::npos) return 55.f;
    if (q.size() >= 2) {
        std::wstring initials;
        bool start = true;
        for (wchar_t c : hay) {
            if (iswalnum(c)) {
                if (start) initials += c;
                start = false;
            } else {
                start = true;
            }
        }
        if (!initials.compare(0, q.size(), q)) return 72.f;
        size_t i = 0;
        for (wchar_t c : hay)
            if (i < q.size() && c == q[i]) ++i;
        if (i == q.size()) return 28.f;
    }
    return 0.f;
}

float Score(const std::wstring& hay, const std::wstring& q) {
    float s = MatchScore(hay, q);
    if (s > 0.f || q.find(L' ') == std::wstring::npos) return s;
    float sum = 0.f;  // every word must match somewhere
    int n = 0;
    for (size_t i = 0; i < q.size();) {
        size_t j = q.find(L' ', i);
        if (j == std::wstring::npos) j = q.size();
        if (j > i) {
            const float w = MatchScore(hay, q.substr(i, j - i));
            if (w <= 0.f) return 0.f;
            sum += w;
            ++n;
        }
        i = j + 1;
    }
    return n ? sum / n * 0.8f : 0.f;
}

// Which characters of `hay` (lower case) the query matched, for highlighting: [start, length) ranges.
std::vector<std::pair<UINT32, UINT32>> MatchRanges(const std::wstring& hay, const std::wstring& q) {
    std::vector<std::pair<UINT32, UINT32>> out;
    if (q.empty() || hay.empty()) return out;
    const auto word = [&](const std::wstring& w) {
        if (w.empty()) return;
        if (const size_t p = hay.find(w); p != std::wstring::npos) {
            out.push_back({static_cast<UINT32>(p), static_cast<UINT32>(w.size())});
            return;
        }
        // initials ("vsc"): the first letter of each word
        std::vector<UINT32> starts;
        bool start = true;
        for (size_t i = 0; i < hay.size(); ++i) {
            if (iswalnum(hay[i])) {
                if (start) starts.push_back(static_cast<UINT32>(i));
                start = false;
            } else {
                start = true;
            }
        }
        size_t k = 0;
        for (UINT32 s : starts)
            if (k < w.size() && hay[s] == w[k]) ++k;
            else break;
        if (k == w.size()) {
            for (size_t i = 0; i < k; ++i) out.push_back({starts[i], 1});
            return;
        }
        size_t i = 0;  // letters in order
        for (size_t h = 0; h < hay.size() && i < w.size(); ++h)
            if (hay[h] == w[i]) {
                out.push_back({static_cast<UINT32>(h), 1});
                ++i;
            }
    };
    if (q.find(L' ') == std::wstring::npos || hay.find(q) != std::wstring::npos) {
        word(q);
    } else {
        for (size_t i = 0; i < q.size();) {
            size_t j = q.find(L' ', i);
            if (j == std::wstring::npos) j = q.size();
            word(q.substr(i, j - i));
            i = j + 1;
        }
    }
    return out;
}

// "#3b82f6", "#fff", "rgb(59, 130, 246)" -> 0xRRGGBB
int ParseColour(const std::wstring& q) {
    std::wstring s;
    for (wchar_t c : q) if (c != L' ') s += static_cast<wchar_t>(towlower(c));
    if (!s.empty() && s[0] == L'#') {
        const std::wstring h = s.substr(1);
        if ((h.size() != 6 && h.size() != 3) || h.find_first_not_of(L"0123456789abcdef") != std::wstring::npos) return -1;
        int v = static_cast<int>(wcstol(h.c_str(), nullptr, 16));
        if (h.size() == 3) v = ((v >> 8 & 15) * 17) << 16 | ((v >> 4 & 15) * 17) << 8 | (v & 15) * 17;
        return v;
    }
    int r = 0, g = 0, b = 0;
    if (swscanf_s(s.c_str(), L"rgb(%d,%d,%d)", &r, &g, &b) == 3 && r >= 0 && r < 256 && g >= 0 && g < 256 && b >= 0 && b < 256)
        return r << 16 | g << 8 | b;
    float hue = 0.f, sat = 0.f, light = 0.f;
    if (swscanf_s(s.c_str(), L"hsl(%f,%f%%,%f%%)", &hue, &sat, &light) == 3 ||
        swscanf_s(s.c_str(), L"hsl(%f,%f,%f)", &hue, &sat, &light) == 3) {
        if (sat < 0.f || sat > 100.f || light < 0.f || light > 100.f) return -1;
        hue = std::fmod(std::fmod(hue, 360.f) + 360.f, 360.f);
        const float S = sat / 100.f, L = light / 100.f;
        const float c = (1.f - std::fabs(2.f * L - 1.f)) * S, x = c * (1.f - std::fabs(std::fmod(hue / 60.f, 2.f) - 1.f));
        const float m = L - c / 2.f;
        float rf = 0.f, gf = 0.f, bf = 0.f;
        if (hue < 60.f) rf = c, gf = x;
        else if (hue < 120.f) rf = x, gf = c;
        else if (hue < 180.f) gf = c, bf = x;
        else if (hue < 240.f) gf = x, bf = c;
        else if (hue < 300.f) rf = x, bf = c;
        else rf = c, bf = x;
        const auto to8 = [m](float v) { return std::clamp(static_cast<int>(std::lround((v + m) * 255.f)), 0, 255); };
        return to8(rf) << 16 | to8(gf) << 8 | to8(bf);
    }
    return -1;
}

// tab -> AppCategory() values it shows: Creative & Dev = dev tools + media, then productivity, system
float FrecencyScore(unsigned count, double ageHours) {
    if (!count) return 0.f;
    const double decayed = std::log2(static_cast<double>(count) + 1.0) * std::exp2(-std::max(0.0, ageHours) / 168.0);
    return static_cast<float>(std::min(22.0, decayed * 6.0));
}
float ContextBoost(int appCategory, int foregroundCategory) {
    return appCategory != 0 && appCategory == foregroundCategory ? 6.f : 0.f;
}
bool InTab(int tab, int cat) { return tab == 2 ? (cat == 3 || cat == 4) : tab == 3 ? cat == 2 : tab == 4 ? cat == 5 : false; }
int AppCategory(const std::wstring& lowerNameAndId) {
    static const std::pair<int, const wchar_t*> kWords[] = {
        {3, L"code"}, {3, L"studio"}, {3, L"terminal"}, {3, L"powershell"}, {3, L"git"}, {3, L"python"}, {3, L"node"},
        {3, L"docker"}, {3, L"sql"}, {3, L"postman"}, {3, L"jetbrains"}, {3, L"intellij"}, {3, L"pycharm"},
        {3, L"android"}, {3, L"xampp"}, {3, L"burp"}, {3, L"wsl"}, {3, L"ubuntu"}, {3, L"ide"}, {3, L"developer"},
        {3, L"verifier"}, {3, L"antigravity"}, {3, L"cursor"}, {3, L"sdk"}, {3, L"devenv"}, {3, L"rider"},
        {4, L"steam"}, {4, L"epic games"}, {4, L"xbox"}, {4, L"game"}, {4, L"spotify"}, {4, L"vlc"}, {4, L"media"},
        {4, L"music"}, {4, L"photos"}, {4, L"video"}, {4, L"movie"}, {4, L"player"}, {4, L"netflix"}, {4, L"obs"},
        {4, L"camera"}, {4, L"paint"}, {4, L"canva"}, {4, L"discord"}, {4, L"pes"}, {4, L"fifa"}, {4, L"torrent"},
        {4, L"clipchamp"}, {4, L"photoshop"}, {4, L"premiere"}, {4, L"aura"},
        {5, L"settings"}, {5, L"control panel"}, {5, L"task manager"}, {5, L"explorer"}, {5, L"command prompt"},
        {5, L"registry"}, {5, L"disk"}, {5, L"device"}, {5, L"defender"}, {5, L"security"}, {5, L"cleanup"},
        {5, L"character map"}, {5, L"partition"}, {5, L"recovery"}, {5, L"armoury"}, {5, L"cloudflare"}, {5, L"vpn"},
        {5, L"driver"}, {5, L"system"}, {5, L"administrative"}, {5, L"7-zip"}, {5, L"winrar"}, {5, L"backup"},
        {5, L"snipping"}, {5, L"store"}, {5, L"update"},
        {2, L"word"}, {2, L"excel"}, {2, L"powerpoint"}, {2, L"outlook"}, {2, L"onenote"}, {2, L"teams"},
        {2, L"notion"}, {2, L"office"}, {2, L"access"}, {2, L"acrobat"}, {2, L"pdf"}, {2, L"notepad"},
        {2, L"calendar"}, {2, L"mail"}, {2, L"to do"}, {2, L"todo"}, {2, L"calculator"}, {2, L"chatgpt"},
        {2, L"claude"}, {2, L"gemini"}, {2, L"zoom"}, {2, L"slack"}, {2, L"whatsapp"}, {2, L"telegram"},
        {2, L"edge"}, {2, L"chrome"}, {2, L"firefox"}, {2, L"brave"}, {2, L"opera"}, {2, L"clock"}, {2, L"sticky"},
        {2, L"copilot"}, {2, L"click to do"},
    };
    for (const auto& [cat, word] : kWords)
        if (lowerNameAndId.find(word) != std::wstring::npos) return cat;
    return 0;
}


std::wstring FormatHsl(int rgb) {
    const double r = (rgb >> 16 & 255) / 255.0, g = (rgb >> 8 & 255) / 255.0, b = (rgb & 255) / 255.0;
    const double mx = std::max({r, g, b}), mn = std::min({r, g, b}), l = (mx + mn) / 2.0, d = mx - mn;
    double h = 0.0, s = 0.0;
    if (d > 1e-9) {
        s = d / (1.0 - std::fabs(2.0 * l - 1.0));
        if (mx == r) h = std::fmod((g - b) / d, 6.0);
        else if (mx == g) h = (b - r) / d + 2.0;
        else h = (r - g) / d + 4.0;
        h *= 60.0;
        if (h < 0) h += 360.0;
    }
    wchar_t out[48];
    swprintf_s(out, L"hsl(%d, %d%%, %d%%)", static_cast<int>(std::lround(h)) % 360, static_cast<int>(std::lround(s * 100.0)),
               static_cast<int>(std::lround(l * 100.0)));
    return out;
}

}  // namespace LauncherSearch

