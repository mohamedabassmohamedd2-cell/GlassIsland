#include "L10n.h"
#include "Log.h"
#include <shlobj.h>
#include <cstdarg>
#include <unordered_map>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <wrl/client.h>

namespace {
// Short labels with digits (clocks, timers, "100%", graphs) draw with tabular figures,
// so every digit is the same width and a ticking clock never jitters.
bool WantsTabular(const wchar_t* s, UINT32 n) {
    if (n == 0 || n > 40) return false;
    for (UINT32 i = 0; i < n; ++i)
        if (s[i] >= L'0' && s[i] <= L'9') return true;
    return false;
}
IDWriteFactory* SharedDWrite() {
    static Microsoft::WRL::ComPtr<IDWriteFactory> f;
    if (!f) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(f.GetAddressOf()));
    return f.Get();
}
IDWriteTypography* Tabular() {
    static Microsoft::WRL::ComPtr<IDWriteTypography> t;
    if (!t && SharedDWrite() && SUCCEEDED(SharedDWrite()->CreateTypography(&t)))
        t->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
    return t.Get();
}

struct CachedLayout {
    uintptr_t fmtPtr = 0;
    float fontSize = 0.f;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING;
    DWRITE_PARAGRAPH_ALIGNMENT para = DWRITE_PARAGRAPH_ALIGNMENT_NEAR;
    DWRITE_READING_DIRECTION dir = DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
    DWRITE_WORD_WRAPPING wrap = DWRITE_WORD_WRAPPING_WRAP;
    std::wstring text;
    float maxW = -1.f, maxH = -1.f;
    uint64_t stamp = 0;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
};

IDWriteTextLayout* GetTabularLayout(const wchar_t* s, UINT32 n, IDWriteTextFormat* f, float w, float h) {
    if (!Tabular() || !SharedDWrite()) return nullptr;
    static thread_local std::array<CachedLayout, 128> s_cache;
    static thread_local uint64_t s_clock = 0;
    ++s_clock;

    const uintptr_t ptr = reinterpret_cast<uintptr_t>(f);
    const float fsize = f->GetFontSize();
    const DWRITE_FONT_WEIGHT weight = f->GetFontWeight();
    const DWRITE_TEXT_ALIGNMENT align = f->GetTextAlignment();
    const DWRITE_PARAGRAPH_ALIGNMENT para = f->GetParagraphAlignment();
    const DWRITE_READING_DIRECTION dir = f->GetReadingDirection();
    const DWRITE_WORD_WRAPPING wrap = f->GetWordWrapping();
    const std::wstring_view sv(s, n);

    size_t oldest = 0;
    for (size_t i = 0; i < s_cache.size(); ++i) {
        CachedLayout& c = s_cache[i];
        if (c.layout && c.fmtPtr == ptr && c.fontSize == fsize && c.weight == weight &&
            c.align == align && c.para == para && c.dir == dir && c.wrap == wrap && c.text == sv) {
            if (std::abs(c.maxW - w) > 0.05f) {
                c.layout->SetMaxWidth(w);
                c.maxW = w;
            }
            if (std::abs(c.maxH - h) > 0.05f) {
                c.layout->SetMaxHeight(h);
                c.maxH = h;
            }
            c.stamp = s_clock;
            return c.layout.Get();
        }
        if (c.stamp < s_cache[oldest].stamp) oldest = i;
    }

    Microsoft::WRL::ComPtr<IDWriteTextLayout> l;
    if (FAILED(SharedDWrite()->CreateTextLayout(s, n, f, w, h, &l))) return nullptr;
    l->SetTypography(Tabular(), {0, n});

    CachedLayout& slot = s_cache[oldest];
    slot.fmtPtr = ptr;
    slot.fontSize = fsize;
    slot.weight = weight;
    slot.align = align;
    slot.para = para;
    slot.dir = dir;
    slot.wrap = wrap;
    slot.text.assign(s, n);
    slot.maxW = w;
    slot.maxH = h;
    slot.stamp = s_clock;
    slot.layout = std::move(l);
    return slot.layout.Get();
}

void Emit(ID2D1RenderTarget* t, const wchar_t* s, UINT32 n, IDWriteTextFormat* f, const D2D1_RECT_F& r, ID2D1Brush* b,
          D2D1_DRAW_TEXT_OPTIONS o, DWRITE_MEASURING_MODE m) {
    if (WantsTabular(s, n)) {
        if (IDWriteTextLayout* l = GetTabularLayout(s, n, f, std::max(r.right - r.left, 0.f), std::max(r.bottom - r.top, 0.f))) {
            t->DrawTextLayout({r.left, r.top}, l, b, o);
            return;
        }
    }
    t->DrawText(s, n, f, r, b, o, m);
}
}  // namespace

