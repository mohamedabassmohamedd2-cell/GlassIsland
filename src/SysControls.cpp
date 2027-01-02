#include "SysControls.h"
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <ctime>
#include <propidl.h>
#include <propsys.h>
#include <utility>
#include <powrprof.h>
#include <wlanapi.h>
#include <algorithm>
#include <map>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>
#include "Log.h"

using Microsoft::WRL::ComPtr;
namespace radios = winrt::Windows::Devices::Radios;
namespace enumr = winrt::Windows::Devices::Enumeration;
namespace netops = winrt::Windows::Networking::NetworkOperators;
using winrt::Windows::Networking::Connectivity::NetworkInformation;

namespace {
// Video brightness inside the power scheme (what Windows' own slider writes).
constexpr GUID kVideoSubgroup = {0x7516b95f, 0xf776, 0x4464, {0x8c, 0x53, 0x06, 0x16, 0x7f, 0x40, 0xcc, 0x99}};
constexpr GUID kVideoBrightness = {0xaded5e82, 0xb909, 0x4619, {0x99, 0x49, 0xf5, 0xd7, 0x1d, 0xac, 0x0b, 0xcb}};

// Undocumented but stable since Vista: the interface the Sound control panel uses to
// change the default device.
struct DECLSPEC_UUID("f8679f50-850a-41cf-9c72-430f290290c8") IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
constexpr CLSID kPolicyConfigClient = {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};

const PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr wchar_t kPersonalize[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

// Undocumented Radio Management API (RMapi.dll): the switch behind Windows' own airplane
// mode tile. System radio state "enabled" means airplane mode is off.
struct DECLSPEC_UUID("db3afbfb-08e6-46c6-aa70-bf9a34c30ab7") IRadioManager : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsRMSupported(DWORD*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUIRadioInstances(IUnknown**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSystemRadioState(int* enabled, int* policy, int* reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSystemRadioState(int enabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE Refresh() = 0;
    virtual HRESULT STDMETHODCALLTYPE OnHardwareSliderChange(int, int) = 0;
};
constexpr CLSID kRadioManagementApi = {0x581333f6, 0x28db, 0x41be, {0xbc, 0x7a, 0xff, 0x20, 0x1f, 0x12, 0xf3, 0xf6}};

std::wstring SsidText(const DOT11_SSID& s) {
    if (!s.uSSIDLength) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(s.ucSSID), static_cast<int>(s.uSSIDLength),
                                      nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(s.ucSSID), static_cast<int>(s.uSSIDLength), w.data(), n);
    return w;
}

std::wstring XmlEscape(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        switch (c) {
        case L'&': o += L"&amp;"; break;
        case L'<': o += L"&lt;"; break;
        case L'>': o += L"&gt;"; break;
        case L'"': o += L"&quot;"; break;
        case L'\'': o += L"&apos;"; break;
        default: o += c;
        }
    }
    return o;
}

void WINAPI WlanCallback(PWLAN_NOTIFICATION_DATA data, PVOID ctx) {
    if (!data || data->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM) return;
    switch (data->NotificationCode) {
    case wlan_notification_acm_scan_complete:
    case wlan_notification_acm_scan_fail:
    case wlan_notification_acm_connection_complete:
    case wlan_notification_acm_connection_attempt_fail:
    case wlan_notification_acm_disconnected:
    case wlan_notification_acm_interface_arrival:
    case wlan_notification_acm_interface_removal:
        static_cast<SysControls*>(ctx)->OnWlanNotify();
        break;
    default:
        break;
    }
}

int ToState(radios::RadioState s) {
    switch (s) {
    case radios::RadioState::On: return SysControls::kOn;
    case radios::RadioState::Off: return SysControls::kOff;
    case radios::RadioState::Disabled: return SysControls::kDisabled;
    default: return SysControls::kNone;
    }
}

void ApplyBrightness(int percent) {
    GUID* scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS) return;
    SYSTEM_POWER_STATUS sps{};
    GetSystemPowerStatus(&sps);
    const DWORD v = static_cast<DWORD>(percent);
    if (sps.ACLineStatus == 0)  // like Windows: the value for the current power source
        PowerWriteDCValueIndex(nullptr, scheme, &kVideoSubgroup, &kVideoBrightness, v);
    else
        PowerWriteACValueIndex(nullptr, scheme, &kVideoSubgroup, &kVideoBrightness, v);
    PowerSetActiveScheme(nullptr, scheme);  // re-applies it now
    LocalFree(scheme);
}
}  // namespace

SysControls::~SysControls() { Stop(); }

void SysControls::Start(HWND notify, UINT msg) {
    if (m_thread.joinable()) return;
    m_notify = notify;
    m_msg = msg;
    m_quit = false;
    m_thread = std::thread([this] { ThreadMain(); });
}

void SysControls::Stop() {
    if (!m_thread.joinable()) return;
    {
        std::lock_guard g(m_lock);
        m_quit = true;
    }
    m_cv.notify_all();
    m_thread.join();
}

void SysControls::Wake() { m_cv.notify_one(); }

void SysControls::SetWifi(bool on) {
    {
        std::lock_guard g(m_lock);
        m_wantWifi = on;
    }
    m_wifi = on ? kOn : kOff;  // optimistic: the UI flips at once, the event confirms
    Wake();
}

void SysControls::SetBluetooth(bool on) {
    {
        std::lock_guard g(m_lock);
        m_wantBt = on;
    }
    m_bt = on ? kOn : kOff;
    Wake();
}

void SysControls::SetBrightness(int percent) {
    {
        std::lock_guard g(m_lock);
        m_wantBright = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    }
    Wake();
}

void SysControls::SetDarkMode(bool dark) {
    {
        std::lock_guard g(m_lock);
        m_wantDark = dark;
    }
    Wake();
}

void SysControls::ScanWifi() {
    {
        std::lock_guard g(m_lock);
        m_wantScan = true;
    }
    Wake();
}

void SysControls::ConnectWifi(const std::wstring& ssid) {
    {
        std::lock_guard g(m_lock);
        m_wantConnect = ssid;
    }
    Wake();
}

void SysControls::DisconnectWifi() {
    {
        std::lock_guard g(m_lock);
        m_wantDisconnect = true;
    }
    Wake();
}

void SysControls::OnWlanNotify() {
    {
        std::lock_guard g(m_lock);
        m_wantWlanList = true;
    }
    Wake();
}

std::vector<WifiNetwork> SysControls::WifiNetworks() {
    std::lock_guard g(m_lock);
    return m_nets;
}

std::wstring SysControls::WifiSsid() {
    std::lock_guard g(m_lock);
    return m_ssid;
}

void SysControls::RefreshBluetooth() {
    {
        std::lock_guard g(m_lock);
        m_wantBtList = true;
    }
    Wake();
}

std::vector<BtDevice> SysControls::BtDevices() {
    std::lock_guard g(m_lock);
    return m_bts;
}

void SysControls::RefreshStatus() {
    {
        std::lock_guard g(m_lock);
        m_wantStatus = true;
        m_wantWlanList = true;
    }
    Wake();
}

void SysControls::SetHotspot(bool on) {
    {
        std::lock_guard g(m_lock);
        m_wantHotspot = on;
    }
    m_hotspotBusy = true;
    Wake();
}

void SysControls::SetAirplane(bool on) {
    {
        std::lock_guard g(m_lock);
        m_wantAirplane = on;
    }
    m_airplane = on ? kOn : kOff;  // optimistic
    Wake();
}

bool SysControls::DarkMode() {
    DWORD v = 1, cb = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kPersonalize, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &cb);
    return v == 0;
}

