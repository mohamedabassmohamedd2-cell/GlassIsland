#include "ClipboardHistory.h"
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>

using Microsoft::WRL::ComPtr;

namespace {
constexpr size_t kMaxTextChars = 512 * 1024;  // bigger copies (logs, dumps) aren't kept
constexpr UINT kThumbW = 192, kThumbH = 120;

UINT Fmt(const wchar_t* name) { return RegisterClipboardFormatW(name); }

// "please don't record this" markers set by password managers, Windows Terminal, etc.
bool Private() {
    if (IsClipboardFormatAvailable(Fmt(L"ExcludeClipboardContentFromMonitorProcessing"))) return true;
    if (IsClipboardFormatAvailable(Fmt(L"Clipboard Viewer Ignore"))) return true;
    const UINT can = Fmt(L"CanIncludeInClipboardHistory");
    if (IsClipboardFormatAvailable(can)) {
        if (HANDLE h = GetClipboardData(can)) {
            if (const DWORD* v = static_cast<const DWORD*>(GlobalLock(h))) {
                const bool no = *v == 0;
                GlobalUnlock(h);
                if (no) return true;
            }
        }
    }
    return false;
}

ComPtr<IWICImagingFactory> Wic() {
    ComPtr<IWICImagingFactory> f;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}

HGLOBAL GlobalCopy(const void* data, size_t size) {
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!h) return nullptr;
    if (void* p = GlobalLock(h)) {
        memcpy(p, data, size);
        GlobalUnlock(h);
        return h;
    }
    GlobalFree(h);
    return nullptr;
}
}  // namespace

bool ClipboardHistory::Start(HWND listener) {
    if (m_hwnd) return true;
    if (!AddClipboardFormatListener(listener)) return false;
    m_hwnd = listener;
    return true;
}

void ClipboardHistory::Stop() {
    if (m_hwnd) RemoveClipboardFormatListener(m_hwnd);
    m_hwnd = nullptr;
    m_entries.clear();  // nothing lingers once the feature is off
}

int ClipboardHistory::OnUpdate() {
    if (!m_hwnd) return 0;
    const DWORD seq = GetClipboardSequenceNumber();
    if (seq == m_selfSeq) return 0;
    if (!OpenClipboard(m_hwnd)) return -1;  // another app still holds it
    int result = 0;
    if (!Private()) {
        Entry e;
        e.time = GetTickCount();
        bool ok = false;
        if (IsClipboardFormatAvailable(CF_HDROP)) ok = ReadFiles(e);
        if (!ok && IsClipboardFormatAvailable(CF_UNICODETEXT)) ok = ReadText(e);
        if (!ok && IsClipboardFormatAvailable(CF_DIB)) ok = ReadImage(e);
        if (ok) {
            Push(std::move(e));
            result = 1;
        }
    }
    CloseClipboard();
    return result;
}

bool ClipboardHistory::ReadText(Entry& e) {
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (!h) return false;
    const wchar_t* p = static_cast<const wchar_t*>(GlobalLock(h));
    if (!p) return false;
    const size_t n = wcsnlen(p, GlobalSize(h) / sizeof(wchar_t));
    if (n <= kMaxTextChars) e.text.assign(p, n);
    GlobalUnlock(h);
    if (e.text.find_first_not_of(L" \t\r\n") == std::wstring::npos) return false;  // empty / whitespace only
    e.kind = Entry::Text;
    return true;
}

bool ClipboardHistory::ReadFiles(Entry& e) {
    HDROP drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
    if (!drop) return false;
    const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < n && i < 256; ++i) {
        wchar_t path[MAX_PATH * 2];
        if (DragQueryFileW(drop, i, path, ARRAYSIZE(path))) e.files.emplace_back(path);
    }
    if (e.files.empty()) return false;
    const std::wstring& f = e.files.front();
    const size_t slash = f.find_last_of(L"\\/");
    e.text = slash == std::wstring::npos ? f : f.substr(slash + 1);
    if (e.files.size() > 1) e.text += L"  +" + std::to_wstring(e.files.size() - 1);
    e.kind = Entry::Files;
    return true;
}

