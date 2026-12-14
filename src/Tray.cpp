#include "Tray.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {
float Coverage(float d) { return std::clamp(0.5f - d, 0.f, 1.f); }

// Signed distance to a rounded box centred at the origin.
float SdRoundBox(float x, float y, float hw, float hh, float r) {
    const float qx = std::fabs(x) - (hw - r), qy = std::fabs(y) - (hh - r);
    const float ox = std::max(qx, 0.f), oy = std::max(qy, 0.f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - r;
}

// Dark glass pill with a light rim and a green status dot, anti-aliased via SDF.
HICON MakePillIcon(int size) {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = size;
    bi.bV5Height = -size;  // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!color) return LoadIconW(nullptr, IDI_APPLICATION);

    auto* px = static_cast<uint32_t*>(bits);
    const float s = static_cast<float>(size);
    const float hw = s * 0.47f, hh = s * 0.24f, r = hh;
    const float dotX = hw - r, dotR = hh * 0.42f;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float fx = x + 0.5f - s / 2, fy = y + 0.5f - s / 2;
            const float d = SdRoundBox(fx, fy, hw, hh, r);
            const float outer = Coverage(d);
            const float inner = Coverage(d + 1.2f);
            const float rim = outer - inner;
            const float dot = Coverage(std::sqrt((fx - dotX) * (fx - dotX) + fy * fy) - dotR) * inner;
            const float body = inner - dot;
            // icons use straight (non-premultiplied) alpha
            const float inv = outer > 0.f ? 1.f / outer : 0.f;
            const float rr = (rim * 0.85f + body * 0.09f + dot * 0.204f) * inv;
            const float gg = (rim * 0.85f + body * 0.09f + dot * 0.780f) * inv;
            const float bb = (rim * 0.88f + body * 0.11f + dot * 0.349f) * inv;
            const auto c = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
            px[y * size + x] = (c(outer) << 24) | (c(rr) << 16) | (c(gg) << 8) | c(bb);
        }
    }

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{TRUE, 0, 0, mask, color};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
}
}  // namespace

Tray::~Tray() {
    Remove();
    if (m_icon) DestroyIcon(m_icon);
}

bool Tray::Add(HWND owner, UINT callbackMessage) {
    if (!m_icon) m_icon = MakePillIcon(GetSystemMetrics(SM_CXSMICON));
    m_nid = {};
    m_nid.cbSize = sizeof(m_nid);
    m_nid.hWnd = owner;
    m_nid.uID = 1;
    m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    m_nid.uCallbackMessage = callbackMessage;
    m_nid.hIcon = m_icon;
    wcscpy_s(m_nid.szTip, L"GlassIsland");
    m_added = Shell_NotifyIconW(NIM_ADD, &m_nid) != FALSE;
    if (m_added) {
        m_nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &m_nid);
    }
    return m_added;
}

void Tray::Remove() {
    if (m_added) {
        Shell_NotifyIconW(NIM_DELETE, &m_nid);
        m_added = false;
    }
}
