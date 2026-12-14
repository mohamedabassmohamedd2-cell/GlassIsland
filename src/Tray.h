#pragma once
#include <windows.h>
#include <shellapi.h>

// Notification-area icon. The icon is drawn in code (a tiny glass pill),
// so the app ships no image files.
class Tray {
public:
    ~Tray();
    bool Add(HWND owner, UINT callbackMessage);
    void Remove();

private:
    NOTIFYICONDATAW m_nid{};
    HICON m_icon = nullptr;
    bool m_added = false;
};
