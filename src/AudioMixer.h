#pragma once
#include <windows.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <functional>

// Per-app volume (v1.0 Phase 4): the default speaker's audio sessions through Core Audio
// (IAudioSessionManager2 / ISimpleAudioVolume / IAudioMeterInformation). UI thread.
struct MixerApp {
    DWORD pid = 0;
    std::wstring name;
    float volume = 1.f, peak = 0.f;
    bool muted = false, system = false;
    UINT iconW = 0, iconH = 0;
    std::vector<BYTE> icon;  // premultiplied BGRA
    Microsoft::WRL::ComPtr<ISimpleAudioVolume> vol;
    Microsoft::WRL::ComPtr<IAudioMeterInformation> meter;
};

class AudioMixer {
public:
    std::vector<MixerApp> List();               // active / recently active sessions, one per app
    static void Peaks(std::vector<MixerApp>& apps);  // refresh peak + volume + mute
    static void SetVolume(MixerApp& app, float v);
    static void SetMute(MixerApp& app, bool mute);
    // Every live session whose process runs `exePath` (case-insensitive; Chrome plays from child
    // processes of the same exe) moves by `delta` (-1..1). Raising unmutes. Returns false when the
    // app has no audio session; `volume` gets the resulting level.
    static bool NudgeApp(const std::wstring& exePath, float delta, float& volume);
    // The same for the app behind a media session, by its AppUserModelID: "Spotify.exe",
    // "Chrome", "SpotifyAB.SpotifyMusic_zpdnekdrzrea0!Spotify", "Microsoft.ZuneMusic_8wekyb3d8bbwe!...".
    static bool NudgeSource(const std::wstring& aumid, float delta, float& volume);
    // Pure matching rule behind NudgeSource (unit-tested): does a process at `exePath` belong to `aumid`?
    static bool SourceMatches(const std::wstring& aumid, const std::wstring& exePath);
    // the volume of the first live session of that app (0..1; muted reads 0)
    static bool SourceVolume(const std::wstring& aumid, float& volume);

private:
    static bool Nudge(const std::function<bool(const std::wstring&)>& matches, float delta, float& volume);
};
