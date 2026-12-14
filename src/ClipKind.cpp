#include "ClipKind.h"
#include "LauncherSearch.h"

#include <cwctype>

namespace {
std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

bool StartsWithNoCase(const std::wstring& s, const wchar_t* prefix) {
    for (size_t i = 0; prefix[i]; ++i)
        if (i >= s.size() || towlower(s[i]) != prefix[i]) return false;
    return true;
}

bool LooksLikeCode(const std::wstring& s) {
    static const wchar_t* const kTokens[] = {L"#include", L"function ", L"=>", L"def ", L"class ", L"return ", L"import ",
                                             L"const ", L"var ", L"let ", L"public ", L"#!/", L"select ", L"};"};
    int lines = 1, codeish = 0, indented = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != L'\n') continue;
        ++lines;
        if (i + 1 < s.size() && (s[i + 1] == L' ' || s[i + 1] == L'\t')) ++indented;
    }
    for (const wchar_t* t : kTokens)
        if (s.find(t) != std::wstring::npos) ++codeish;
    int punctuation = 0;
    for (wchar_t c : s)
        if (c == L'{' || c == L'}' || c == L';' || c == L'(' || c == L')') ++punctuation;
    if (codeish >= 2) return true;
    if (codeish >= 1 && (punctuation >= 2 || indented >= 1)) return true;
    return lines >= 3 && indented * 2 >= lines - 1 && punctuation >= 2;
}
}  // namespace

namespace ClipClassify {
ClipKind Text(const std::wstring& text) {
    const std::wstring s = Trim(text);
    if (s.empty()) return ClipKind::Text;
    const bool oneWord = s.find_first_of(L" \t\r\n") == std::wstring::npos;
    if (oneWord && (StartsWithNoCase(s, L"http://") || StartsWithNoCase(s, L"https://") || StartsWithNoCase(s, L"www.") ||
                    StartsWithNoCase(s, L"mailto:") || StartsWithNoCase(s, L"ftp://")))
        return ClipKind::Link;
    if (s.size() <= 40 && LauncherSearch::ParseColour(s) >= 0) return ClipKind::Color;
    if (LooksLikeCode(s)) return ClipKind::Code;
    return ClipKind::Text;
}

const wchar_t* Label(ClipKind kind) {
    switch (kind) {
    case ClipKind::Link: return L"Link";
    case ClipKind::Color: return L"Color";
    case ClipKind::Code: return L"Code";
    case ClipKind::Image: return L"Image";
    case ClipKind::Files: return L"Files";
    default: return L"Text";
    }
}
}  // namespace ClipClassify
