#include "AudioMixer.h"
#include <mmdeviceapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <map>

using Microsoft::WRL::ComPtr;

namespace {
std::wstring Describe(DWORD pid, std::wstring& exe) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    wchar_t path[MAX_PATH * 2]{};
    DWORD n = ARRAYSIZE(path);
    const bool ok = QueryFullProcessImageNameW(p, 0, path, &n) != 0;
    CloseHandle(p);
    if (!ok) return {};
    exe = path;
    // FileDescription ("Google Chrome"), else the exe name without ".exe"
    DWORD h = 0;
    const DWORD sz = GetFileVersionInfoSizeW(path, &h);
    if (sz) {
        std::vector<BYTE> buf(sz);
        if (GetFileVersionInfoW(path, 0, sz, buf.data())) {
            struct Lang { WORD lang, cp; } *langs = nullptr;
            UINT len = 0;
            if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&langs), &len) && len >= sizeof(Lang)) {
                wchar_t key[64];
                swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", langs[0].lang, langs[0].cp);
                wchar_t* desc = nullptr;
                if (VerQueryValueW(buf.data(), key, reinterpret_cast<void**>(&desc), &len) && desc && len > 1 && desc[0]) return desc;
            }
        }
    }
    std::wstring name = exe.substr(exe.find_last_of(L'\\') + 1);
    if (name.size() > 4) name.resize(name.size() - 4);
    return name;
}

void IconOf(const std::wstring& exe, MixerApp& a) {
    SHFILEINFOW fi{};
    if (exe.empty() || !SHGetFileInfoW(exe.c_str(), 0, &fi, sizeof(fi), SHGFI_ICON | SHGFI_LARGEICON) || !fi.hIcon) return;
    const int s = 32;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), s, -s, 1, 32, BI_RGB};
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(dc, bmp);
        DrawIconEx(dc, 0, 0, fi.hIcon, s, s, 0, nullptr, DI_NORMAL);
        SelectObject(dc, old);
        a.icon.assign(static_cast<BYTE*>(bits), static_cast<BYTE*>(bits) + s * s * 4);
        bool anyAlpha = false;
        for (size_t i = 3; i < a.icon.size(); i += 4) anyAlpha |= a.icon[i] != 0;
        for (size_t i = 0; i < a.icon.size(); i += 4) {  // premultiply (icons without alpha: opaque)
            const BYTE al = anyAlpha ? a.icon[i + 3] : 255;
            a.icon[i + 3] = al;
            for (int c = 0; c < 3; ++c) a.icon[i + c] = static_cast<BYTE>(a.icon[i + c] * al / 255);
        }
        a.iconW = a.iconH = s;
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(dc);
    DestroyIcon(fi.hIcon);
}
}  // namespace

namespace {
std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}
}  // namespace

bool AudioMixer::SourceMatches(const std::wstring& aumid, const std::wstring& exePath) {
    if (aumid.empty() || exePath.empty()) return false;
    const std::wstring path = Lower(exePath), id = Lower(aumid);
    std::wstring file = path.substr(path.find_last_of(L'\\') + 1);
    if (file.size() > 4 && file.compare(file.size() - 4, 4, L".exe") == 0) file.resize(file.size() - 4);
    const size_t bang = id.find(L'!');
    // desktop apps: "spotify.exe", "chrome", "msedge", or a full exe path
    std::wstring stem = bang == std::wstring::npos ? id : id.substr(bang + 1);
    stem = stem.substr(stem.find_last_of(L'\\') + 1);
    if (stem.size() > 4 && stem.compare(stem.size() - 4, 4, L".exe") == 0) stem.resize(stem.size() - 4);
    if (!stem.empty() && stem == file) return true;
    // packaged apps: the package's name appears in its install folder ("\\microsoft.zunemusic_11.2...")
    if (bang != std::wstring::npos) {
        const std::wstring family = id.substr(0, bang);
        const size_t us = family.find(L'_');
        const std::wstring name = us == std::wstring::npos ? family : family.substr(0, us);
        if (!name.empty() && path.find(L"\\" + name + L"_") != std::wstring::npos) return true;
    }
    return false;
}

bool AudioMixer::SourceVolume(const std::wstring& aumid, float& volume) {
    return !aumid.empty() && Nudge([&](const std::wstring& exe) { return SourceMatches(aumid, exe); }, 0.f, volume);
}

bool AudioMixer::NudgeSource(const std::wstring& aumid, float delta, float& volume) {
    return Nudge([&](const std::wstring& exe) { return SourceMatches(aumid, exe); }, delta, volume);
}

bool AudioMixer::NudgeApp(const std::wstring& exePath, float delta, float& volume) {
    if (exePath.empty()) return false;
    return Nudge([&](const std::wstring& exe) { return _wcsicmp(exe.c_str(), exePath.c_str()) == 0; }, delta, volume);
}

