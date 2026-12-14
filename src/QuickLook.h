#pragma once
#include <windows.h>
#include <string>
#include <vector>

// Quick Look (bonus phase): what the launcher shows when you peek at a file.
// Loading runs on a worker thread; the result is posted back to a window.
struct QuickLookContent {
    std::wstring path, name, info;    // info: "Type · size · modified"
    std::vector<std::wstring> lines;  // text files: the first lines
    UINT w = 0, h = 0;                // otherwise: a large thumbnail (premultiplied BGRA)
    std::vector<BYTE> px;
    UINT gen = 0;
};

namespace QuickLook {
// Posts msg(wParam = gen, lParam = QuickLookContent* the receiver must delete) to hwnd.
void LoadAsync(HWND hwnd, UINT msg, const std::wstring& path, UINT gen);
}  // namespace QuickLook
