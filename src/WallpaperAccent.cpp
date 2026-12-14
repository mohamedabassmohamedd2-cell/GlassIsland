#include "WallpaperAccent.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
std::wstring WallpaperPath() {
    wchar_t path[MAX_PATH]{};
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0);
    return path;
}

void RgbToHsv(float r, float g, float b, float& h, float& s, float& v) {
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    if (d <= 1e-5f) {
        h = 0;
        return;
    }
    if (mx == r) h = std::fmod((g - b) / d, 6.f);
    else if (mx == g) h = (b - r) / d + 2.f;
    else h = (r - g) / d + 4.f;
    h *= 60.f;
    if (h < 0) h += 360.f;
}

void HsvToRgb(float h, float s, float v, float out[3]) {
    const float c = v * s, x = c * (1 - std::fabs(std::fmod(h / 60.f, 2.f) - 1)), m = v - c;
    float r = 0, g = 0, b = 0;
    if (h < 60) r = c, g = x;
    else if (h < 120) r = x, g = c;
    else if (h < 180) g = c, b = x;
    else if (h < 240) g = x, b = c;
    else if (h < 300) r = x, b = c;
    else r = c, b = x;
    out[0] = r + m, out[1] = g + m, out[2] = b + m;
}
}  // namespace

std::wstring WallpaperAccent::Signature() {
    const std::wstring path = WallpaperPath();
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return path;
    wchar_t t[48];
    swprintf_s(t, L"|%08lx%08lx|%lu", fa.ftLastWriteTime.dwHighDateTime, fa.ftLastWriteTime.dwLowDateTime,
               fa.nFileSizeLow);
    return path + t;
}

bool WallpaperAccent::Compute(float out[3]) {
    const std::wstring path = WallpaperPath();
    if (path.empty()) return false;
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> conv;
    constexpr UINT kN = 64;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame.Get(), kN, kN, WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom)))
        return false;
    std::vector<BYTE> px(kN * kN * 4);
    if (FAILED(conv->CopyPixels(nullptr, kN * 4, static_cast<UINT>(px.size()), px.data()))) return false;

    // 24 hue buckets weighted by vividness (saturation x brightness): picks the colour that
    // stands out, not the average (which is usually a muddy grey-brown).
    constexpr int kBuckets = 24;
    double weight[kBuckets]{}, sx[kBuckets]{}, sy[kBuckets]{}, ss[kBuckets]{}, sv[kBuckets]{};
    for (size_t i = 0; i < px.size(); i += 4) {
        const float b = px[i] / 255.f, g = px[i + 1] / 255.f, r = px[i + 2] / 255.f;
        float h, s, v;
        RgbToHsv(r, g, b, h, s, v);
        if (s < 0.18f || v < 0.18f) continue;  // greys and near-black carry no hue
        const double w = s * s * v;
        const int k = std::min(kBuckets - 1, static_cast<int>(h / (360.f / kBuckets)));
        weight[k] += w;
        sx[k] += w * std::cos(h * 3.14159265 / 180.0);  // circular mean of the hue
        sy[k] += w * std::sin(h * 3.14159265 / 180.0);
        ss[k] += w * s;
        sv[k] += w * v;
    }
    int best = -1;
    double bestW = 0;
    for (int k = 0; k < kBuckets; ++k) {  // a bucket plus its neighbours, so a hue split across two still wins
        const double w = weight[k] + 0.5 * (weight[(k + 1) % kBuckets] + weight[(k + kBuckets - 1) % kBuckets]);
        if (w > bestW) bestW = w, best = k;
    }
    if (best < 0 || weight[best] < 4.0) return false;  // a grey / monochrome wallpaper: keep the default accent
    float h = static_cast<float>(std::atan2(sy[best], sx[best]) * 180.0 / 3.14159265);
    if (h < 0) h += 360.f;
    // readable on dark and light glass: vivid, never too dark or washed out
    const float s = std::clamp(static_cast<float>(ss[best] / weight[best]) * 1.1f, 0.55f, 0.9f);
    const float v = std::clamp(static_cast<float>(sv[best] / weight[best]) * 1.1f, 0.78f, 0.98f);
    HsvToRgb(h, s, v, out);
    return true;
}
