#include "ShelfActions.h"
#include "L10n.h"
#include "Live.h"
#include "Log.h"
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <thread>
#include "BackgroundTasks.h"

using Microsoft::WRL::ComPtr;

namespace {
std::wstring Ext(const std::wstring& p) {
    const wchar_t* e = PathFindExtensionW(p.c_str());
    std::wstring s = e ? e : L"";
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}
std::wstring Dir(const std::wstring& p) { return p.substr(0, p.find_last_of(L'\\')); }
std::wstring Name(const std::wstring& p) { return p.substr(p.find_last_of(L'\\') + 1); }
std::wstring Stem(const std::wstring& p) {
    std::wstring n = Name(p);
    const size_t dot = n.find_last_of(L'.');
    return dot == std::wstring::npos || dot == 0 ? n : n.substr(0, dot);
}
bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
std::wstring Unique(const std::wstring& dir, const std::wstring& stem, const std::wstring& ext) {
    std::wstring p = dir + L"\\" + stem + ext;
    for (int i = 2; Exists(p) && i < 1000; ++i) p = dir + L"\\" + stem + L" (" + std::to_wstring(i) + L")" + ext;
    return p;
}

void Report(HWND notify, const std::wstring& id, const std::wstring& title, const std::wstring& sub, const std::wstring& reveal,
            bool ok) {
    IslandActivity a;
    a.id = id;
    a.trusted = true;
    a.progress = 1.f;
    a.accent = ok ? 0x30D158 : 0xFF453A;
    a.hasAccent = true;
    a.title = title;
    a.sub = sub;
    if (!reveal.empty()) a.action = L"reveal:" + reveal;
    a.durationMs = 6000;
    PostLive(notify, LiveEvent::Announce, std::move(a));
}

void Working(HWND notify, const std::wstring& id, const std::wstring& title, const std::wstring& sub) {
    IslandActivity a;
    a.id = id;
    a.trusted = true;
    a.progress = IslandActivity::kIndeterminate;
    a.accent = 0x0A84FF;
    a.hasAccent = true;
    a.title = title;
    a.sub = sub;
    a.compact = title;
    PostLive(notify, LiveEvent::Update, std::move(a));
}

// Windows' own tar.exe (libarchive) writes standard .zip files with -a
void ZipFiles(HWND notify, std::vector<std::wstring> paths) {
    const std::wstring dir = Dir(paths[0]);
    const std::wstring out = Unique(dir, paths.size() == 1 ? Stem(paths[0]) : L"Archive", L".zip");
    Working(notify, L"shelf:zip", L10n::Tr(L"Zipping"),
            L10n::Fmt(paths.size() == 1 ? L"%zu item" : L"%zu items", paths.size()));
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -a -c -f \"" + out + L"\"";
    for (const auto& p : paths) cmd += L" -C \"" + Dir(p) + L"\" \"" + Name(p) + L"\"";
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    DWORD code = 1;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 10 * 60 * 1000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (code == 0 && Exists(out)) {
        Report(notify, L"shelf:zip", L10n::Tr(L"Zipped"), Name(out), out, true);
    } else {
        if (Exists(out)) DeleteFileW(out.c_str());
        Log(L"Shelf: zip failed (%lu)", code);
        Report(notify, L"shelf:zip", L10n::Tr(L"Couldn't zip"), L10n::Tr(L"A file may be in use"), L"", false);
    }
}

bool ConvertOne(IWICImagingFactory* wic, const std::wstring& src, const std::wstring& dst, const GUID& container) {
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapFrameEncode> fe;
    ComPtr<IPropertyBag2> props;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateDecoderFromFilename(src.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)))
        return false;
    // JPEG has no alpha: flatten to 24-bit; the others keep 32-bit BGRA
    const bool jpg = container == GUID_ContainerFormatJpeg;
    WICPixelFormatGUID fmt = jpg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
    if (FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(frame.Get(), fmt, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return false;
    UINT w = 0, h = 0;
    conv->GetSize(&w, &h);
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(dst.c_str(), GENERIC_WRITE)) ||
        FAILED(wic->CreateEncoder(container, nullptr, &enc)) || FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&fe, &props)))
        return false;
    if (jpg && props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_R4;
        v.fltVal = 0.92f;
        props->Write(1, &opt, &v);
    }
    double dx = 96, dy = 96;
    frame->GetResolution(&dx, &dy);
    if (FAILED(fe->Initialize(props.Get())) || FAILED(fe->SetSize(w, h)) || FAILED(fe->SetPixelFormat(&fmt)) ||
        !IsEqualGUID(fmt, jpg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA))
        return false;
    fe->SetResolution(dx, dy);
    return SUCCEEDED(fe->WriteSource(conv.Get(), nullptr)) && SUCCEEDED(fe->Commit()) && SUCCEEDED(enc->Commit());
}

