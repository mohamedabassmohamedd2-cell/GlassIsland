#include "ShellAsync.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>

#include <memory>

using Microsoft::WRL::ComPtr;

namespace {
struct Job {
    bool app = false, admin = false;
    bool hasVerb = false, hasArgs = false, hasDir = false;
    std::wstring verb, file, args, dir;
    int show = SW_SHOWNORMAL;
};

void Execute(const Job& j) {
    if (j.app && j.file.size() > 4 && !_wcsicmp(j.file.c_str() + j.file.size() - 4, L".lnk")) {  // a desktop shortcut
        ShellExecuteW(nullptr, j.admin ? L"runas" : L"open", j.file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (j.app) {
        ComPtr<IShellItem> item;
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, j.file.c_str(), IID_PPV_ARGS(&item))) &&
            SUCCEEDED(SHGetIDListFromObject(item.Get(), &pidl))) {
            SHELLEXECUTEINFOW sei{sizeof(sei)};
            sei.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI;
            sei.lpIDList = pidl;
            sei.lpVerb = j.admin ? L"runas" : nullptr;
            sei.nShow = SW_SHOWNORMAL;
            const BOOL ok = ShellExecuteExW(&sei);
            CoTaskMemFree(pidl);
            if (ok) return;
        }
        const std::wstring target = L"shell:AppsFolder\\" + j.file;
        ShellExecuteW(nullptr, j.admin ? L"runas" : L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    ShellExecuteW(nullptr, j.hasVerb ? j.verb.c_str() : nullptr, j.file.c_str(), j.hasArgs ? j.args.c_str() : nullptr,
                  j.hasDir ? j.dir.c_str() : nullptr, j.show);
}

void CALLBACK Work(PTP_CALLBACK_INSTANCE, void* context) {
    std::unique_ptr<Job> job(static_cast<Job*>(context));
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    Execute(*job);
    if (SUCCEEDED(co)) CoUninitialize();
}

void Submit(std::unique_ptr<Job> job) {
    if (TrySubmitThreadpoolCallback(Work, job.get(), nullptr)) {
        job.release();  // the callback owns it now
        return;
    }
    Execute(*job);  // no pool thread to be had: do it here rather than not at all
}
}  // namespace

namespace ShellAsync {
void Open(const wchar_t* verb, const wchar_t* file, const wchar_t* args, const wchar_t* dir, int show) {
    if (!file) return;
    auto j = std::make_unique<Job>();
    j->hasVerb = verb != nullptr;
    j->hasArgs = args != nullptr;
    j->hasDir = dir != nullptr;
    if (verb) j->verb = verb;
    j->file = file;
    if (args) j->args = args;
    if (dir) j->dir = dir;
    j->show = show;
    Submit(std::move(j));
}

void LaunchApp(const std::wstring& id, bool admin) {
    auto j = std::make_unique<Job>();
    j->app = true;
    j->admin = admin;
    j->file = id;
    Submit(std::move(j));
}
}  // namespace ShellAsync