void SysControls::ThreadMain() {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    radios::Radio wifi{nullptr}, bt{nullptr};
    winrt::event_token wifiTok{}, btTok{};
    auto watch = [this](radios::Radio& r, std::atomic<int>& state, winrt::event_token& tok, bool isWifi) {
        if (!r) return;
        state = ToState(r.State());
        tok = r.StateChanged([this, &state, isWifi](const radios::Radio& sender, const winrt::Windows::Foundation::IInspectable&) {
            state = ToState(sender.State());
            if (isWifi) OnWlanNotify();  // radio on/off changes the network list
            PostMessageW(m_notify, m_msg, 0, 0);
        });
    };
    // Asked again while a radio is missing or unreadable: right after sign-in Windows may not
    // have them yet, and the first answer must not stick ("Wi-Fi: Not available").
    auto findRadios = [&] {
        if (wifi && bt && m_wifi != kNone && m_bt != kNone) return;
        if (wifi) wifi.StateChanged(wifiTok);
        if (bt) bt.StateChanged(btTok);
        wifi = nullptr;
        bt = nullptr;
        try {
            if (radios::Radio::RequestAccessAsync().get() == radios::RadioAccessStatus::Allowed) {
                for (const radios::Radio& r : radios::Radio::GetRadiosAsync().get()) {
                    if (r.Kind() == radios::RadioKind::WiFi && !wifi) wifi = r;
                    if (r.Kind() == radios::RadioKind::Bluetooth && !bt) bt = r;
                }
            } else {
                Log(L"Control center: radio access denied");
            }
            watch(wifi, m_wifi, wifiTok, true);
            watch(bt, m_bt, btTok, false);
        } catch (const winrt::hresult_error& e) {
            Log(L"Control center: radios unavailable (0x%08X)", static_cast<unsigned>(e.code()));
        }
    };
    findRadios();

    // WLAN: client handle, first interface, notifications for scans and connections
    HANDLE wlan = nullptr;
    DWORD ver = 0;
    GUID iface{};
    bool haveIface = false;
    auto findIface = [&] {
        haveIface = false;
        PWLAN_INTERFACE_INFO_LIST list = nullptr;
        if (wlan && WlanEnumInterfaces(wlan, nullptr, &list) == ERROR_SUCCESS) {
            if (list->dwNumberOfItems) {
                iface = list->InterfaceInfo[0].InterfaceGuid;
                haveIface = true;
            }
            WlanFreeMemory(list);
        }
        m_wifiAccess = haveIface ? kWifiOk : kWifiNoAdapter;
    };
    if (WlanOpenHandle(2, nullptr, &ver, &wlan) == ERROR_SUCCESS) {
        WlanRegisterNotification(wlan, WLAN_NOTIFICATION_SOURCE_ACM, TRUE, &WlanCallback, this, nullptr, nullptr);
        findIface();
    } else {
        wlan = nullptr;
        m_wifiAccess = kWifiNoAdapter;
    }

    auto listNetworks = [&] {
        std::vector<WifiNetwork> nets;
        std::wstring ssid;
        if (!haveIface) findIface();
        if (haveIface && m_wifi != kOff) {
            PWLAN_AVAILABLE_NETWORK_LIST list = nullptr;
            const DWORD rc = WlanGetAvailableNetworkList(wlan, &iface, 0, nullptr, &list);
            if (rc == ERROR_SUCCESS) {
                m_wifiAccess = kWifiOk;
                std::map<std::wstring, WifiNetwork> bySsid;  // one row per name: best signal, saved profile wins
                for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
                    const WLAN_AVAILABLE_NETWORK& n = list->Network[i];
                    if (n.dot11BssType != dot11_BSS_type_infrastructure) continue;
                    const std::wstring name = SsidText(n.dot11Ssid);
                    if (name.empty()) continue;  // hidden
                    WifiNetwork& w = bySsid[name];
                    w.ssid = name;
                    w.signal = std::max(w.signal, static_cast<int>(n.wlanSignalQuality));
                    w.secure = w.secure || n.bSecurityEnabled;
                    if ((n.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) && w.profile.empty()) w.profile = n.strProfileName;
                    if (n.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) {
                        w.connected = true;
                        w.profile = n.strProfileName;
                        ssid = name;
                    }
                }
                WlanFreeMemory(list);
                for (auto& [k, v] : bySsid) nets.push_back(std::move(v));
                std::sort(nets.begin(), nets.end(), [](const WifiNetwork& a, const WifiNetwork& b) {
                    if (a.connected != b.connected) return a.connected;
                    if (a.profile.empty() != b.profile.empty()) return !a.profile.empty();
                    return a.signal > b.signal;
                });
            } else if (rc == ERROR_ACCESS_DENIED) {
                m_wifiAccess = kWifiDenied;  // Windows 11 24H2+: Wi-Fi names need location access
            } else {
                Log(L"Control center: Wi-Fi list failed (%lu)", rc);
                haveIface = false;
            }
        }
        std::lock_guard g(m_lock);
        m_nets = std::move(nets);
        m_ssid = std::move(ssid);
    };

    auto connect = [&](const std::wstring& ssid) {
        if (!haveIface) return;
        WifiNetwork target;
        {
            std::lock_guard g(m_lock);
            for (const WifiNetwork& n : m_nets)
                if (n.ssid == ssid) target = n;
        }
        if (target.ssid.empty()) return;
        WLAN_CONNECTION_PARAMETERS p{};
        p.dot11BssType = dot11_BSS_type_infrastructure;
        std::wstring xml;
        if (!target.profile.empty()) {
            p.wlanConnectionMode = wlan_connection_mode_profile;
            p.strProfile = target.profile.c_str();
        } else if (!target.secure) {  // open network: a temporary profile, nothing saved
            const std::wstring e = XmlEscape(ssid);
            xml = L"<?xml version=\"1.0\"?><WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\"><name>" + e +
                  L"</name><SSIDConfig><SSID><name>" + e +
                  L"</name></SSID></SSIDConfig><connectionType>ESS</connectionType><connectionMode>manual</connectionMode>"
                  L"<MSM><security><authEncryption><authentication>open</authentication><encryption>none</encryption>"
                  L"<useOneX>false</useOneX></authEncryption></security></MSM></WLANProfile>";
            p.wlanConnectionMode = wlan_connection_mode_temporary_profile;
            p.strProfile = xml.c_str();
        } else {
            return;
        }
        const DWORD rc = WlanConnect(wlan, &iface, &p, nullptr);
        if (rc != ERROR_SUCCESS) Log(L"Control center: Wi-Fi connect failed (%lu)", rc);
    };

    auto listBluetooth = [&] {
        std::vector<BtDevice> out;
        try {
            const winrt::hstring kConnected = L"System.Devices.Aep.IsConnected";
            auto props = winrt::single_threaded_vector<winrt::hstring>({kConnected});
            for (const winrt::hstring& sel : {winrt::Windows::Devices::Bluetooth::BluetoothDevice::GetDeviceSelectorFromPairingState(true),
                                              winrt::Windows::Devices::Bluetooth::BluetoothLEDevice::GetDeviceSelectorFromPairingState(true)}) {
                for (const enumr::DeviceInformation& d :
                     enumr::DeviceInformation::FindAllAsync(sel, props, enumr::DeviceInformationKind::AssociationEndpoint).get()) {
                    BtDevice b;
                    b.name = d.Name().c_str();
                    if (b.name.empty()) continue;
                    if (auto v = d.Properties().TryLookup(kConnected)) b.connected = winrt::unbox_value_or<bool>(v, false);
                    const std::wstring low = [&] {
                        std::wstring l = b.name;
                        for (wchar_t& c : l) c = static_cast<wchar_t>(towlower(c));
                        return l;
                    }();
                    for (const wchar_t* k : {L"bud", L"head", L"ear", L"airpod", L"speaker", L"sound", L"audio", L"jbl", L"wh-", L"wf-"})
                        if (low.find(k) != std::wstring::npos) b.audio = true;
                    auto same = std::find_if(out.begin(), out.end(), [&](const BtDevice& o) { return o.name == b.name; });
                    if (same != out.end()) same->connected = same->connected || b.connected;  // classic + LE of one device
                    else out.push_back(std::move(b));
                }
            }
        } catch (const winrt::hresult_error& e) {
            Log(L"Control center: Bluetooth list failed (0x%08X)", static_cast<unsigned>(e.code()));
        }
        std::stable_sort(out.begin(), out.end(), [](const BtDevice& a, const BtDevice& b) { return a.connected && !b.connected; });
        std::lock_guard g(m_lock);
        m_bts = std::move(out);
    };

    ComPtr<IRadioManager> rm;
    if (FAILED(CoCreateInstance(kRadioManagementApi, nullptr, CLSCTX_ALL, __uuidof(IRadioManager),
                                reinterpret_cast<void**>(rm.GetAddressOf()))))
        Log(L"Control center: airplane mode API unavailable");
    auto readAirplane = [&] {
        int enabled = 0, policy = 0, reason = 0;
        if (rm && SUCCEEDED(rm->GetSystemRadioState(&enabled, &policy, &reason))) m_airplane = enabled ? kOff : kOn;
        else m_airplane = kNone;
    };

    netops::NetworkOperatorTetheringManager tether{nullptr};
    auto readHotspot = [&] {
        tether = nullptr;
        try {
            const auto profile = NetworkInformation::GetInternetConnectionProfile();
            if (profile && netops::NetworkOperatorTetheringManager::GetTetheringCapabilityFromConnectionProfile(profile) ==
                               netops::TetheringCapability::Enabled)
                tether = netops::NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile);
        } catch (const winrt::hresult_error&) {
        }
        if (!tether) {
            m_hotspot = kNone;
            m_hotspotClients = 0;
            return;
        }
        const auto st = tether.TetheringOperationalState();
        m_hotspotBusy = st == netops::TetheringOperationalState::InTransition;
        m_hotspot = st == netops::TetheringOperationalState::On ? kOn : kOff;
        m_hotspotClients = static_cast<int>(tether.ClientCount());
    };

    readAirplane();
    readHotspot();
    listNetworks();
    PostMessageW(m_notify, m_msg, 0, 0);

    for (;;) {
        int wantWifi, wantBt, wantBright, wantDark, wantHotspot, wantAirplane;
        bool scan, wlanList, btList, status, disconnect;
        std::wstring connectTo;
        {
            std::unique_lock g(m_lock);
            m_cv.wait(g, [this] {
                return m_quit || m_wantWifi >= 0 || m_wantBt >= 0 || m_wantBright >= 0 || m_wantDark >= 0 ||
                       m_wantHotspot >= 0 || m_wantAirplane >= 0 || m_wantScan || m_wantWlanList || m_wantBtList ||
                       m_wantStatus || m_wantDisconnect || !m_wantConnect.empty();
            });
            if (m_quit) break;
            wantWifi = std::exchange(m_wantWifi, -1);
            wantBt = std::exchange(m_wantBt, -1);
            wantBright = std::exchange(m_wantBright, -1);
            wantDark = std::exchange(m_wantDark, -1);
            wantHotspot = std::exchange(m_wantHotspot, -1);
            wantAirplane = std::exchange(m_wantAirplane, -1);
            scan = std::exchange(m_wantScan, false);
            wlanList = std::exchange(m_wantWlanList, false);
            btList = std::exchange(m_wantBtList, false);
            status = std::exchange(m_wantStatus, false);
            disconnect = std::exchange(m_wantDisconnect, false);
            connectTo = std::exchange(m_wantConnect, std::wstring());
        }
        bool notify = false;
        if (status) {
            findRadios();
            if (wifi) m_wifi = ToState(wifi.State());
            if (bt) m_bt = ToState(bt.State());
            notify = true;
        }
        auto set = [](radios::Radio& r, int on) {
            if (!r || on < 0) return;
            try {
                const auto res = r.SetStateAsync(on ? radios::RadioState::On : radios::RadioState::Off).get();
                if (res != radios::RadioAccessStatus::Allowed) Log(L"Control center: radio change refused");
            } catch (const winrt::hresult_error&) {
            }
        };
        set(wifi, wantWifi);
        set(bt, wantBt);
        if (wifi) m_wifi = ToState(wifi.State());
        if (bt) m_bt = ToState(bt.State());
        if (wantWifi >= 0 || wantBt >= 0) notify = true;
        if (wantBright >= 0) ApplyBrightness(wantBright);
        if (wantDark >= 0) {
            const DWORD light = wantDark ? 0 : 1;
            HKEY key;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, kPersonalize, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) ==
                ERROR_SUCCESS) {
                RegSetValueExW(key, L"AppsUseLightTheme", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&light), sizeof(light));
                RegSetValueExW(key, L"SystemUsesLightTheme", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&light),
                               sizeof(light));
                RegCloseKey(key);
            }
            DWORD_PTR r;  // apps and Explorer repaint on this broadcast
            SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
                                SMTO_ABORTIFHUNG, 1000, &r);
        }
        if (wantAirplane >= 0) {
            if (!rm || FAILED(rm->SetSystemRadioState(wantAirplane ? 0 : 1))) Log(L"Control center: airplane mode change failed");
            readAirplane();
            if (wifi) m_wifi = ToState(wifi.State());
            if (bt) m_bt = ToState(bt.State());
            notify = true;
        }
        if (wantHotspot >= 0) {
            readHotspot();
            if (tether) {
                try {
                    const auto res = (wantHotspot ? tether.StartTetheringAsync() : tether.StopTetheringAsync()).get();
                    if (res.Status() != netops::TetheringOperationStatus::Success)
                        Log(L"Control center: hotspot %s failed (%d)", wantHotspot ? L"start" : L"stop", static_cast<int>(res.Status()));
                } catch (const winrt::hresult_error& e) {
                    Log(L"Control center: hotspot failed (0x%08X)", static_cast<unsigned>(e.code()));
                }
            }
            status = true;
        }
        if (status) {
            readAirplane();
            readHotspot();
            m_hotspotBusy = false;
            notify = true;
        }
        if (disconnect && haveIface) {
            WlanDisconnect(wlan, &iface, nullptr);
            wlanList = true;
        }
        if (!connectTo.empty()) connect(connectTo);
        if (scan) {
            if (!haveIface) findIface();
            if (haveIface) WlanScan(wlan, &iface, nullptr, nullptr, nullptr);  // completion arrives as a notification
            wlanList = true;  // show the cached list right away
        }
        if (wlanList) {
            listNetworks();
            notify = true;
        }
        if (btList) {
            listBluetooth();
            notify = true;
        }
        if (notify) PostMessageW(m_notify, m_msg, 0, 0);
    }
    if (wlan) {
        WlanRegisterNotification(wlan, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, nullptr, nullptr, nullptr, nullptr);
        WlanCloseHandle(wlan, nullptr);
    }
    rm.Reset();
    tether = nullptr;
    if (wifi) wifi.StateChanged(wifiTok);
    if (bt) bt.StateChanged(btTok);
    wifi = nullptr;
    bt = nullptr;
    winrt::uninit_apartment();
}

