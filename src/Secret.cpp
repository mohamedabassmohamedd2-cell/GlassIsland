#include "Secret.h"

#include <windows.h>
#include <dpapi.h>
#include <wincrypt.h>

namespace Secret {
namespace {
constexpr wchar_t kPrefix[] = L"enc:";
}

bool IsSealed(const std::wstring& value) { return value.rfind(kPrefix, 0) == 0; }

std::wstring Seal(const std::wstring& text) {
    DATA_BLOB in{static_cast<DWORD>(text.size() * sizeof(wchar_t)),
                 reinterpret_cast<BYTE*>(const_cast<wchar_t*>(text.data()))};
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"GlassIsland", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return L"";
    DWORD chars = 0;
    std::wstring b64;
    if (CryptBinaryToStringW(out.pbData, out.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &chars)) {
        b64.resize(chars);
        if (CryptBinaryToStringW(out.pbData, out.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, b64.data(), &chars))
            b64.resize(chars);
        else
            b64.clear();
    }
    LocalFree(out.pbData);
    return b64.empty() ? L"" : kPrefix + b64;
}

std::wstring Open(const std::wstring& value) {
    if (!IsSealed(value)) return value;
    const wchar_t* b64 = value.c_str() + 4;
    DWORD bytes = 0;
    if (!CryptStringToBinaryW(b64, 0, CRYPT_STRING_BASE64, nullptr, &bytes, nullptr, nullptr)) return L"";
    std::string raw(bytes, '\0');
    if (!CryptStringToBinaryW(b64, 0, CRYPT_STRING_BASE64, reinterpret_cast<BYTE*>(raw.data()), &bytes, nullptr, nullptr)) return L"";
    DATA_BLOB in{bytes, reinterpret_cast<BYTE*>(raw.data())}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return L"";
    std::wstring text(reinterpret_cast<wchar_t*>(out.pbData), out.cbData / sizeof(wchar_t));
    LocalFree(out.pbData);
    return text;
}
}  // namespace Secret
