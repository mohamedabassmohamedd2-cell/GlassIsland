#pragma once
#include <string>

// Text the app keeps on disk (pinned clips, tasks) is sealed with Windows DPAPI, so only this
// Windows account can read it back.
namespace Secret {
std::wstring Seal(const std::wstring& text);   // "enc:<base64>"; empty if Windows refuses
std::wstring Open(const std::wstring& value);  // sealed values are opened; anything else is returned as is
bool IsSealed(const std::wstring& value);
}  // namespace Secret
