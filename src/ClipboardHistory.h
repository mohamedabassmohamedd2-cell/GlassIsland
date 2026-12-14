#pragma once
#include <windows.h>
#include <deque>
#include <string>
#include <vector>
#include "ClipKind.h"

// Clipboard shelf (bonus phase): the last few things you copied, kept in memory only
// (never written to disk). Content that password managers and other apps mark as
// private ("ExcludeClipboardContentFromMonitorProcessing", "CanIncludeInClipboardHistory"
// = 0, "Clipboard Viewer Ignore") is never recorded.
class ClipboardHistory {
public:
    struct Entry {
        enum Kind { Text, Image, Files } kind = Text;
        std::wstring text;                // Text: the text; Files: a display line
        std::vector<std::wstring> files;  // Files
        std::vector<BYTE> png;            // Image: the picture, PNG-compressed
        UINT thumbW = 0, thumbH = 0;      // Image: small premultiplied BGRA preview
        std::vector<BYTE> thumb;
        DWORD time = 0;                   // GetTickCount when copied
        bool pinned = false;              // kept first, never rolls off (v1.0 Phase 5)
        ClipKind category = ClipKind::Text;  // Link / Color / Code / Text / Image / Files
    };

    ~ClipboardHistory() { Stop(); }
    bool Start(HWND listener);  // WM_CLIPBOARDUPDATE goes to the listener
    void Stop();
    bool Running() const { return m_hwnd != nullptr; }

    // call on WM_CLIPBOARDUPDATE. Returns 1 = new entry, 0 = nothing to record, -1 = clipboard busy (retry)
    int OnUpdate();
    bool Copy(size_t index);  // puts an entry back on the clipboard (and moves it to the front)
    void Remove(size_t index);
    void Clear();                // forgets everything that is not pinned
    void TogglePin(size_t index);
    void AddPinned(const std::wstring& text);  // a saved pin, at startup
    void RecordText(const std::wstring& text); // record an unpinned text entry directly
    std::vector<std::wstring> PinnedTexts() const;  // what is worth saving (text pins)
    const std::deque<Entry>& Entries() const { return m_entries; }

    static constexpr size_t kMax = 10, kMaxImages = 3, kMaxPins = 20;

private:
    bool ReadText(Entry& e);
    bool ReadImage(Entry& e);
    bool ReadFiles(Entry& e);
    void Push(Entry e);

    HWND m_hwnd = nullptr;
    DWORD m_selfSeq = 0;  // clipboard sequence number of our own Copy(): not recorded again
    std::deque<Entry> m_entries;
};
