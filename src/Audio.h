#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wrl/client.h>

// Watches the default speaker's master volume through Core Audio callbacks.
// Posts volumeMsg (wParam = level 0..1000, lParam = muted) and deviceMsg when the
// default output device changes (call Rebind() on the UI thread then).
class VolumeWatcher {
public:
    ~VolumeWatcher();
    bool Start(HWND notify, UINT volumeMsg, UINT deviceMsg);
    void Rebind();
    void Step(float delta);  // nudge master volume (scroll gesture); unmutes when raising
    float Peak() const;
    float Level(bool* muted) const;  // master volume 0..1
    void SetLevel(float level);      // 0..1; unmutes when raised above 0
    void SetMute(bool mute);      // current output peak 0..1 (for audio-reactive visuals)

private:
    void Unbind();

    class Callback;
    Callback* m_cb = nullptr;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> m_enum;
    Microsoft::WRL::ComPtr<IAudioEndpointVolume> m_endpoint;
    Microsoft::WRL::ComPtr<IAudioMeterInformation> m_meter;
};
