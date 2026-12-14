#include "Extras.h"
#include "Log.h"
#include <winhttp.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Devices.Geolocation.h>
#include <cmath>
#include <cstdio>
#include <string>

namespace wdg = winrt::Windows::Devices::Geolocation;

std::wstring WeatherIcon(int c, bool day) {
    if (c == 0) return day ? L"\u2600\uFE0F" : L"\U0001F319";
    if (c <= 2) return day ? L"\u26C5" : L"\u2601\uFE0F";
    if (c == 3) return L"\u2601\uFE0F";
    if (c == 45 || c == 48) return L"\U0001F32B\uFE0F";
    if (c >= 51 && c <= 67) return L"\U0001F327\uFE0F";
    if (c >= 71 && c <= 77) return L"\u2744\uFE0F";
    if (c >= 80 && c <= 82) return L"\U0001F326\uFE0F";
    if (c == 85 || c == 86) return L"\U0001F328\uFE0F";
    if (c >= 95) return L"\u26C8\uFE0F";
    return L"\U0001F321\uFE0F";
}

const wchar_t* WeatherText(int c) {
    if (c == 0) return L"Clear";
    if (c <= 2) return L"Partly cloudy";
    if (c == 3) return L"Cloudy";
    if (c == 45 || c == 48) return L"Fog";
    if (c >= 51 && c <= 57) return L"Drizzle";
    if (c >= 61 && c <= 67) return L"Rain";
    if (c >= 71 && c <= 77) return L"Snow";
    if (c >= 80 && c <= 82) return L"Showers";
    if (c == 85 || c == 86) return L"Snow showers";
    if (c >= 95) return L"Thunderstorm";
    return L"";
}

namespace {
std::string HttpGet(const std::wstring& host, const std::wstring& path) {
    std::string body;
    HINTERNET s = WinHttpOpen(L"GlassIsland/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return body;
    WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    HINTERNET c = WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         WINHTTP_FLAG_SECURE)
                    : nullptr;
    DWORD status = 0, sz = sizeof(status);
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr) &&
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr) &&
        status == 200) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(r, &avail) && avail && body.size() < 1024 * 1024) {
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

// "key":[1,2,3] inside the object that follows "section":{
std::vector<std::string> Array(const std::string& j, const char* section, const char* key) {
    std::vector<std::string> out;
    size_t p = j.find(std::string("\"") + section + "\":{");
    if (p == std::string::npos) return out;
    const size_t end = j.find('}', p);
    p = j.find(std::string("\"") + key + "\":[", p);
    if (p == std::string::npos || p > end) return out;
    p = j.find('[', p) + 1;
    const size_t close = j.find(']', p);
    std::string item;
    for (size_t i = p; i < close; ++i) {
        if (j[i] == ',') {
            out.push_back(item);
            item.clear();
        } else if (j[i] != '"') {
            item += j[i];
        }
    }
    if (!item.empty()) out.push_back(item);
    return out;
}
double Value(const std::string& j, const char* section, const char* key, double def) {
    size_t p = j.find(std::string("\"") + section + "\":{");
    if (p == std::string::npos) return def;
    const size_t end = j.find('}', p);
    p = j.find(std::string("\"") + key + "\":", p);
    if (p == std::string::npos || p > end) return def;
    return atof(j.c_str() + p + strlen(key) + 3);
}

bool Locate(double& lat, double& lon) {
    try {
        if (wdg::Geolocator::RequestAccessAsync().get() != wdg::GeolocationAccessStatus::Allowed) return false;
        wdg::Geolocator g;
        g.DesiredAccuracy(wdg::PositionAccuracy::Default);
        const auto pos = g.GetGeopositionAsync(std::chrono::minutes(30), std::chrono::seconds(10)).get();
        const auto p = pos.Coordinate().Point().Position();
        lat = p.Latitude;
        lon = p.Longitude;
        return true;
    } catch (const winrt::hresult_error& e) {
        Log(L"Weather: location unavailable (0x%08X)", static_cast<unsigned>(e.code()));
        return false;
    }
}

WeatherInfo* Fetch(double lat, double lon, bool f) {
    wchar_t path[512];
    // rounded to 2 decimals (~1 km): the service never gets the exact position
    swprintf_s(path,
               L"/v1/forecast?latitude=%.2f&longitude=%.2f&current=temperature_2m,weather_code,is_day"
               L"&hourly=temperature_2m,weather_code,is_day&daily=weather_code,temperature_2m_max,temperature_2m_min"
               L"&timezone=auto&forecast_days=5&forecast_hours=8%s",
               std::round(lat * 100) / 100, std::round(lon * 100) / 100, f ? L"&temperature_unit=fahrenheit" : L"");
    const std::string j = HttpGet(L"api.open-meteo.com", path);
    if (j.empty() || j.find("\"current\"") == std::string::npos) return nullptr;
    auto* w = new WeatherInfo();
    w->fahrenheit = f;
    w->temp = static_cast<int>(std::lround(Value(j, "current", "temperature_2m", 0)));
    w->code = static_cast<int>(Value(j, "current", "weather_code", 0));
    w->day = Value(j, "current", "is_day", 1) != 0;
    w->icon = WeatherIcon(w->code, w->day);
    w->text = WeatherText(w->code);
    const auto ht = Array(j, "hourly", "time"), hv = Array(j, "hourly", "temperature_2m"), hc = Array(j, "hourly", "weather_code"),
               hd = Array(j, "hourly", "is_day");
    for (size_t i = 1; i < ht.size() && i < hv.size() && i < hc.size() && w->hours.size() < 6; ++i) {
        WeatherInfo::Hour h;
        const int hour = ht[i].size() >= 13 ? atoi(ht[i].c_str() + 11) : 0;
        SYSTEMTIME st{2000, 1, 0, 1, static_cast<WORD>(hour), 0, 0, 0};
        wchar_t t[16]{};
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOMINUTESORSECONDS, &st, nullptr, t, 16);
        h.label = t;
        h.temp = static_cast<int>(std::lround(atof(hv[i].c_str())));
        h.icon = WeatherIcon(atoi(hc[i].c_str()), i < hd.size() ? atoi(hd[i].c_str()) != 0 : true);
        w->hours.push_back(h);
    }
    const auto dt = Array(j, "daily", "time"), dc = Array(j, "daily", "weather_code"), dmax = Array(j, "daily", "temperature_2m_max"),
               dmin = Array(j, "daily", "temperature_2m_min");
    for (size_t i = 0; i < dt.size() && i < dc.size() && i < dmax.size() && i < dmin.size() && i < 5; ++i) {
        WeatherInfo::Day d;
        SYSTEMTIME st{};
        if (sscanf_s(dt[i].c_str(), "%hu-%hu-%hu", &st.wYear, &st.wMonth, &st.wDay) == 3) {
            FILETIME ft;
            SystemTimeToFileTime(&st, &ft);
            FileTimeToSystemTime(&ft, &st);  // fills the weekday
            wchar_t t[16]{};
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd", t, 16, nullptr);
            d.label = i == 0 ? L"Today" : t;
        }
        d.icon = WeatherIcon(atoi(dc[i].c_str()), true);
        d.hi = static_cast<int>(std::lround(atof(dmax[i].c_str())));
        d.lo = static_cast<int>(std::lround(atof(dmin[i].c_str())));
        w->days.push_back(d);
    }
    return w;
}
}  // namespace