namespace {
struct Hash {
    using is_transparent = void;
    size_t operator()(std::wstring_view s) const { return std::hash<std::wstring_view>{}(s); }
};
std::unordered_map<std::wstring, std::wstring, Hash, std::equal_to<>> g_table;
std::wstring g_code = L"en-US";
bool g_rtl = false;

std::wstring Trim(std::wstring s) {
    const size_t a = s.find_first_not_of(L" \t\r\n\uFEFF");
    if (a == std::wstring::npos) return {};
    const size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}
// "\n" in a file means a line break, "\=" a literal '='
std::wstring Unescape(const std::wstring& s) {
    std::wstring o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            const wchar_t c = s[++i];
            o += c == L'n' ? L'\n' : c;
        } else {
            o += s[i];
        }
    }
    return o;
}
void Parse(const std::string& utf8) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring text(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), text.data(), n);
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = Trim(text.substr(start, end - start));
        start = end + 1;
        if (line.empty() || line[0] == L'#') {
            if (line.rfind(L"#rtl", 0) == 0) g_rtl = line.find(L'1') != std::wstring::npos;
            continue;
        }
        // split at the first " = " not escaped
        size_t eq = std::wstring::npos;
        for (size_t i = 0; i + 2 < line.size(); ++i)
            if (line[i] == L' ' && line[i + 1] == L'=' && line[i + 2] == L' ' && (i == 0 || line[i - 1] != L'\\')) {
                eq = i;
                break;
            }
        if (eq == std::wstring::npos) continue;
        std::wstring k = Unescape(Trim(line.substr(0, eq))), v = Unescape(Trim(line.substr(eq + 3)));
        if (!k.empty() && !v.empty() && k != v) g_table[std::move(k)] = std::move(v);
    }
}
bool LoadFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    std::string data(static_cast<size_t>(std::min<LONGLONG>(size.QuadPart, 4 << 20)), '\0');
    DWORD read = 0;
    ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &read, nullptr);
    CloseHandle(h);
    data.resize(read);
    Parse(data);
    return true;
}
bool LoadResource(const wchar_t* name) {
    HRSRC r = FindResourceW(nullptr, name, MAKEINTRESOURCEW(10) /*RT_RCDATA*/);
    if (!r) return false;
    HGLOBAL g = ::LoadResource(nullptr, r);
    const char* p = g ? static_cast<const char*>(LockResource(g)) : nullptr;
    if (!p) return false;
    Parse(std::string(p, SizeofResource(nullptr, r)));
    return true;
}
bool RtlCode(const std::wstring& c) {
    for (const wchar_t* p : {L"ar", L"he", L"fa", L"ur", L"ps", L"yi"})
        if (_wcsnicmp(c.c_str(), p, 2) == 0 && (c.size() == 2 || c[2] == L'-')) return true;
    return false;
}
bool HasRtl(const wchar_t* s, UINT32 n) {
    for (UINT32 i = 0; i < n; ++i)
        if ((s[i] >= 0x0590 && s[i] <= 0x08FF) || (s[i] >= 0xFB1D && s[i] <= 0xFEFC)) return true;
    return false;
}
D2D1_MATRIX_3X2_F FlipAbout(float cx) { return D2D1::Matrix3x2F::Scale(-1.f, 1.f, {cx, 0.f}); }
}  // namespace

void L10n::Init(int choice, const std::wstring& code) {
    g_table.clear();
    if (!code.empty()) g_code = code;
    else if (choice == 1) g_code = L"en-US";
    else if (choice == 2) g_code = L"ar-EG";
    else g_code = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ARABIC ? L"ar-EG" : L"en-US";
    g_rtl = RtlCode(g_code);
    if (_wcsnicmp(g_code.c_str(), L"en", 2) == 0) return;  // English is built in
    bool any = false;
    if (_wcsnicmp(g_code.c_str(), L"ar", 2) == 0) any = LoadResource(L"LANG_AR");
    PWSTR appData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) {
        any |= LoadFile(std::wstring(appData) + L"\\GlassIsland\\lang\\" + g_code + L".lang");
        CoTaskMemFree(appData);
    }
    Log(L"Language %s: %zu strings%s", g_code.c_str(), g_table.size(), g_rtl ? L", right-to-left" : L"");
    if (!any) {
        g_rtl = false;
        g_code = L"en-US";
    }
}

void L10n::LoadCatalogFromUtf8(const std::string& utf8, const std::wstring& code) {
    g_table.clear();
    g_code = code.empty() ? L"en-US" : code;
    g_rtl = RtlCode(g_code);
    if (!utf8.empty()) Parse(utf8);
}

