#include "Live.h"
#include "LiveJson.h"
#include "Log.h"
#include <sddl.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

void PostLive(HWND target, LiveEvent::Op op, IslandActivity act) {
    auto* e = new LiveEvent{op, std::move(act)};
    if (!target || !PostMessageW(target, WM_APP_LIVE, 0, reinterpret_cast<LPARAM>(e))) delete e;
}

bool LoadIconFile(const std::wstring& path, UINT px, IslandActivity& out) {
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)))
        return false;
    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (!w || !h || w > 4096 || h > 4096) return false;
    const float k = std::min(1.f, static_cast<float>(px) / std::max(w, h));
    const UINT tw = std::max(1u, static_cast<UINT>(w * k)), th = std::max(1u, static_cast<UINT>(h * k));
    ComPtr<IWICBitmapScaler> sc;
    ComPtr<IWICFormatConverter> cv;
    if (FAILED(wic->CreateBitmapScaler(&sc)) || FAILED(sc->Initialize(frame.Get(), tw, th, WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&cv)) ||
        FAILED(cv->Initialize(sc.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return false;
    std::vector<BYTE> px32(static_cast<size_t>(tw) * th * 4);
    if (FAILED(cv->CopyPixels(nullptr, tw * 4, static_cast<UINT>(px32.size()), px32.data()))) return false;
    out.icon = std::move(px32);
    out.iconW = tw;
    out.iconH = th;
    return true;
}

namespace {
std::wstring Wide(const std::string& u, size_t maxChars) {
    std::wstring w(u.size(), L'\0');
    w.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, u.data(), static_cast<int>(u.size()), w.data(), static_cast<int>(w.size()))));
    for (wchar_t& c : w)
        if (c < 0x20) c = L' ';  // no control characters on screen
    if (w.size() > maxChars) w = w.substr(0, maxChars - 1) + L"\u2026";
    return w;
}
}  // namespace

void LiveServer::Start(HWND target) {
    if (m_thread.joinable()) return;
    m_target = target;
    m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_thread = std::thread([this] { Run(); });
}

void LiveServer::Stop() {
    if (!m_thread.joinable()) return;
    SetEvent(m_stop);
    m_thread.join();
    CloseHandle(m_stop);
    m_stop = nullptr;
}

std::string LiveServer::Handle(const std::string& line) {
    LiveJson::Object j;
    if (!LiveJson::ParseObject(line, j)) return R"({"ok":false,"error":"bad json"})";
    if (!j.strings.count("id") || j.strings["id"].empty()) return R"({"ok":false,"error":"id required"})";
    IslandActivity a;
    a.id = L"api:" + Wide(j.strings["id"], 64);
    if ((j.booleans.count("dismiss") && j.booleans["dismiss"]) || j.strings["op"] == "dismiss") {
        PostLive(m_target, LiveEvent::Dismiss, std::move(a));
        return R"({"ok":true})";
    }
    a.title = Wide(j.strings["title"], 120);
    a.sub = Wide(j.strings["subtitle"], 160);
    a.compact = Wide(j.strings["compact"], 24);
    if (j.numbers.count("progress")) a.progress = static_cast<float>(std::clamp(j.numbers["progress"], 0.0, 1.0));
    else if (j.booleans.count("indeterminate") && j.booleans["indeterminate"]) a.progress = IslandActivity::kIndeterminate;
    if (j.numbers.count("durationMs")) a.durationMs = static_cast<DWORD>(std::clamp(j.numbers["durationMs"], 1500.0, 60000.0));
    if (j.strings.count("accentColor")) {
        std::string c = j.strings["accentColor"];
        if (!c.empty() && c[0] == '#') c.erase(0, 1);
        if (c.size() == 6 && c.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos) {
            a.accent = static_cast<UINT32>(std::stoul(c, nullptr, 16));
            a.hasAccent = true;
        }
    }
    if (j.strings.count("action")) a.action = Wide(j.strings["action"], 2048);
    // "app": whose dock icon gets the progress ring (exe name like "code.exe", or an AUMID)
    if (j.strings.count("app")) {
        a.target = Wide(j.strings["app"], 128);
        for (auto& ch : a.target) ch = static_cast<wchar_t>(towlower(ch));
    }
    // up to two buttons, each with its own action ("copy:..." text can be a whole error log)
    auto buttonAction = [&](const char* key) {
        if (!j.strings.count(key)) return std::wstring();
        const std::string& v = j.strings[key];
        return Wide(v, v.rfind("copy:", 0) == 0 ? 16384 : 2048);
    };
    a.button = Wide(j.strings["button"], 24);
    a.action1 = buttonAction("buttonAction");
    a.button2 = Wide(j.strings["button2"], 24);
    a.action2 = buttonAction("button2Action");
    if (a.button.empty()) {  // a lone second button becomes the first
        a.button = std::move(a.button2);
        a.action1 = std::move(a.action2);
        a.button2.clear();
        a.action2.clear();
    }
    if (j.strings.count("icon")) LoadIconFile(Wide(j.strings["icon"], MAX_PATH), 64, a);
    if (a.title.empty() && a.progress == IslandActivity::kNoProgress) return R"({"ok":false,"error":"title or progress required"})";
    const bool announce = j.booleans.count("announce") && j.booleans["announce"];
    PostLive(m_target, announce ? LiveEvent::Announce : LiveEvent::Update, std::move(a));
    return R"({"ok":true})";
}

