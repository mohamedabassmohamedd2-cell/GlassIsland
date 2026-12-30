#pragma once
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct AudioOutput {
    std::wstring id, name;
};

struct WifiNetwork {
    std::wstring ssid, profile;  // profile: saved profile name, empty if unknown
    int signal = 0;              // 0..100
    bool secure = false, connected = false;
};

struct BtDevice {
    std::wstring name;
    bool connected = false, audio = false;
};

// System switches for the control center. Radios (Wi-Fi, Bluetooth) go through
// Windows.Devices.Radios on a background MTA thread, which also applies brightness
// changes, so the UI thread never waits on the system. Posts `msg` when a radio changes.
class SysControls {
public:
    enum RadioState : int { kNone = -1, kOff = 0, kOn = 1, kDisabled = 2 };  // disabled = switched off in hardware
    ~SysControls();
    void Start(HWND notify, UINT msg);  // lazy: first use only
    void Stop();
    bool IsRunning() const { return m_thread.joinable(); }

    int Wifi() const { return m_wifi; }
    int Bluetooth() const { return m_bt; }
    void SetWifi(bool on);
    void SetBluetooth(bool on);
    void SetBrightness(int percent);  // coalesced: only the latest value is applied

    // Wi-Fi networks (WlanAPI). Scan is async; the list arrives with a notify post.
    enum WifiAccess : int { kWifiOk = 0, kWifiNoAdapter = 1, kWifiDenied = 2 };  // denied = location privacy
    void ScanWifi();
    void ConnectWifi(const std::wstring& ssid);  // saved or open network (the UI sends secured new ones to Windows)
    void DisconnectWifi();
    std::vector<WifiNetwork> WifiNetworks();
    std::wstring WifiSsid();  // connected network, empty if none
    int WifiAccessState() const { return m_wifiAccess; }

    // Paired Bluetooth devices (Windows.Devices.Enumeration).
    void RefreshBluetooth();
    std::vector<BtDevice> BtDevices();

    // Mobile hotspot (NetworkOperatorTetheringManager) and airplane mode (Radio Management API).
    // Hotspot: kNone = no internet / unsupported. Busy = switching.
    void RefreshStatus();  // re-reads hotspot + airplane (cheap; on panel open)
    int Hotspot() const { return m_hotspot; }
    int HotspotClients() const { return m_hotspotClients; }
    bool HotspotBusy() const { return m_hotspotBusy; }
    void SetHotspot(bool on);
    int Airplane() const { return m_airplane; }
    void SetAirplane(bool on);

    // Quick system switches, cheap enough for the UI thread. -1 = not available here.
    static int PowerMode();  // 0 best efficiency, 1 balanced, 2 best performance (power mode overlay)
    static bool SetPowerMode(int mode);
    // ASUS laptops: the firmware's fan / power-limit profile (what Armoury Crate and Fn+F5 set).
    // mode as above; false when this isn't such a laptop or the firmware refused.
    static bool SetAsusMode(int mode);
    static int NightLight();  // 0 off, 1 on
    static bool SetNightLight(bool on);
    static int MicMuted();  // default capture device: 0 live, 1 muted
    static bool SetMicMuted(bool muted);

    static std::vector<AudioOutput> Outputs(std::wstring& defaultId);
    static bool SetDefaultOutput(const std::wstring& id);
    static bool DarkMode();
    void SetDarkMode(bool dark);  // registry + broadcast, on the worker

    struct Impl;

    void OnWlanNotify();  // from the WLAN callback thread

private:
    void ThreadMain();
    void Wake();

    std::thread m_thread;
    std::mutex m_lock;
    std::condition_variable m_cv;
    bool m_quit = false;
    int m_wantWifi = -1, m_wantBt = -1, m_wantBright = -1, m_wantDark = -1, m_wantHotspot = -1, m_wantAirplane = -1;
    bool m_wantScan = false, m_wantWlanList = false, m_wantBtList = false, m_wantStatus = false, m_wantDisconnect = false;
    std::wstring m_wantConnect;
    std::atomic<int> m_wifi{kNone}, m_bt{kNone}, m_hotspot{kNone}, m_hotspotClients{0}, m_airplane{kNone};
    std::atomic<int> m_wifiAccess{kWifiOk};
    std::atomic<bool> m_hotspotBusy{false};
    // guarded by m_lock
    std::vector<WifiNetwork> m_nets;
    std::vector<BtDevice> m_bts;
    std::wstring m_ssid;
    HWND m_notify = nullptr;
    UINT m_msg = 0;
};
