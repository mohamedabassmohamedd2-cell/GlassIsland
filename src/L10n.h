#pragma once
#include <windows.h>
#include <wrl/client.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <string>
#include <string_view>
#include <utility>

// Localization (v1.0 Phase 6). Text is looked up by its English wording, so untranslated text
// simply stays English. Tables: lang\<code>.lang built into the exe, or the same file name in
// %APPDATA%\GlassIsland\lang (which wins, so anyone can fix or add a language). File format:
// UTF-8, one "English = Translation" per line, '#' starts a comment.
//
// Right-to-left languages mirror whole surfaces: Frame() flips a window's drawing about its
// width, MirrorX() flips mouse x the same way, and DrawText()/DrawBitmap() un-flip each piece of
// text and each picture in place, so glyphs read correctly while the layout is mirrored.
namespace L10n {
void Init(int choice, const std::wstring& code);  // choice: 0 auto (Windows' language), 1 English, 2 Arabic
void LoadCatalogFromUtf8(const std::string& utf8, const std::wstring& code);  // used by unit tests
const std::wstring& Code();                         // "en-US", "ar-EG", ...
bool Rtl();
bool Active();                                      // a translation table is loaded
const wchar_t* Tr(const wchar_t* english);          // translated, or english itself
std::wstring Tr(std::wstring_view english);
std::wstring Fmt(const wchar_t* englishFormat, ...);  // Tr(format) then swprintf

// mirroring helpers (identity / pass-through when not RTL)
D2D1_MATRIX_3X2_F Frame(const D2D1_MATRIX_3X2_F& m, float width);  // m, then flip about the window
D2D1_MATRIX_3X2_F Local(const D2D1_MATRIX_3X2_F& m, float width);  // flip a panel's own content, then m
D2D1_MATRIX_3X2_F Upright(const D2D1_MATRIX_3X2_F& brush, float cx);  // bitmap brush on a mirrored surface
float MirrorX(float x, float width);
int MirrorX(HWND hwnd, int clientX);                 // for WM_* mouse x in client pixels
void ApplyFormat(IDWriteTextFormat* f);              // right-to-left reading direction when RTL

inline ID2D1RenderTarget* RT(ID2D1RenderTarget* p) { return p; }
template <class T> ID2D1RenderTarget* RT(const Microsoft::WRL::ComPtr<T>& p) { return p.Get(); }

void DrawTextImpl(ID2D1RenderTarget* t, const wchar_t* s, UINT32 n, IDWriteTextFormat* f, const D2D1_RECT_F& r, ID2D1Brush* b,
                  D2D1_DRAW_TEXT_OPTIONS o, DWRITE_MEASURING_MODE m);
template <class C>
void DrawText(const C& ctx, const wchar_t* s, UINT32 n, IDWriteTextFormat* f, const D2D1_RECT_F& r, ID2D1Brush* b,
              D2D1_DRAW_TEXT_OPTIONS o = D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE m = DWRITE_MEASURING_MODE_NATURAL) {
    DrawTextImpl(RT(ctx), s, n, f, r, b, o, m);
}
void DrawLayoutImpl(ID2D1RenderTarget* t, D2D1_POINT_2F origin, IDWriteTextLayout* l, ID2D1Brush* b, D2D1_DRAW_TEXT_OPTIONS o);
template <class C>
void DrawTextLayout(const C& ctx, D2D1_POINT_2F origin, IDWriteTextLayout* l, ID2D1Brush* b,
                    D2D1_DRAW_TEXT_OPTIONS o = D2D1_DRAW_TEXT_OPTIONS_NONE) {
    DrawLayoutImpl(RT(ctx), origin, l, b, o);
}
// pictures (icons, album art, thumbnails) stay the right way round on a mirrored surface
template <class C, class... A>
void DrawBitmap(const C& ctx, ID2D1Bitmap* bmp, const D2D1_RECT_F& r, A&&... rest) {
    D2D1_MATRIX_3X2_F base;
    ctx->GetTransform(&base);
    if (base._11 < 0.f)
        ctx->SetTransform(D2D1::Matrix3x2F::Scale(-1.f, 1.f, {(r.left + r.right) / 2, 0.f}) *
                          D2D1::Matrix3x2F::ReinterpretBaseType(&base)[0]);
    ctx->DrawBitmap(bmp, r, std::forward<A>(rest)...);
    if (base._11 < 0.f) ctx->SetTransform(base);
}
}  // namespace L10n