namespace {
// Power mode overlays (Settings > Power > Power mode). The getters/setters live in powrprof
// but not in its header; looked up once.
constexpr GUID kOverlayEfficiency = {0x961cc777, 0x2547, 0x4f9d, {0x81, 0x74, 0x7d, 0x86, 0x18, 0x1b, 0x8a, 0x7a}};
constexpr GUID kOverlayPerformance = {0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}};
using OverlayGetFn = DWORD(WINAPI*)(GUID*);
using OverlaySetFn = DWORD(WINAPI*)(const GUID*);
OverlayGetFn OverlayGet() {
    static auto fn = reinterpret_cast<OverlayGetFn>(GetProcAddress(GetModuleHandleW(L"powrprof.dll"), "PowerGetEffectiveOverlayScheme"));
    return fn;
}
OverlaySetFn OverlaySet() {
    static auto fn = reinterpret_cast<OverlaySetFn>(GetProcAddress(GetModuleHandleW(L"powrprof.dll"), "PowerSetActiveOverlayScheme"));
    return fn;
}

// Night light lives in a CloudStore blob; Windows' night light service watches the key.
// Layout: header, a LEB128 timestamp at [10..14], then an inner record whose length byte is
// at [18]; "on" is the two bytes 10 00 inserted at [23] (length 0x13 -> 0x15).
constexpr wchar_t kNightKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\"
    L"default$windows.data.bluelightreduction.bluelightreductionstate\\"
    L"windows.data.bluelightreduction.bluelightreductionstate";