namespace {
// Windows' "Country or region" (not the display language: plenty of people outside the US use en-US)
bool HomeUsesFahrenheit() {
    wchar_t geo[16]{};
    if (!GetUserDefaultGeoName(geo, 16)) return false;
    for (const wchar_t* c : {L"US", L"LR", L"MM", L"BS", L"BZ", L"KY", L"PW", L"FM", L"MH"})
        if (!wcscmp(geo, c)) return true;
    return false;
}
}  // namespace

void WeatherWatch::Start(HWND target, int units) {
    if (m_thread.joinable()) return;
    m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE stop = nullptr, kick = nullptr, me = GetCurrentProcess();
    DuplicateHandle(me, m_stop, me, &stop, 0, FALSE, DUPLICATE_SAME_ACCESS);
    DuplicateHandle(me, m_kick, me, &kick, 0, FALSE, DUPLICATE_SAME_ACCESS);
    m_thread = std::thread(&WeatherWatch::Run, target, stop, kick, units == 2 || (units == 0 && HomeUsesFahrenheit()));
}

void WeatherWatch::Stop() {
    if (!m_thread.joinable()) return;
    SetEvent(m_stop);
    // a location or web request can take seconds: never hold up quitting for it
    if (WaitForSingleObject(m_thread.native_handle(), 1500) == WAIT_OBJECT_0) m_thread.join();
    else m_thread.detach();
    CloseHandle(m_stop);
    CloseHandle(m_kick);
    m_stop = m_kick = nullptr;
}

void WeatherWatch::Refresh() {
    if (m_kick) SetEvent(m_kick);
}

void WeatherWatch::Run(HWND target, HANDLE stop, HANDLE kick, bool fahrenheit) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    HANDLE hs[2] = {stop, kick};
    DWORD wait = 0;
    while (WaitForMultipleObjects(2, hs, FALSE, wait) != WAIT_OBJECT_0) {
        double lat = 0, lon = 0;
        WeatherInfo* w = Locate(lat, lon) ? Fetch(lat, lon, fahrenheit) : nullptr;
        if (WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) {  // quitting while we fetched
            delete w;
            break;
        }
        const bool ok = w != nullptr;
        if (!PostMessageW(target, WM_APP_WEATHER, 0, reinterpret_cast<LPARAM>(w))) delete w;
        wait = ok ? 30 * 60000 : 5 * 60000;  // every 30 minutes; sooner after a failure
    }
    CloseHandle(stop);
    CloseHandle(kick);
    winrt::uninit_apartment();
}
