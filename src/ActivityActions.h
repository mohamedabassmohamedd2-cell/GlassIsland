#pragma once
#include <windows.h>
#include <string>

namespace ActivityActions {
// True if `path` has no device prefix, NTFS alternate data stream, trailing dots/spaces,
// or control/quote characters, and carries a passive document/media extension safe to open
// directly from an untrusted Live Activity payload.
bool IsSafeDocumentPath(const std::wstring& path);

// Reveals `path` in File Explorer via COM (SHOpenFolderAndSelectItems), avoiding command-line
// quoting pitfalls and extra explorer.exe spawns.
bool RevealInExplorer(const std::wstring& path);

// Executes a Live Activity action ("copy:...", "focus:...", "reveal:...", "open:...", http(s) URL,
// or local path) with untrusted-source hardening.
void Execute(HWND clipboardOwner, bool trusted, const std::wstring& action);
}  // namespace ActivityActions