bool ClipboardHistory::ReadImage(Entry& e) {
    HBITMAP hbm = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));  // synthesized from CF_DIB by Windows
    if (!hbm) return false;
    BITMAP bm{};
    GetObjectW(hbm, sizeof(bm), &bm);
    if (bm.bmWidth <= 0 || bm.bmHeight <= 0 || static_cast<double>(bm.bmWidth) * bm.bmHeight > 40e6) return false;
    auto wic = Wic();
    if (!wic) return false;
    ComPtr<IWICBitmap> src;
    if (FAILED(wic->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapIgnoreAlpha, &src))) return false;

    // keep the picture as PNG (a screenshot is ~0.3-2 MB instead of 8 MB raw)
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->WriteSource(src.Get(), nullptr)) || FAILED(frame->Commit()) || FAILED(enc->Commit()))
        return false;
    STATSTG st{};
    stream->Stat(&st, STATFLAG_NONAME);
    e.png.resize(static_cast<size_t>(st.cbSize.QuadPart));
    LARGE_INTEGER zero{};
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    ULONG read = 0;
    stream->Read(e.png.data(), static_cast<ULONG>(e.png.size()), &read);
    if (read != e.png.size()) return false;

    // small preview for the island
    const float sc = std::min(static_cast<float>(kThumbW) / bm.bmWidth, static_cast<float>(kThumbH) / bm.bmHeight);
    e.thumbW = std::max(1u, static_cast<UINT>(bm.bmWidth * std::min(sc, 1.f)));
    e.thumbH = std::max(1u, static_cast<UINT>(bm.bmHeight * std::min(sc, 1.f)));
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(src.Get(), e.thumbW, e.thumbH, WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom)))
        return false;
    e.thumb.resize(static_cast<size_t>(e.thumbW) * e.thumbH * 4);
    if (FAILED(conv->CopyPixels(nullptr, e.thumbW * 4, static_cast<UINT>(e.thumb.size()), e.thumb.data()))) return false;
    for (size_t i = 3; i < e.thumb.size(); i += 4) e.thumb[i] = 255;  // clipboard bitmaps are opaque
    e.text = std::to_wstring(bm.bmWidth) + L" × " + std::to_wstring(bm.bmHeight);
    e.kind = Entry::Image;
    return true;
}

void ClipboardHistory::Push(Entry e) {
    e.category = e.kind == Entry::Image ? ClipKind::Image : e.kind == Entry::Files ? ClipKind::Files : ClipClassify::Text(e.text);
    // the same thing copied again moves to the front instead of appearing twice
    for (size_t i = 0; i < m_entries.size(); ++i) {
        const Entry& o = m_entries[i];
        const bool same = o.kind == e.kind && (e.kind == Entry::Image ? o.png == e.png
                                               : e.kind == Entry::Files ? o.files == e.files
                                                                        : o.text == e.text);
        if (same) {
            if (o.pinned) return;  // already pinned: it stays where it is
            m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(i));
            break;
        }
    }
    size_t pins = 0;  // newest unpinned entry goes right after the pins
    while (pins < m_entries.size() && m_entries[pins].pinned) ++pins;
    m_entries.insert(m_entries.begin() + static_cast<std::ptrdiff_t>(pins), std::move(e));
    size_t images = 0;
    for (size_t i = 0; i < m_entries.size();) {  // pictures are the heavy ones: keep only a few
        if (!m_entries[i].pinned && m_entries[i].kind == Entry::Image && ++images > kMaxImages)
            m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(i));
        else
            ++i;
    }
    while (m_entries.size() > pins + kMax) m_entries.pop_back();
}

