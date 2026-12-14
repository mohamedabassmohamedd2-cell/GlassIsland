#pragma once
#include <windows.h>
#include <string>
#include <vector>

// Time-synced song lyrics from LRCLIB (lrclib.net, free, no account). Only the song's title,
// artist and length are sent. Fetched on a background thread; the result is posted to `notify`
// as `msg` with lParam = LyricsResult* (the receiver deletes it).
struct LyricLine {
    double t = 0.0;  // seconds into the song
    std::wstring text;
};
struct LyricsResult {
    std::wstring key;  // title + '\x1f' + artist, as requested
    std::vector<LyricLine> lines;  // empty: none found (or offline)
};
namespace Lyrics {
void Fetch(HWND notify, UINT msg, const std::wstring& title, const std::wstring& artist, double duration);
std::vector<LyricLine> ParseLrc(const std::wstring& lrc);
}  // namespace Lyrics
