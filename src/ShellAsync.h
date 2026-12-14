#pragma once
#include <string>

// Shell launches off the UI thread. ShellExecute resolves the target, may load shell
// extensions and can wait on the app it starts, which held every GlassIsland surface for
// 40+ ms per click. These copy their arguments and run on a thread-pool thread with its own
// STA; they touch no GlassIsland object, so nothing they use can be destroyed under them.
namespace ShellAsync {
// Same arguments as ShellExecuteW without the window; null pointers stay null.
void Open(const wchar_t* verb, const wchar_t* file, const wchar_t* args, const wchar_t* dir, int show);
// Starts a Start-menu app by its AppUserModelID or parsing name (shell:AppsFolder\<id>).
void LaunchApp(const std::wstring& id, bool admin);
}  // namespace ShellAsync