const std::wstring& L10n::Code() { return g_code; }
bool L10n::Rtl() { return g_rtl; }
bool L10n::Active() { return !g_table.empty(); }

const wchar_t* L10n::Tr(const wchar_t* english) {
    if (g_table.empty() || !english || !*english) return english;
    auto it = g_table.find(std::wstring_view(english));
    return it == g_table.end() ? english : it->second.c_str();
}
std::wstring L10n::Tr(std::wstring_view english) {
    if (g_table.empty()) return std::wstring(english);
    auto it = g_table.find(english);
    return it == g_table.end() ? std::wstring(english) : it->second;
}
std::wstring L10n::Fmt(const wchar_t* fmt, ...) {
    wchar_t buf[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, Tr(fmt), ap);
    va_end(ap);
    return buf;
}

D2D1_MATRIX_3X2_F L10n::Frame(const D2D1_MATRIX_3X2_F& m, float width) {
    if (!g_rtl) return m;
    return D2D1::Matrix3x2F::ReinterpretBaseType(&m)[0] * FlipAbout(width / 2);
}
D2D1_MATRIX_3X2_F L10n::Local(const D2D1_MATRIX_3X2_F& m, float width) {
    if (!g_rtl) return m;
    return FlipAbout(width / 2) * D2D1::Matrix3x2F::ReinterpretBaseType(&m)[0];
}
D2D1_MATRIX_3X2_F L10n::Upright(const D2D1_MATRIX_3X2_F& m, float cx) {
    if (!g_rtl) return m;
    return D2D1::Matrix3x2F::ReinterpretBaseType(&m)[0] * FlipAbout(cx);
}
float L10n::MirrorX(float x, float width) { return g_rtl ? width - x : x; }
int L10n::MirrorX(HWND hwnd, int x) {
    if (!g_rtl) return x;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    return rc.right - x;
}
void L10n::ApplyFormat(IDWriteTextFormat* f) {
    if (f && g_rtl) f->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
}

void L10n::DrawTextImpl(ID2D1RenderTarget* t, const wchar_t* s, UINT32 n, IDWriteTextFormat* f, const D2D1_RECT_F& r, ID2D1Brush* b,
                        D2D1_DRAW_TEXT_OPTIONS o, DWRITE_MEASURING_MODE m) {
    if (!t || !f) return;
    std::wstring tr;
    if (!g_table.empty() && n) {
        auto it = g_table.find(std::wstring_view(s, n));
        if (it != g_table.end()) {
            s = it->second.c_str();
            n = static_cast<UINT32>(it->second.size());
        }
    }
    D2D1_MATRIX_3X2_F base;
    t->GetTransform(&base);
    if (base._11 >= 0.f) {  // this surface isn't mirrored
        Emit(t, s, n, f, r, b, o, m);
        return;
    }
    // un-mirror in place: the text sits where the mirrored layout put it, glyphs read normally
    t->SetTransform(FlipAbout((r.left + r.right) / 2) * D2D1::Matrix3x2F::ReinterpretBaseType(&base)[0]);
    const DWRITE_READING_DIRECTION old = f->GetReadingDirection();
    const DWRITE_TEXT_ALIGNMENT oldAlign = f->GetTextAlignment();
    if (HasRtl(s, n)) {
        f->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
    } else {
        // Latin-only text (a clock, a file name, "100%") keeps its own order; it just moves to the mirrored side
        if (oldAlign == DWRITE_TEXT_ALIGNMENT_LEADING) f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        else if (oldAlign == DWRITE_TEXT_ALIGNMENT_TRAILING) f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    Emit(t, s, n, f, r, b, o, m);
    f->SetReadingDirection(old);
    f->SetTextAlignment(oldAlign);
    t->SetTransform(base);
}

void L10n::DrawLayoutImpl(ID2D1RenderTarget* t, D2D1_POINT_2F origin, IDWriteTextLayout* l, ID2D1Brush* b, D2D1_DRAW_TEXT_OPTIONS o) {
    if (!t || !l) return;
    D2D1_MATRIX_3X2_F base;
    t->GetTransform(&base);
    if (base._11 >= 0.f) {
        t->DrawTextLayout(origin, l, b, o);
        return;
    }
    t->SetTransform(FlipAbout(origin.x + l->GetMaxWidth() / 2) * D2D1::Matrix3x2F::ReinterpretBaseType(&base)[0]);
    l->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT);
    t->DrawTextLayout(origin, l, b, o);
    t->SetTransform(base);
}

