#include "Live.h"
#include "Log.h"
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devguid.h>
#include <ntddstor.h>
#include "BackgroundTasks.h"

namespace {
std::wstring Size(ULONGLONG b) {
    wchar_t t[32];
    if (b >= 1000ull * 1000 * 1000 * 1000) swprintf_s(t, L"%.1f TB", b / 1e12);
    else if (b >= 1000ull * 1000 * 1000) swprintf_s(t, L"%.1f GB", b / 1e9);
    else swprintf_s(t, L"%.0f MB", b / 1e6);
    return t;
}

// USB / SD / MMC bus, or a drive Windows itself calls removable.
bool IsRemovable(wchar_t letter) {
    const wchar_t root[] = {letter, L':', L'\\', 0};
    const UINT type = GetDriveTypeW(root);
    if (type == DRIVE_REMOVABLE) return true;
    if (type != DRIVE_FIXED) return false;
    const wchar_t dev[] = {L'\\', L'\\', L'.', L'\\', letter, L':', 0};
    HANDLE h = CreateFileW(dev, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    STORAGE_PROPERTY_QUERY q{StorageDeviceProperty, PropertyStandardQuery};
    BYTE buf[1024]{};
    DWORD n = 0;
    bool usb = false;
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), buf, sizeof(buf), &n, nullptr)) {
        const auto* d = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(buf);
        usb = d->BusType == BusTypeUsb || d->BusType == BusTypeSd || d->BusType == BusTypeMmc;
    }
    CloseHandle(h);
    return usb;
}

void Card(HWND target, wchar_t letter) {
    const wchar_t root[] = {letter, L':', L'\\', 0};
    wchar_t label[MAX_PATH + 1]{};
    GetVolumeInformationW(root, label, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0);
    ULARGE_INTEGER freeB{}, total{};
    GetDiskFreeSpaceExW(root, nullptr, &total, &freeB);
    IslandActivity a;
    a.id = std::wstring(L"usb:") + letter;
    a.kind = IslandActivity::Live;
    a.trusted = true;
    a.title = std::wstring(label[0] ? label : L"USB drive") + L" (" + letter + L":)";
    a.sub = total.QuadPart ? Size(total.QuadPart) + L"  \u00b7  " + Size(freeB.QuadPart) + L" free" : L"Connected";
    a.button = L"Eject";
    a.action = std::wstring(L"open:") + root;  // the card opens the drive
    a.accent = 0xFF9F0A;
    a.hasAccent = true;
    a.durationMs = 8000;
    PostLive(target, LiveEvent::Announce, std::move(a));
}

// The disk device for a drive letter, then its parent (the USB storage device) is ejected
// the way "Safely Remove Hardware" does it.
bool EjectLetter(wchar_t letter, std::wstring& vetoed) {
    const wchar_t dev[] = {L'\\', L'\\', L'.', L'\\', letter, L':', 0};
    HANDLE h = CreateFileW(dev, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    STORAGE_DEVICE_NUMBER want{};
    DWORD n = 0;
    const bool ok = DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &want, sizeof(want), &n, nullptr);
    CloseHandle(h);
    if (!ok) return false;

    DEVINST disk = 0;
    HDEVINFO info = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_DISK, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (info == INVALID_HANDLE_VALUE) return false;
    SP_DEVICE_INTERFACE_DATA ifd{sizeof(ifd)};
    for (DWORD i = 0; !disk && SetupDiEnumDeviceInterfaces(info, nullptr, &GUID_DEVINTERFACE_DISK, i, &ifd); ++i) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(info, &ifd, nullptr, 0, &need, nullptr);
        std::vector<BYTE> buf(need);
        auto* det = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA dd{sizeof(dd)};
        if (!SetupDiGetDeviceInterfaceDetailW(info, &ifd, det, need, nullptr, &dd)) continue;
        HANDLE d = CreateFileW(det->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (d == INVALID_HANDLE_VALUE) continue;
        STORAGE_DEVICE_NUMBER sdn{};
        if (DeviceIoControl(d, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &sdn, sizeof(sdn), &n, nullptr) &&
            sdn.DeviceNumber == want.DeviceNumber && sdn.DeviceType == want.DeviceType)
            disk = dd.DevInst;
        CloseHandle(d);
    }
    SetupDiDestroyDeviceInfoList(info);
    if (!disk) return false;
    DEVINST parent = 0;
    if (CM_Get_Parent(&parent, disk, 0) != CR_SUCCESS) parent = disk;
    for (int attempt = 0; attempt < 3; ++attempt) {  // files closing a moment late: try again
        PNP_VETO_TYPE veto = PNP_VetoTypeUnknown;
        wchar_t name[MAX_PATH]{};
        if (CM_Request_Device_EjectW(parent, &veto, name, MAX_PATH, 0) == CR_SUCCESS && veto == PNP_VetoTypeUnknown) return true;
        vetoed = name;
        Sleep(400);
    }
    return false;
}
}  // namespace

void Drives::OnArrival(HWND target, DWORD unitMask) {
    BackgroundTasks::Start(L"drive arrival", [target, unitMask] {  // drive queries can block while it spins up
        for (int i = 0; i < 26; ++i)
            if (unitMask & (1u << i)) {
                const wchar_t letter = static_cast<wchar_t>(L'A' + i);
                if (IsRemovable(letter)) Card(target, letter);
            }
    });
}

void Drives::OnRemoved(HWND target, DWORD unitMask) {
    for (int i = 0; i < 26; ++i)
        if (unitMask & (1u << i)) {
            IslandActivity a;
            a.id = std::wstring(L"usb:") + static_cast<wchar_t>(L'A' + i);
            PostLive(target, LiveEvent::Dismiss, std::move(a));
        }
}

void Drives::Eject(HWND target, wchar_t letter) {
    BackgroundTasks::Start(L"drive eject", [target, letter] {
        std::wstring veto;
        const bool ok = EjectLetter(letter, veto);
        IslandActivity a;
        a.id = std::wstring(L"usb:") + letter;
        a.trusted = true;
        a.accent = ok ? 0x30D158 : 0xFF453A;
        a.hasAccent = true;
        a.title = ok ? L"Safe to remove" : L"Can't eject yet";
        a.sub = ok ? std::wstring(L"Drive ") + letter + L": can be unplugged"
                   : std::wstring(L"A program is still using ") + letter + L":";
        a.durationMs = 5000;
        if (!ok) Log(L"Eject %c: refused%s%s", letter, veto.empty() ? L"" : L" by ", veto.c_str());
        PostLive(target, LiveEvent::Announce, std::move(a));
    });
}