bool ReadNight(std::vector<BYTE>& d) {
    DWORD cb = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kNightKey, L"Data", RRF_RT_REG_BINARY, nullptr, nullptr, &cb) != ERROR_SUCCESS || cb < 30)
        return false;
    d.resize(cb);
    if (RegGetValueW(HKEY_CURRENT_USER, kNightKey, L"Data", RRF_RT_REG_BINARY, nullptr, d.data(), &cb) != ERROR_SUCCESS)
        return false;
    d.resize(cb);
    static const BYTE head[4] = {0x43, 0x42, 0x01, 0x00};
    return std::equal(head, head + 4, d.begin()) && d[8] == 0x2a && d[9] == 0x06 && d[15] == 0x2a && d[16] == 0x2b &&
           d[17] == 0x0e && (d[18] == 0x13 || d[18] == 0x15) && (d[14] & 0x80) == 0;
}

ComPtr<IAudioEndpointVolume> MicVolume() {
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDevice> dev;
    ComPtr<IAudioEndpointVolume> vol;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) &&
        SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev)))
        dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(vol.GetAddressOf()));
    return vol;
}
}  // namespace

int SysControls::PowerMode() {
    GUID g{};
    if (!OverlayGet() || !OverlaySet() || OverlayGet()(&g) != ERROR_SUCCESS) return -1;
    return g == kOverlayEfficiency ? 0 : g == kOverlayPerformance ? 2 : 1;
}

