#include "Extras.h"
#include "L10n.h"
#include "LiveJson.h"
#include "Log.h"
#include <winhttp.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Devices.Geolocation.h>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <utility>

namespace wf = winrt::Windows::Foundation;
namespace wdg = winrt::Windows::Devices::Geolocation;

struct WeatherWatch::State {
    HANDLE stop = nullptr;
    HANDLE kick = nullptr;
    std::mutex lock;
    bool cancelled = false;
    HINTERNET req = nullptr;
    wf::IAsyncInfo async{nullptr};

    State() {
        stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    ~State() {
        if (stop) CloseHandle(stop);
        if (kick) CloseHandle(kick);
    }
    void Cancel() {
        if (stop) SetEvent(stop);
        HINTERNET r = nullptr;
        wf::IAsyncInfo a{nullptr};
        {
            std::lock_guard g(lock);
            cancelled = true;
            r = std::exchange(req, nullptr);
            a = std::exchange(async, nullptr);
        }
        if (r) WinHttpCloseHandle(r);
        if (a) {
            try { a.Cancel(); } catch (...) {}
        }
    }
};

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
    if (c == 0) return L10n::Tr(L"Clear");
    if (c <= 2) return L10n::Tr(L"Partly cloudy");
    if (c == 3) return L10n::Tr(L"Cloudy");
    if (c == 45 || c == 48) return L10n::Tr(L"Fog");
    if (c >= 51 && c <= 57) return L10n::Tr(L"Drizzle");
    if (c >= 61 && c <= 67) return L10n::Tr(L"Rain");
    if (c >= 71 && c <= 77) return L10n::Tr(L"Snow");
    if (c >= 80 && c <= 82) return L10n::Tr(L"Showers");
    if (c == 85 || c == 86) return L10n::Tr(L"Snow showers");
    if (c >= 95) return L10n::Tr(L"Thunderstorm");
    return L"";
}

namespace {
std::string HttpGet(WeatherWatch::State& st, const std::wstring& host, const std::wstring& path) {
    std::string body;
    HINTERNET s = WinHttpOpen(L"GlassIsland/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return body;
    WinHttpSetTimeouts(s, 5000, 5000, 8000, 8000);
    HINTERNET c = WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         WINHTTP_FLAG_SECURE)
                    : nullptr;
    if (r) {
        std::lock_guard g(st.lock);
        if (st.cancelled) {
            WinHttpCloseHandle(r);
            r = nullptr;
        } else {
            st.req = r;
        }
    }
    DWORD status = 0, sz = sizeof(status);
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr) &&
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr) &&
        status == 200) {
        DWORD avail = 0;
        while (WaitForSingleObject(st.stop, 0) != WAIT_OBJECT_0 &&
               WinHttpQueryDataAvailable(r, &avail) && avail && body.size() < 1024 * 1024) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(r, chunk.data(), avail, &got) || !got) break;
            body.append(chunk.data(), got);
        }
    }
    HINTERNET toClose = nullptr;
    {
        std::lock_guard g(st.lock);
        toClose = std::exchange(st.req, nullptr);
    }
    if (toClose) WinHttpCloseHandle(toClose);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return body;
}

template <typename AsyncOp>
bool AwaitCancellable(WeatherWatch::State& st, const AsyncOp& op) {
    HANDLE raw = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!raw) return false;
    std::shared_ptr<void> done(raw, [](HANDLE h) { CloseHandle(h); });
    {
        std::lock_guard g(st.lock);
        if (st.cancelled) {
            try { op.Cancel(); } catch (...) {}
            return false;
        }
        st.async = op;
    }
    op.Completed([done](auto const&, wf::AsyncStatus) { SetEvent(done.get()); });
    HANDLE hs[2] = {st.stop, done.get()};
    const DWORD w = WaitForMultipleObjects(2, hs, FALSE, 15000);
    {
        std::lock_guard g(st.lock);
        st.async = nullptr;
    }
    if (w != WAIT_OBJECT_0 + 1) {
        try { op.Cancel(); } catch (...) {}
        return false;
    }
    return op.Status() == wf::AsyncStatus::Completed;
}

bool Locate(WeatherWatch::State& st, double& lat, double& lon) {
    try {
        auto accessOp = wdg::Geolocator::RequestAccessAsync();
        if (!AwaitCancellable(st, accessOp) || accessOp.GetResults() != wdg::GeolocationAccessStatus::Allowed) return false;
        wdg::Geolocator g;
        g.DesiredAccuracy(wdg::PositionAccuracy::Default);
        auto posOp = g.GetGeopositionAsync(std::chrono::minutes(30), std::chrono::seconds(10));
        if (!AwaitCancellable(st, posOp)) return false;
        const auto pos = posOp.GetResults();
        const auto p = pos.Coordinate().Point().Position();
        lat = p.Latitude;
        lon = p.Longitude;
        return true;
    } catch (const winrt::hresult_error& e) {
        if (WaitForSingleObject(st.stop, 0) != WAIT_OBJECT_0)
            Log(L"Weather: location unavailable (0x%08X)", static_cast<unsigned>(e.code()));
        return false;
    }
}

