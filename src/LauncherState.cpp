// Launcher: pinned apps, folders and launch frecency (persisted in settings).
#include "GlassMenu.h"
#include "Launcher.h"
#include "LauncherCalc.h"
#include "LauncherSearch.h"
#include "L10n.h"
#include "Convert.h"
#include "Theme.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <powrprof.h>
#define SECURITY_WIN32
#include <security.h>
#include <secext.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <cwctype>
#include "Log.h"
#include <tlhelp32.h>
#include <mutex>
#include <thread>
#include <atomic>
#include "LauncherInternal.h"

using namespace LauncherDetail;

void Launcher::LoadPins() {
    m_pinsLoaded = true;
    std::wstring buf(8192, L'\0');
    const DWORD n = GetPrivateProfileStringW(L"Launcher", L"Pins", L"\x01", buf.data(), 8192, m_settings.path.c_str());
    buf.resize(n);
    m_pins.clear();
    LoadFolders();
    if (buf == L"\x01") {  // first run: a sensible set from what is installed
        for (const wchar_t* name : kDefaultPins) {
            const std::wstring lower = Lower(name);
            for (const AppEntry& a : m_apps)
                if (a.lower == lower && !IsPinned(a.id)) {
                    m_pins.push_back(a.id);
                    break;
                }
            if (m_pins.size() >= 12) break;
        }
        SavePins();
        return;
    }
    for (size_t i = 0; i < buf.size();) {
        size_t j = buf.find(L'|', i);
        if (j == std::wstring::npos) j = buf.size();
        if (j > i) m_pins.push_back(buf.substr(i, j - i));
        i = j + 1;
    }
}

void Launcher::SavePins() {
    std::wstring v;
    for (const std::wstring& id : m_pins) v += (v.empty() ? L"" : L"|") + id;
    IniWrite(L"Launcher", L"Pins", v.c_str(), m_settings.path.c_str());
}

bool Launcher::IsPinned(const std::wstring& id) const {
    return std::find(m_pins.begin(), m_pins.end(), id) != m_pins.end();
}

void Launcher::LoadFolders() {
    m_folders.clear();
    const int count = std::clamp<int>(GetPrivateProfileIntW(L"LauncherFolders", L"FolderCount", 0, m_settings.path.c_str()),
                                 0, 64);
    for (int i = 0; i < count; ++i) {
        wchar_t key[32]{}, value[4096]{};
        swprintf_s(key, L"Folder%d", i);
        if (!GetPrivateProfileStringW(L"LauncherFolders", key, L"", value, ARRAYSIZE(value), m_settings.path.c_str()))
            continue;
        std::wstring packed(value);
        const size_t split = packed.find(L'|');
        if (split == std::wstring::npos) continue;
        AppFolder folder;
        folder.name = packed.substr(0, split);
        for (size_t at = split + 1; at < packed.size();) {
            size_t end = packed.find(L'|', at);
            if (end == std::wstring::npos) end = packed.size();
            if (end > at) folder.apps.push_back(packed.substr(at, end - at));
            at = end + 1;
        }
        if (folder.apps.size() >= 2) m_folders.push_back(std::move(folder));
    }
}

void Launcher::SaveFolders() {
    IniWrite(L"LauncherFolders", L"FolderCount", std::to_wstring(m_folders.size()).c_str(), m_settings.path.c_str());
    for (size_t i = 0; i < m_folders.size(); ++i) {
        std::wstring packed = m_folders[i].name;
        for (const auto& id : m_folders[i].apps) packed += L"|" + id;
        wchar_t key[32]{};
        swprintf_s(key, L"Folder%u", static_cast<unsigned>(i));
        IniWrite(L"LauncherFolders", key, packed.c_str(), m_settings.path.c_str());
    }
}

void Launcher::CreateFolder(const std::wstring& first, const std::wstring& second) {
    if (first == second) return;
    int owner = -1;
    for (int i = 0; i < static_cast<int>(m_folders.size()); ++i) {
        if (std::find(m_folders[i].apps.begin(), m_folders[i].apps.end(), first) != m_folders[i].apps.end() ||
            std::find(m_folders[i].apps.begin(), m_folders[i].apps.end(), second) != m_folders[i].apps.end()) {
            owner = i;
            break;
        }
    }
    if (owner < 0) {
        m_folders.push_back({L"New Folder", {first, second}});
        owner = static_cast<int>(m_folders.size()) - 1;
    } else {
        auto& folder = m_folders[owner];
        for (const auto& id : {first, second})
            if (std::find(folder.apps.begin(), folder.apps.end(), id) == folder.apps.end()) folder.apps.push_back(id);
    }
    m_pins.erase(std::remove(m_pins.begin(), m_pins.end(), first), m_pins.end());
    m_pins.erase(std::remove(m_pins.begin(), m_pins.end(), second), m_pins.end());
    SavePins();
    SaveFolders();
    m_openFolder = owner;
    Kick();
}
void Launcher::TogglePin(const std::wstring& id) {
    auto it = std::find(m_pins.begin(), m_pins.end(), id);
    if (it != m_pins.end()) m_pins.erase(it);
    else if (m_pins.size() < static_cast<size_t>(kMaxPins)) m_pins.push_back(id);
    SavePins();
    Kick();
}

void Launcher::LoadFrecency() {
    m_frecencyLoaded = true;
    std::vector<wchar_t> section(65536, L'\0');
    const DWORD length = GetPrivateProfileSectionW(L"LauncherFrecency", section.data(),
                                                    static_cast<DWORD>(section.size()), m_settings.path.c_str());
    for (size_t i = 0; i < length;) {
        std::wstring entry(&section[i]);
        i += entry.size() + 1;
        const size_t equals = entry.find(L'=');
        if (equals == std::wstring::npos) continue;
        Frecency usage{};
        if (swscanf_s(entry.c_str() + equals + 1, L"%u,%lld", &usage.count, &usage.last) == 2 && usage.count)
            m_frecency.emplace(entry.substr(0, equals), usage);
    }
}

void Launcher::RecordLaunch(const std::wstring& id) {
    const std::wstring key = FrecencyKey(id);
    Frecency& usage = m_frecency[key];
    usage.count = std::min<unsigned>(usage.count + 1, 1000000);
    usage.last = static_cast<long long>(std::time(nullptr));
    wchar_t value[64]{};
    swprintf_s(value, L"%u,%lld", usage.count, usage.last);
    IniWrite(L"LauncherFrecency", key.c_str(), value, m_settings.path.c_str());
}

float Launcher::FrecencyScore(const std::wstring& id) const {
    const auto it = m_frecency.find(FrecencyKey(id));
    if (it == m_frecency.end() || !it->second.count) return 0.f;
    const double ageHours = (static_cast<double>(std::time(nullptr)) - it->second.last) / 3600.0;
    return LauncherSearch::FrecencyScore(it->second.count, ageHours);
}
const AppEntry* Launcher::FindApp(const std::wstring& id) const {
    for (const AppEntry& a : m_apps)
        if (a.id == id) return &a;
    return nullptr;
}

int Launcher::ForegroundCategory() {
    const HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (!fg || !GetWindowThreadProcessId(fg, &pid) || !pid || pid == GetCurrentProcessId()) return 0;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return 0;
    wchar_t path[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &size) != FALSE;
    CloseHandle(process);
    if (!ok) return 0;
    std::wstring name = Lower(LastComponent(path));
    if (const size_t dot = name.rfind(L'.'); dot != std::wstring::npos) name.erase(dot);
    if (name == L"explorer") return 0;  // the desktop and taskbar say nothing about the task at hand
    return LauncherSearch::AppCategory(name);
}