bool SysControls::SetPowerMode(int mode) {
    if (!OverlaySet()) return false;
    const GUID g = mode == 0 ? kOverlayEfficiency : mode == 2 ? kOverlayPerformance : GUID{};
    const DWORD rc = OverlaySet()(&g);
    if (rc != ERROR_SUCCESS) Log(L"Control center: power mode change failed (%lu)", rc);
    return rc == ERROR_SUCCESS;
}

bool SysControls::SetAsusMode(int mode) {
    HANDLE driver = CreateFileW(L"\\\\.\\ATKACPI", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (driver == INVALID_HANDLE_VALUE) return false;  // no ASUS system driver
    // ASUS's ACPI method DEVS(device, value) on the thermal-policy device; 0 balanced, 1 turbo, 2 silent
    const DWORD value = mode == 0 ? 2u : mode == 2 ? 1u : 0u;
    DWORD in[4] = {0x53564544 /* DEVS */, 8, 0x00120075, value}, out[4]{}, got = 0;
    const bool ok = DeviceIoControl(driver, 0x0022240C, in, sizeof(in), out, sizeof(out), &got, nullptr) && out[0] == 1;
    CloseHandle(driver);
    Log(L"Control center: ASUS performance mode %lu %s", value, ok ? L"set" : L"refused");
    return ok;
}

int SysControls::NightLight() {
    std::vector<BYTE> d;
    if (!ReadNight(d)) return -1;
    return d[18] == 0x15 ? 1 : 0;
}

bool SysControls::SetNightLight(bool on) {
    std::vector<BYTE> d;
    if (!ReadNight(d)) return false;
    if ((d[18] == 0x15) == on) return true;
    if (on) {
        d.insert(d.begin() + 23, {0x10, 0x00});
        d[18] = 0x15;
    } else {
        if (d.size() < 26 || d[23] != 0x10 || d[24] != 0x00) return false;
        d.erase(d.begin() + 23, d.begin() + 25);
        d[18] = 0x13;
    }
    // the service only applies a record newer than the last one: bump the timestamp
    uint64_t t = 0;
    for (int i = 0; i < 5; ++i) t |= static_cast<uint64_t>(d[10 + i] & 0x7f) << (7 * i);
    t = std::max<uint64_t>(t + 1, static_cast<uint64_t>(std::time(nullptr)));
    for (int i = 0; i < 5; ++i) d[10 + i] = static_cast<BYTE>(((t >> (7 * i)) & 0x7f) | (i < 4 ? 0x80 : 0));
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kNightKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) return false;
    const bool ok = RegSetValueExW(key, L"Data", 0, REG_BINARY, d.data(), static_cast<DWORD>(d.size())) == ERROR_SUCCESS;
    RegCloseKey(key);
    return ok;
}

