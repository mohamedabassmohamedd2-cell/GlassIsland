#include "Live.h"
#include "Log.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <map>
#include <mutex>

namespace wde = winrt::Windows::Devices::Enumeration;
namespace wf = winrt::Windows::Foundation;

namespace {
constexpr wchar_t kConnected[] = L"System.Devices.Aep.IsConnected";
constexpr wchar_t kContainer[] = L"System.Devices.Aep.ContainerId";
constexpr wchar_t kCodMajor[] = L"System.Devices.Aep.Bluetooth.Cod.Major";
constexpr wchar_t kLeCategory[] = L"System.Devices.Aep.Bluetooth.Le.Appearance.Category";
constexpr wchar_t kBattery[] = L"{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2";  // DEVPKEY_Bluetooth_Battery

struct Dev {
    std::wstring name;
    winrt::guid container{};
    bool connected = false, audio = false, hasContainer = false;
    int battery = -1;      // last known, -1 unknown
    int warned = 101;      // last low-battery level warned about
};

template <typename T> bool Prop(const wf::Collections::IMapView<winrt::hstring, wf::IInspectable>& p, const wchar_t* key, T& out) {
    if (!p.HasKey(key)) return false;
    const auto v = p.Lookup(key);
    if (!v) return false;
    if (auto r = v.try_as<wf::IReference<T>>()) {
        out = r.Value();
        return true;
    }
    return false;
}

// Battery lives on the device's PnP nodes (the hands-free / HID child), found by container.
int ReadBattery(const winrt::guid& container) {
    try {
        wchar_t g[64];
        swprintf_s(g, L"{%08lX-%04hX-%04hX-%02X%02X-%02X%02X%02X%02X%02X%02X}", container.Data1, container.Data2, container.Data3,
                   container.Data4[0], container.Data4[1], container.Data4[2], container.Data4[3], container.Data4[4],
                   container.Data4[5], container.Data4[6], container.Data4[7]);
        const std::wstring aqs = std::wstring(L"System.Devices.ContainerId:=\"") + g + L"\"";
        auto list = wde::DeviceInformation::FindAllAsync(aqs, {kBattery}, wde::DeviceInformationKind::Device).get();
        for (const auto& d : list) {
            uint8_t b = 0;
            if (Prop(d.Properties(), kBattery, b) && b <= 100) return b;
        }
    } catch (...) {
    }
    return -1;
}
}  // namespace

void BluetoothWatch::Start(HWND target) {
    if (m_thread.joinable()) return;
    m_target = target;
    m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_thread = std::thread([this] { Run(); });
}

void BluetoothWatch::Stop() {
    if (!m_thread.joinable()) return;
    SetEvent(m_stop);
    m_thread.join();
    CloseHandle(m_stop);
    m_stop = nullptr;
}