void LiveServer::Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // WIC for icon files
    // Owner (this user) and SYSTEM only; low-integrity (sandboxed) processes can't write up.
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)(A;;GA;;;SY)", SDDL_REVISION_1, &sd, nullptr);
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool first = true;
    while (WaitForSingleObject(m_stop, 0) != WAIT_OBJECT_0) {
        HANDLE pipe = CreateNamedPipeW(L"\\\\.\\pipe\\GlassIsland",
                                       PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                                       PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096,
                                       65536, 0, sd ? &sa : nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            Log(L"Live Activities: pipe unavailable (%lu)", GetLastError());
            break;
        }
        first = false;
        ResetEvent(ov.hEvent);
        BOOL ok = ConnectNamedPipe(pipe, &ov);
        DWORD err = ok ? ERROR_PIPE_CONNECTED : GetLastError();
        if (err == ERROR_IO_PENDING) {
            HANDLE hs[2] = {m_stop, ov.hEvent};
            if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) == WAIT_OBJECT_0) {
                CancelIo(pipe);
                CloseHandle(pipe);
                break;
            }
            DWORD n;
            err = GetOverlappedResult(pipe, &ov, &n, FALSE) ? ERROR_PIPE_CONNECTED : GetLastError();
        }
        if (err == ERROR_PIPE_CONNECTED) {
            std::string buf;
            char chunk[4096];
            for (;;) {  // one client: read lines until it closes (at most 64 KB pending, 10 s idle)
                ResetEvent(ov.hEvent);
                DWORD n = 0;
                if (!ReadFile(pipe, chunk, sizeof(chunk), &n, &ov)) {
                    if (GetLastError() != ERROR_IO_PENDING) break;
                    HANDLE hs[2] = {m_stop, ov.hEvent};
                    const DWORD w = WaitForMultipleObjects(2, hs, FALSE, 10000);
                    if (w != WAIT_OBJECT_0 + 1) {
                        CancelIo(pipe);
                        break;
                    }
                    if (!GetOverlappedResult(pipe, &ov, &n, FALSE)) break;
                }
                if (!n) break;
                buf.append(chunk, n);
                size_t nl;
                while ((nl = buf.find('\n')) != std::string::npos) {
                    std::string line = buf.substr(0, nl);
                    buf.erase(0, nl + 1);
                    if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
                    const std::string reply = Handle(line) + "\n";
                    DWORD wr = 0;
                    ResetEvent(ov.hEvent);
                    if (!WriteFile(pipe, reply.data(), static_cast<DWORD>(reply.size()), &wr, &ov) && GetLastError() == ERROR_IO_PENDING)
                        if (WaitForSingleObject(ov.hEvent, 2000) != WAIT_OBJECT_0) CancelIo(pipe);
                }
                if (buf.size() > 65536) break;
            }
            if (!buf.empty() && buf.find_first_not_of(" \t\r\n") != std::string::npos) Handle(buf);  // last line without '\n'
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
    }
    CloseHandle(ov.hEvent);
    if (sd) LocalFree(sd);
    CoUninitialize();
}

