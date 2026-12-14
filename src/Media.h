#pragma once
#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Snapshot of the current system media session (Spotify, browsers, Media Player...).
struct MediaInfo {
    bool hasSession = false;
    bool playing = false;
    bool canPrev = false, canNext = false, canSeek = false;
    std::wstring title, artist;
    std::wstring source;  // the playing app's AppUserModelID ("Spotify.exe", "Chrome", "...!App")
    double position = 0.0, duration = 0.0;  // seconds; duration 0 = app gives no timeline
    LONGLONG stampQpc = 0;                  // QueryPerformanceCounter time of `position`
    std::shared_ptr<const std::vector<uint8_t>> thumb;  // encoded album art (png/jpg)
    uint32_t thumbId = 0;                               // changes when the art changes
};

// Watches Windows' global media sessions (event-driven, no polling). WinRT events
// arrive on thread-pool threads; the watcher posts `msg` to `notify` and the UI
// thread calls Get() for a copy.
class MediaWatcher {
public:
    MediaWatcher();
    ~MediaWatcher();

    void Start(HWND notify, UINT msg);
    MediaInfo Get() const;

    void PlayPause();
    void Next();
    void Previous();
    void Seek(double seconds);  // from the start of the track

    struct Impl;

private:
    std::shared_ptr<Impl> m_impl;
};