void BluetoothWatch::Run() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    {
        std::mutex lock;
        std::map<std::wstring, Dev> devs;
        std::vector<std::wstring> justConnected;
        bool enumerated = false;
        HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        auto apply = [&](const std::wstring& id, const wf::Collections::IMapView<winrt::hstring, wf::IInspectable>& p,
                         const winrt::hstring* name) {
            std::lock_guard<std::mutex> hold(lock);
            Dev& d = devs[id];
            if (name && !name->empty()) d.name = name->c_str();
            bool c = d.connected;
            Prop(p, kConnected, c);
            winrt::guid g{};
            if (Prop(p, kContainer, g)) {
                d.container = g;
                d.hasContainer = true;
            }
            uint32_t major = 0;
            uint16_t le = 0;
            if (Prop(p, kCodMajor, major)) d.audio = major == 4;  // Audio/Video
            if (Prop(p, kLeCategory, le)) d.audio = d.audio || le == 0x25 || le == 0x29;  // headset, audio sink...
            if (c && !d.connected && enumerated) {
                justConnected.push_back(id);
                SetEvent(wake);
            }
            if (!c) d.warned = 101;
            d.connected = c;
        };

        wde::DeviceWatcher watcher{nullptr};
        try {
            // Paired classic and LE devices (association endpoints).
            const winrt::hstring aqs =
                L"(System.Devices.Aep.ProtocolId:=\"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}\" OR "
                L"System.Devices.Aep.ProtocolId:=\"{bb7bb05e-5972-42b5-94fc-76eaa7084d49}\") AND "
                L"System.Devices.Aep.IsPaired:=System.StructuredQueryType.Boolean#True";
            watcher = wde::DeviceInformation::CreateWatcher(aqs, {kConnected, kContainer, kCodMajor, kLeCategory},
                                                            wde::DeviceInformationKind::AssociationEndpoint);
            watcher.Added([&](const wde::DeviceWatcher&, const wde::DeviceInformation& d) {
                const winrt::hstring n = d.Name();
                apply(d.Id().c_str(), d.Properties(), &n);
            });
            watcher.Updated([&](const wde::DeviceWatcher&, const wde::DeviceInformationUpdate& u) {
                apply(u.Id().c_str(), u.Properties(), nullptr);
            });
            watcher.EnumerationCompleted([&](const wde::DeviceWatcher&, const wf::IInspectable&) {
                std::lock_guard<std::mutex> hold(lock);
                enumerated = true;
            });
            watcher.Start();
        } catch (const winrt::hresult_error& e) {
            Log(L"Bluetooth watch unavailable: 0x%08X", static_cast<unsigned>(e.code()));
        }

        ULONGLONG lastPoll = GetTickCount64();
        HANDLE hs[2] = {m_stop, wake};
        while (watcher) {
            const DWORD w = WaitForMultipleObjects(2, hs, FALSE, 60000);
            if (w == WAIT_OBJECT_0) break;
            std::vector<std::wstring> now;
            std::vector<std::pair<std::wstring, Dev>> connected;
            {
                std::lock_guard<std::mutex> hold(lock);
                now.swap(justConnected);
                if (GetTickCount64() - lastPoll > 5 * 60000)  // battery: every 5 minutes
                    for (auto& [id, d] : devs)
                        if (d.connected && d.hasContainer) connected.push_back({id, d});
            }
            for (const std::wstring& id : now) {
                Dev d;
                {
                    std::lock_guard<std::mutex> hold(lock);
                    d = devs[id];
                }
                Sleep(1500);  // the battery level arrives a moment after the connection
                const int b = d.hasContainer ? ReadBattery(d.container) : -1;
                IslandActivity a;
                a.id = L"bt:" + id;
                a.trusted = true;
                a.kind = IslandActivity::Live;
                a.title = d.name.empty() ? L"Bluetooth device" : d.name;
                a.sub = b >= 0 ? L"Connected  \u00b7  " + std::to_wstring(b) + L"% battery" : L"Connected";
                a.accent = d.audio ? 0x0A84FF : 0x5E5CE6;
                a.hasAccent = true;
                a.durationMs = 4500;
                PostLive(m_target, LiveEvent::Announce, std::move(a));
                std::lock_guard<std::mutex> hold(lock);
                devs[id].battery = b;
            }
            if (!connected.empty()) {
                lastPoll = GetTickCount64();
                for (auto& [id, d] : connected) {
                    const int b = ReadBattery(d.container);
                    if (b < 0) continue;
                    int level = b <= 10 ? 10 : b <= 20 ? 20 : 101;
                    std::lock_guard<std::mutex> hold(lock);
                    Dev& cur = devs[id];
                    cur.battery = b;
                    if (level <= 20 && level < cur.warned) {
                        cur.warned = level;
                        IslandActivity a;
                        a.id = L"btlow:" + id;
                        a.trusted = true;
                        a.title = cur.name + L" battery low";
                        a.sub = std::to_wstring(b) + L"% left";
                        a.accent = 0xFF453A;
                        a.hasAccent = true;
                        a.durationMs = 6000;
                        PostLive(m_target, LiveEvent::Announce, std::move(a));
                    }
                }
            }
        }
        if (watcher) {
            try {
                watcher.Stop();
            } catch (...) {
            }
            // callbacks may still be running on pool threads: wait for the watcher to stop
            for (int i = 0; i < 50 && watcher.Status() != wde::DeviceWatcherStatus::Stopped &&
                            watcher.Status() != wde::DeviceWatcherStatus::Aborted; ++i)
                Sleep(20);
        }
        CloseHandle(wake);
    }
    winrt::uninit_apartment();
}