bool AudioMixer::Nudge(const std::function<bool(const std::wstring&)>& matches, float delta, float& volume) {
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDevice> dev;
    ComPtr<IAudioSessionManager2> mgr;
    ComPtr<IAudioSessionEnumerator> sessions;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev)) ||
        FAILED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &mgr)) ||
        FAILED(mgr->GetSessionEnumerator(&sessions)))
        return false;
    int n = 0;
    sessions->GetCount(&n);
    std::map<DWORD, bool> match;  // pid -> runs exePath
    bool found = false, haveLevel = false;
    float level = 0.f;
    for (int i = 0; i < n; ++i) {
        ComPtr<IAudioSessionControl> c;
        ComPtr<IAudioSessionControl2> c2;
        ComPtr<ISimpleAudioVolume> vol;
        if (FAILED(sessions->GetSession(i, &c)) || FAILED(c.As(&c2)) || FAILED(c.As(&vol))) continue;
        AudioSessionState st = AudioSessionStateExpired;
        c->GetState(&st);
        if (st == AudioSessionStateExpired || c2->IsSystemSoundsSession() == S_OK) continue;
        DWORD pid = 0;
        c2->GetProcessId(&pid);
        if (!pid) continue;
        auto m = match.find(pid);
        if (m == match.end()) {
            std::wstring exe;
            HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (p) {
                wchar_t path[MAX_PATH * 2]{};
                DWORD len = ARRAYSIZE(path);
                if (QueryFullProcessImageNameW(p, 0, path, &len)) exe = path;
                CloseHandle(p);
            }
            m = match.emplace(pid, !exe.empty() && matches(exe)).first;
        }
        if (!m->second) continue;
        if (!haveLevel) {  // every session moves to the first one's new level, so they stay together
            float cur = 1.f;
            vol->GetMasterVolume(&cur);
            BOOL muted = FALSE;
            vol->GetMute(&muted);
            if (muted && (delta > 0.f || delta == 0.f)) cur = 0.f;  // a read (delta 0) reports muted as 0
            level = std::clamp(cur + delta, 0.f, 1.f);
            level = std::round(level * 100.f) / 100.f;
            haveLevel = true;
        }
        found = true;
        if (delta == 0.f) break;  // just reading
        vol->SetMasterVolume(level, nullptr);
        if (delta > 0.f) vol->SetMute(FALSE, nullptr);
    }
    if (found) volume = level;
    return found;
}

std::vector<MixerApp> AudioMixer::List() {
    std::vector<MixerApp> out;
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDevice> dev;
    ComPtr<IAudioSessionManager2> mgr;
    ComPtr<IAudioSessionEnumerator> sessions;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev)) ||
        FAILED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &mgr)) ||
        FAILED(mgr->GetSessionEnumerator(&sessions)))
        return out;
    int n = 0;
    sessions->GetCount(&n);
    std::map<DWORD, size_t> byPid;
    for (int i = 0; i < n; ++i) {
        ComPtr<IAudioSessionControl> c;
        ComPtr<IAudioSessionControl2> c2;
        if (FAILED(sessions->GetSession(i, &c)) || FAILED(c.As(&c2))) continue;
        AudioSessionState st = AudioSessionStateExpired;
        c->GetState(&st);
        if (st == AudioSessionStateExpired) continue;
        DWORD pid = 0;
        c2->GetProcessId(&pid);
        const bool sys = c2->IsSystemSoundsSession() == S_OK;
        if (!pid && !sys) continue;
        if (pid == GetCurrentProcessId()) continue;
        if (byPid.count(pid)) continue;  // one row per app (Chrome has several sessions)
        MixerApp a;
        a.pid = pid;
        a.system = sys;
        c.As(&a.vol);
        c.As(&a.meter);
        if (!a.vol) continue;
        std::wstring exe;
        if (sys) a.name = L"System sounds";
        else a.name = Describe(pid, exe);
        if (a.name.empty()) {
            LPWSTR dn = nullptr;
            if (SUCCEEDED(c->GetDisplayName(&dn)) && dn) a.name = dn;
            CoTaskMemFree(dn);
        }
        if (a.name.empty()) continue;
        IconOf(exe, a);
        byPid[pid] = out.size();
        out.push_back(std::move(a));
    }
    Peaks(out);
    // System sounds last, the rest by name
    std::stable_sort(out.begin(), out.end(), [](const MixerApp& x, const MixerApp& y) {
        if (x.system != y.system) return !x.system;
        return _wcsicmp(x.name.c_str(), y.name.c_str()) < 0;
    });
    return out;
}

void AudioMixer::Peaks(std::vector<MixerApp>& apps) {
    for (MixerApp& a : apps) {
        float p = 0.f;
        if (a.meter && SUCCEEDED(a.meter->GetPeakValue(&p))) a.peak = p;
        if (a.vol) {
            a.vol->GetMasterVolume(&a.volume);
            BOOL m = FALSE;
            a.vol->GetMute(&m);
            a.muted = m != FALSE;
        }
    }
}

void AudioMixer::SetVolume(MixerApp& a, float v) {
    if (!a.vol) return;
    a.volume = std::clamp(v, 0.f, 1.f);
    a.vol->SetMasterVolume(a.volume, nullptr);
    if (a.muted && a.volume > 0.f) SetMute(a, false);
}

void AudioMixer::SetMute(MixerApp& a, bool mute) {
    if (!a.vol) return;
    a.muted = mute;
    a.vol->SetMute(mute ? TRUE : FALSE, nullptr);
}