WeatherInfo* Fetch(WeatherWatch::State& state, double lat, double lon, bool f) {
    wchar_t path[512];
    // rounded to 2 decimals (~1 km): the service never gets the exact position
    swprintf_s(path,
               L"/v1/forecast?latitude=%.2f&longitude=%.2f&current=temperature_2m,weather_code,is_day"
               L"&hourly=temperature_2m,weather_code,is_day&daily=weather_code,temperature_2m_max,temperature_2m_min"
               L"&timezone=auto&forecast_days=5&forecast_hours=8%s",
               std::round(lat * 100) / 100, std::round(lon * 100) / 100, f ? L"&temperature_unit=fahrenheit" : L"");
    const std::string j = HttpGet(state, L"api.open-meteo.com", path);
    LiveJson::Object root;
    if (j.empty() || !LiveJson::ParseObject(j, root) || !root.objects.count("current")) return nullptr;
    const LiveJson::Object& cur = root.objects["current"];
    auto num = [](const LiveJson::Object& o, const char* k, double def) {
        auto it = o.numbers.find(k);
        return it == o.numbers.end() ? def : it->second;
    };
    auto* w = new WeatherInfo();
    w->fahrenheit = f;
    w->temp = static_cast<int>(std::lround(num(cur, "temperature_2m", 0.0)));
    w->code = static_cast<int>(std::lround(num(cur, "weather_code", 0.0)));
    w->day = std::lround(num(cur, "is_day", 1.0)) != 0;
    w->icon = WeatherIcon(w->code, w->day);
    w->text = WeatherText(w->code);

    if (auto itH = root.objects.find("hourly"); itH != root.objects.end()) {
        const auto& hourly = itH->second;
        const auto& ht = hourly.stringArrays.count("time") ? hourly.stringArrays.at("time") : std::vector<std::string>{};
        const auto& hv = hourly.numberArrays.count("temperature_2m") ? hourly.numberArrays.at("temperature_2m") : std::vector<double>{};
        const auto& hc = hourly.numberArrays.count("weather_code") ? hourly.numberArrays.at("weather_code") : std::vector<double>{};
        const auto& hd = hourly.numberArrays.count("is_day") ? hourly.numberArrays.at("is_day") : std::vector<double>{};
        for (size_t i = 1; i < ht.size() && i < hv.size() && i < hc.size() && w->hours.size() < 6; ++i) {
            WeatherInfo::Hour h;
            const int hour = ht[i].size() >= 13 ? std::clamp(atoi(ht[i].c_str() + 11), 0, 23) : 0;
            SYSTEMTIME st{2000, 1, 0, 1, static_cast<WORD>(hour), 0, 0, 0};
            wchar_t t[16]{};
            GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOMINUTESORSECONDS, &st, nullptr, t, 16);
            h.label = t;
            h.temp = static_cast<int>(std::lround(hv[i]));
            h.icon = WeatherIcon(static_cast<int>(std::lround(hc[i])), i < hd.size() ? std::lround(hd[i]) != 0 : true);
            w->hours.push_back(std::move(h));
        }
    }
    if (auto itD = root.objects.find("daily"); itD != root.objects.end()) {
        const auto& daily = itD->second;
        const auto& dt = daily.stringArrays.count("time") ? daily.stringArrays.at("time") : std::vector<std::string>{};
        const auto& dc = daily.numberArrays.count("weather_code") ? daily.numberArrays.at("weather_code") : std::vector<double>{};
        const auto& dmax = daily.numberArrays.count("temperature_2m_max") ? daily.numberArrays.at("temperature_2m_max") : std::vector<double>{};
        const auto& dmin = daily.numberArrays.count("temperature_2m_min") ? daily.numberArrays.at("temperature_2m_min") : std::vector<double>{};
        for (size_t i = 0; i < dt.size() && i < dc.size() && i < dmax.size() && i < dmin.size() && i < 5; ++i) {
            WeatherInfo::Day d;
            SYSTEMTIME st{};
            if (sscanf_s(dt[i].c_str(), "%hu-%hu-%hu", &st.wYear, &st.wMonth, &st.wDay) == 3) {
                FILETIME ft;
                SystemTimeToFileTime(&st, &ft);
                FileTimeToSystemTime(&ft, &st);  // fills the weekday
                wchar_t t[16]{};
                GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd", t, 16, nullptr);
                d.label = i == 0 ? L10n::Tr(L"Today") : t;
            }
            d.icon = WeatherIcon(static_cast<int>(std::lround(dc[i])), true);
            d.hi = static_cast<int>(std::lround(dmax[i]));
            d.lo = static_cast<int>(std::lround(dmin[i]));
            w->days.push_back(std::move(d));
        }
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
    m_state = std::make_shared<State>();
    m_thread = std::thread(&WeatherWatch::Run, target, m_state, units == 2 || (units == 0 && HomeUsesFahrenheit()));
}

void WeatherWatch::Stop() {
    if (!m_thread.joinable()) return;
    if (m_state) m_state->Cancel();
    m_thread.join();
    m_state.reset();
}

void WeatherWatch::Refresh() {
    if (m_state && m_state->kick) SetEvent(m_state->kick);
}

void WeatherWatch::Run(HWND target, std::shared_ptr<State> state, bool fahrenheit) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    HANDLE hs[2] = {state->stop, state->kick};
    DWORD wait = 0;
    while (WaitForMultipleObjects(2, hs, FALSE, wait) != WAIT_OBJECT_0) {
        double lat = 0, lon = 0;
        WeatherInfo* w = Locate(*state, lat, lon) ? Fetch(*state, lat, lon, fahrenheit) : nullptr;
        if (WaitForSingleObject(state->stop, 0) == WAIT_OBJECT_0) {  // quitting while we fetched
            delete w;
            break;
        }
        const bool ok = w != nullptr;
        if (!PostMessageW(target, WM_APP_WEATHER, 0, reinterpret_cast<LPARAM>(w))) delete w;
        wait = ok ? 30 * 60000 : 5 * 60000;  // every 30 minutes; sooner after a failure
    }
    winrt::uninit_apartment();
}
