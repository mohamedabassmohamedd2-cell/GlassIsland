#pragma once
#include <windows.h>
#include <string>
#include <vector>

// One-click actions for files held on the notch shelf (v1.0 Phase 5). Zip and Convert run on
// a worker thread and report through the notch as live activities (PostLive).
namespace ShelfActions {
enum Action { Zip = 1, CopyPaths = 2, ToPng = 3, ToJpg = 4, ToWebp = 5 };
bool IsImage(const std::wstring& path);
bool CanWriteWebp();  // Windows has no WebP encoder unless an extension adds one
void Run(HWND notify, int action, std::vector<std::wstring> paths);
}