void ConvertImages(HWND notify, std::vector<std::wstring> paths, int action) {
    const GUID container = action == ShelfActions::ToJpg ? GUID_ContainerFormatJpeg
                           : action == ShelfActions::ToWebp ? GUID_ContainerFormatWebp
                                                            : GUID_ContainerFormatPng;
    const wchar_t* ext = action == ShelfActions::ToJpg ? L".jpg" : action == ShelfActions::ToWebp ? L".webp" : L".png";
    const std::wstring label = action == ShelfActions::ToJpg ? L"JPG" : action == ShelfActions::ToWebp ? L"WebP" : L"PNG";
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    int done = 0, images = 0;
    std::wstring last;
    for (const auto& p : paths) {
        if (!ShelfActions::IsImage(p)) continue;
        ++images;
        Working(notify, L"shelf:convert", L10n::Tr(L"Converting"), Name(p) + L" \u2192 " + label);
        const std::wstring dst = Unique(Dir(p), Stem(p), ext);
        if (wic && ConvertOne(wic.Get(), p, dst, container)) {
            ++done;
            last = dst;
        } else {
            DeleteFileW(dst.c_str());  // never leave half a file behind
            Log(L"Shelf: could not convert %s", p.c_str());
        }
    }
    wic.Reset();
    CoUninitialize();
    if (done)
        Report(notify, L"shelf:convert", L10n::Fmt(L"Converted to %s", label.c_str()),
               done == 1 ? Name(last) : L10n::Fmt(L"%d of %d pictures", done, images), last, true);
    else
        Report(notify, L"shelf:convert", L10n::Tr(L"Couldn't convert"),
               L10n::Tr(images ? L"Windows can't read or write these pictures" : L"No pictures"), L"", false);
}
}  // namespace

bool ShelfActions::IsImage(const std::wstring& path) {
    const std::wstring e = Ext(path);
    for (const wchar_t* x : {L".png", L".jpg", L".jpeg", L".bmp", L".gif", L".tif", L".tiff", L".webp", L".heic", L".heif", L".jxr",
                             L".ico", L".avif"})
        if (e == x) return true;
    return false;
}

bool ShelfActions::CanWriteWebp() {
    static int cached = -1;
    if (cached < 0) {
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICBitmapEncoder> enc;
        cached = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
                         SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatWebp, nullptr, &enc))
                     ? 1
                     : 0;
    }
    return cached == 1;
}

void ShelfActions::Run(HWND notify, int action, std::vector<std::wstring> paths) {
    if (paths.empty()) return;
    if (action == CopyPaths) {
        std::wstring text;
        for (const auto& p : paths) text += (text.empty() ? L"" : L"\r\n") + p;
        if (OpenClipboard(notify)) {
            EmptyClipboard();
            if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t))) {
                memcpy(GlobalLock(h), text.c_str(), (text.size() + 1) * sizeof(wchar_t));
                GlobalUnlock(h);
                if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
            }
            CloseClipboard();
        }
        Report(notify, L"shelf:paths", L10n::Tr(L"Paths copied"),
               paths.size() == 1 ? Name(paths[0]) : L10n::Fmt(L"%zu paths", paths.size()), L"", true);
        return;
    }
    BackgroundTasks::Start(L"shelf action", [notify, action, paths = std::move(paths)]() mutable {
        if (action == Zip) ZipFiles(notify, std::move(paths));
        else ConvertImages(notify, std::move(paths), action);
    });
}
