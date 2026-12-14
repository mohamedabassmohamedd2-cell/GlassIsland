#include "Lyrics.h"
#include "LiveJson.h"
#include <winhttp.h>
#include <algorithm>
#include <thread>
#include "Log.h"
#include "BackgroundTasks.h"

namespace {
std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring Wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
std::wstring UrlEncode(const std::wstring& v) {
    static const char* hex = "0123456789ABCDEF";
    std::wstring out;
    for (unsigned char c : Utf8(v)) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<wchar_t>(c);
        } else {
            out += L'%';
            out += static_cast<wchar_t>(hex[c >> 4]);
            out += static_cast<wchar_t>(hex[c & 15]);
        }
    }
    return out;
}
std::string HttpGet(const std::wstring& path, DWORD& status) {
    std::string body;
    status = 0;
    HINTERNET s = WinHttpOpen(L"GlassIsland/1.0 (desktop notch lyrics)", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return body;
    WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    HINTERNET c = WinHttpConnect(s, L"lrclib.net", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         WINHTTP_FLAG_SECURE)
                    : nullptr;
    DWORD sz = sizeof(status);
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr) &&
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr) &&
        status == 200) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(r, &avail) && avail && body.size() < 2 * 1024 * 1024) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(r, chunk.data(), avail, &got) || !got) break;
            body.append(chunk.data(), got);
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return body;
}
}  // namespace

std::vector<LyricLine> Lyrics::ParseLrc(const std::wstring& lrc) {
    std::vector<LyricLine> lines;
    size_t i = 0;
    while (i < lrc.size()) {
        size_t e = lrc.find(L'\n', i);
        if (e == std::wstring::npos) e = lrc.size();
        std::wstring line = lrc.substr(i, e - i);
        i = e + 1;
        std::vector<double> stamps;  // a line can carry several [mm:ss.xx] tags
        size_t p = 0;
        while (p < line.size() && line[p] == L'[') {
            const size_t close = line.find(L']', p);
            if (close == std::wstring::npos) break;
            int mm = 0;
            double ss = 0;
            if (swscanf_s(line.substr(p + 1, close - p - 1).c_str(), L"%d:%lf", &mm, &ss) == 2) stamps.push_back(mm * 60.0 + ss);
            p = close + 1;
        }
        if (stamps.empty()) continue;
        std::wstring text = line.substr(p);
        while (!text.empty() && (text.front() == L' ')) text.erase(text.begin());
        while (!text.empty() && (text.back() == L' ' || text.back() == L'\r')) text.pop_back();
        for (double t : stamps) lines.push_back({t, text});
    }
    std::sort(lines.begin(), lines.end(), [](const LyricLine& a, const LyricLine& b) { return a.t < b.t; });
    return lines;
}

void Lyrics::Fetch(HWND notify, UINT msg, const std::wstring& title, const std::wstring& artist, double duration) {
    BackgroundTasks::Start(L"lyrics", [=] {
        auto* r = new LyricsResult{title + L'\x1f' + artist, {}};
        std::string synced;
        DWORD status = 0;
        // 1. exact match (title + artist [+ length]): the most reliable
        std::wstring path = L"/api/get?track_name=" + UrlEncode(title) + L"&artist_name=" + UrlEncode(artist);
        if (duration > 0) path += L"&duration=" + std::to_wstring(static_cast<int>(duration + 0.5));
        std::string body = HttpGet(path, status);
        bool found = false;
        std::string plain;  // untimed text: the fallback when nobody has synced this song
        double songLen = duration;
        LiveJson::Object obj;
        if (status == 200 && LiveJson::ParseObject(body, obj)) {
            if (auto it = obj.strings.find("syncedLyrics"); it != obj.strings.end() && !it->second.empty()) {
                synced = it->second;
                found = true;
            } else {
                if (auto itP = obj.strings.find("plainLyrics"); itP != obj.strings.end()) plain = itP->second;
                if (songLen <= 0 && obj.numbers.count("duration")) songLen = obj.numbers["duration"];
            }
        }
        // 2. a search: players often add "(Official Video)", "- Remastered"... to titles
        if (!found && status != 0) {
            body = HttpGet(L"/api/search?q=" + UrlEncode(title + L" " + artist), status);
            std::vector<LiveJson::Object> items;
            if (status == 200 && LiveJson::ParseArray(body, items)) {
                for (const auto& item : items) {
                    if (auto it = item.strings.find("syncedLyrics"); it != item.strings.end() && !it->second.empty()) {
                        synced = it->second;
                        found = true;
                        break;
                    }
                }
                if (!found && plain.empty()) {
                    for (const auto& item : items) {
                        if (auto itP = item.strings.find("plainLyrics"); itP != item.strings.end() && !itP->second.empty()) {
                            plain = itP->second;
                            if (songLen <= 0 && item.numbers.count("duration")) songLen = item.numbers.at("duration");
                            break;
                        }
                    }
                }
            }
        }
        if (found) {
            r->lines = ParseLrc(Wide(synced));
        } else if (!plain.empty() && songLen > 20) {
            // no timing anywhere: spread the lines evenly from just after the intro to near the end
            std::vector<std::wstring> text;
            const std::wstring w = Wide(plain);
            for (size_t i = 0; i < w.size();) {
                size_t e = w.find(L'\n', i);
                if (e == std::wstring::npos) e = w.size();
                std::wstring line = w.substr(i, e - i);
                while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
                if (!line.empty()) text.push_back(line);
                i = e + 1;
            }
            const double from = songLen * 0.06, to = songLen * 0.96;
            for (size_t i = 0; i < text.size(); ++i)
                r->lines.push_back({from + (to - from) * static_cast<double>(i) / static_cast<double>(text.size()), text[i]});
        }
        Log(L"Lyrics: %zu lines for \"%s\"", r->lines.size(), title.c_str());
        if (!BackgroundTasks::Post(notify, msg, 0, reinterpret_cast<LPARAM>(r))) delete r;
    });
}