bool ClipboardHistory::Copy(size_t index) {
    if (!m_hwnd || index >= m_entries.size() || !OpenClipboard(m_hwnd)) return false;
    EmptyClipboard();
    const Entry& e = m_entries[index];
    bool ok = false;
    if (e.kind == Entry::Text) {
        if (HGLOBAL h = GlobalCopy(e.text.c_str(), (e.text.size() + 1) * sizeof(wchar_t)))
            ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr || (GlobalFree(h), false);
    } else if (e.kind == Entry::Files) {
        std::vector<BYTE> buf(sizeof(DROPFILES));
        auto* df = reinterpret_cast<DROPFILES*>(buf.data());
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        for (const auto& f : e.files) {
            const BYTE* p = reinterpret_cast<const BYTE*>(f.c_str());
            buf.insert(buf.end(), p, p + (f.size() + 1) * sizeof(wchar_t));
        }
        buf.push_back(0), buf.push_back(0);  // list terminator
        if (HGLOBAL h = GlobalCopy(buf.data(), buf.size())) ok = SetClipboardData(CF_HDROP, h) != nullptr || (GlobalFree(h), false);
        const DWORD effect = DROPEFFECT_COPY;
        if (HGLOBAL h = GlobalCopy(&effect, sizeof(effect)))
            if (!SetClipboardData(Fmt(CFSTR_PREFERREDDROPEFFECT), h)) GlobalFree(h);
    } else if (auto wic = Wic()) {  // PNG -> 32-bit DIB
        ComPtr<IStream> stream;
        ComPtr<IWICBitmapDecoder> dec;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> conv;
        UINT w = 0, h = 0;
        if (HGLOBAL mem = GlobalCopy(e.png.data(), e.png.size());
            mem && SUCCEEDED(CreateStreamOnHGlobal(mem, TRUE, &stream)) &&
            SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) &&
            SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                       WICBitmapPaletteTypeCustom)) &&
            SUCCEEDED(conv->GetSize(&w, &h))) {
            const size_t stride = static_cast<size_t>(w) * 4, bytes = stride * h;
            if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + bytes)) {
                if (BYTE* p = static_cast<BYTE*>(GlobalLock(g))) {
                    auto* bih = reinterpret_cast<BITMAPINFOHEADER*>(p);
                    *bih = {sizeof(BITMAPINFOHEADER)};
                    bih->biWidth = static_cast<LONG>(w);
                    bih->biHeight = -static_cast<LONG>(h);  // top-down
                    bih->biPlanes = 1;
                    bih->biBitCount = 32;
                    bih->biCompression = BI_RGB;
                    bih->biSizeImage = static_cast<DWORD>(bytes);
                    conv->CopyPixels(nullptr, static_cast<UINT>(stride), static_cast<UINT>(bytes), p + sizeof(*bih));
                    GlobalUnlock(g);
                    ok = SetClipboardData(CF_DIB, g) != nullptr;
                }
                if (!ok) GlobalFree(g);
            }
        } else if (mem && !stream) {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
    m_selfSeq = GetClipboardSequenceNumber();
    size_t pins = 0;
    while (pins < m_entries.size() && m_entries[pins].pinned) ++pins;
    if (ok && index > pins && !m_entries[index].pinned) {  // most recent first (after the pins)
        Entry moved = std::move(m_entries[index]);
        m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index));
        m_entries.insert(m_entries.begin() + static_cast<std::ptrdiff_t>(pins), std::move(moved));
    }
    return ok;
}

void ClipboardHistory::Remove(size_t index) {
    if (index < m_entries.size()) m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index));
}

void ClipboardHistory::Clear() {
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [](const Entry& e) { return !e.pinned; }),
                    m_entries.end());
}

void ClipboardHistory::TogglePin(size_t index) {
    if (index >= m_entries.size()) return;
    Entry e = std::move(m_entries[index]);
    m_entries.erase(m_entries.begin() + static_cast<std::ptrdiff_t>(index));
    size_t pins = 0;
    while (pins < m_entries.size() && m_entries[pins].pinned) ++pins;
    if (!e.pinned && pins >= kMaxPins) {  // full: leave it as it was
        m_entries.insert(m_entries.begin() + static_cast<std::ptrdiff_t>(std::min(index, m_entries.size())), std::move(e));
        return;
    }
    e.pinned = !e.pinned;
    // newly pinned: last of the pins; unpinned: first of the history
    m_entries.insert(m_entries.begin() + static_cast<std::ptrdiff_t>(pins), std::move(e));
}

void ClipboardHistory::AddPinned(const std::wstring& text) {
    if (text.empty()) return;
    size_t pins = 0;
    while (pins < m_entries.size() && m_entries[pins].pinned) ++pins;
    if (pins >= kMaxPins) return;
    Entry e;
    e.kind = Entry::Text;
    e.text = text;
    e.category = ClipClassify::Text(text);
    e.pinned = true;
    e.time = GetTickCount();
    m_entries.insert(m_entries.begin() + static_cast<std::ptrdiff_t>(pins), std::move(e));
}

void ClipboardHistory::RecordText(const std::wstring& text) {
    if (text.find_first_not_of(L" \t\r\n") == std::wstring::npos) return;
    Entry e;
    e.kind = Entry::Text;
    e.text = text;
    e.time = GetTickCount();
    Push(std::move(e));
}

std::vector<std::wstring> ClipboardHistory::PinnedTexts() const {
    std::vector<std::wstring> out;
    for (const Entry& e : m_entries)
        if (e.pinned && e.kind == Entry::Text) out.push_back(e.text.substr(0, 4000));
    return out;
}
