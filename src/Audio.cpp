#include "Audio.h"
#include "Log.h"
#include <cmath>

class VolumeWatcher::Callback final : public IAudioEndpointVolumeCallback, public IMMNotificationClient {
public:
    Callback(HWND hwnd, UINT volumeMsg, UINT deviceMsg) : m_hwnd(hwnd), m_volumeMsg(volumeMsg), m_deviceMsg(deviceMsg) {}

    // IUnknown
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = InterlockedDecrement(&m_ref);
        if (!r) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IAudioEndpointVolumeCallback))
            *out = static_cast<IAudioEndpointVolumeCallback*>(this);
        else if (iid == __uuidof(IMMNotificationClient))
            *out = static_cast<IMMNotificationClient*>(this);
        else {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    // IAudioEndpointVolumeCallback (called on an audio thread)
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA d) override {
        if (d) {
            const auto level = static_cast<WPARAM>(std::lround(d->fMasterVolume * 1000.f));
            PostMessageW(m_hwnd, m_volumeMsg, level, d->bMuted ? 1 : 0);
        }
        return S_OK;
    }

    // IMMNotificationClient
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) PostMessageW(m_hwnd, m_deviceMsg, 0, 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    LONG m_ref = 1;
    HWND m_hwnd;
    UINT m_volumeMsg, m_deviceMsg;
};

VolumeWatcher::~VolumeWatcher() {
    Unbind();
    if (m_enum && m_cb) m_enum->UnregisterEndpointNotificationCallback(m_cb);
    if (m_cb) m_cb->Release();
}

bool VolumeWatcher::Start(HWND notify, UINT volumeMsg, UINT deviceMsg) {
    CHECK_HR(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_enum)));
    m_cb = new Callback(notify, volumeMsg, deviceMsg);
    m_enum->RegisterEndpointNotificationCallback(m_cb);
    Rebind();
    return true;
}

void VolumeWatcher::Unbind() {
    if (m_endpoint && m_cb) m_endpoint->UnregisterControlChangeNotify(m_cb);
    m_endpoint.Reset();
    m_meter.Reset();
}

void VolumeWatcher::Rebind() {
    Unbind();
    if (!m_enum) return;
    Microsoft::WRL::ComPtr<IMMDevice> device;
    if (FAILED(m_enum->GetDefaultAudioEndpoint(eRender, eConsole, &device))) return;  // no speakers
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr,
                                reinterpret_cast<void**>(m_endpoint.GetAddressOf()))))
        return;
    m_endpoint->RegisterControlChangeNotify(m_cb);
    device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_INPROC_SERVER, nullptr,
                     reinterpret_cast<void**>(m_meter.GetAddressOf()));
}

float VolumeWatcher::Level(bool* muted) const {
    float level = 0.f;
    BOOL m = FALSE;
    if (m_endpoint) {
        m_endpoint->GetMasterVolumeLevelScalar(&level);
        m_endpoint->GetMute(&m);
    }
    if (muted) *muted = m != FALSE;
    return level;
}

void VolumeWatcher::SetLevel(float level) {
    if (!m_endpoint) return;
    level = level < 0.f ? 0.f : level > 1.f ? 1.f : level;
    if (level > 0.f) m_endpoint->SetMute(FALSE, nullptr);
    m_endpoint->SetMasterVolumeLevelScalar(level, nullptr);
}

void VolumeWatcher::SetMute(bool mute) {
    if (m_endpoint) m_endpoint->SetMute(mute ? TRUE : FALSE, nullptr);
}

void VolumeWatcher::Step(float delta) {
    if (!m_endpoint) return;
    float level = 0.f;
    if (FAILED(m_endpoint->GetMasterVolumeLevelScalar(&level))) return;
    level = std::round((level + delta) * 50.f) / 50.f;  // snap to 2% steps like the system flyout
    level = level < 0.f ? 0.f : level > 1.f ? 1.f : level;
    if (delta > 0) m_endpoint->SetMute(FALSE, nullptr);
    m_endpoint->SetMasterVolumeLevelScalar(level, nullptr);  // our callback then shows the OSD
}

float VolumeWatcher::Peak() const {
    float p = 0.f;
    if (m_meter) m_meter->GetPeakValue(&p);
    return p;
}