int SysControls::MicMuted() {
    ComPtr<IAudioEndpointVolume> v = MicVolume();
    BOOL m = FALSE;
    if (!v || FAILED(v->GetMute(&m))) return -1;
    return m ? 1 : 0;
}

bool SysControls::SetMicMuted(bool muted) {
    ComPtr<IAudioEndpointVolume> v = MicVolume();
    return v && SUCCEEDED(v->SetMute(muted, nullptr));
}

std::vector<AudioOutput> SysControls::Outputs(std::wstring& defaultId) {
    std::vector<AudioOutput> out;
    defaultId.clear();
    ComPtr<IMMDeviceEnumerator> en;
    ComPtr<IMMDeviceCollection> list;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
        FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list)))
        return out;
    ComPtr<IMMDevice> def;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &def))) {
        LPWSTR id = nullptr;
        if (SUCCEEDED(def->GetId(&id))) defaultId = id;
        CoTaskMemFree(id);
    }
    UINT n = 0;
    list->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
        ComPtr<IMMDevice> dev;
        ComPtr<IPropertyStore> props;
        LPWSTR id = nullptr;
        if (FAILED(list->Item(i, &dev)) || FAILED(dev->GetId(&id))) continue;
        AudioOutput o;
        o.id = id;
        CoTaskMemFree(id);
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) &&
            SUCCEEDED(props->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR)
            o.name = v.pwszVal;
        PropVariantClear(&v);
        if (o.name.empty()) o.name = L"Speakers";
        out.push_back(std::move(o));
    }
    return out;
}

bool SysControls::SetDefaultOutput(const std::wstring& id) {
    ComPtr<IPolicyConfig> pc;
    if (FAILED(CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig),
                                reinterpret_cast<void**>(pc.GetAddressOf()))))
        return false;
    bool ok = true;
    for (ERole role : {eConsole, eMultimedia, eCommunications}) ok = SUCCEEDED(pc->SetDefaultEndpoint(id.c_str(), role)) && ok;
    return ok;
}
