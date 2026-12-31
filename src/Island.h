#pragma once
#include "Lyrics.h"
#include <windows.h>
#include <climits>
#include <wincodec.h>
#include <array>
#include <functional>
#include <map>
#include <string>
#include <oleidl.h>
#include <vector>
#include "Backdrop.h"
#include "Gpu.h"
#include "Media.h"
#include "Renderer.h"
#include "Settings.h"
#include "Spring.h"

using ComPtrWic = Microsoft::WRL::ComPtr<IWICBitmap>;

struct IslandShape { float w, h, r; };  // a pill / notch size (DIPs)

// One entry of the clipboard shelf, as the island shows it.
struct IslandClip {
    enum Kind { Text, Image, Files } kind = Text;
    std::wstring text;           // snippet / file name / picture size
    UINT w = 0, h = 0;
    std::vector<BYTE> thumb;     // Image: premultiplied BGRA preview
    bool pinned = false;
};

enum class IslandState { Idle, Peek, Expanded };          // interaction level
enum class OsdKind { Volume, Brightness, Charging, LowBattery, Full };
enum class MediaCommand { Previous = 0, PlayPause = 1, Next = 2 };

// A short-lived card that drops out of the island: a new notification, or a heat alert.
struct IslandActivity {
    enum Kind { Notification, Heat, System, Live } kind = Notification;  // System: GlassIsland's own notices
    // Live Activities (v1.0 Phase 3): an id updates the same activity in place. With a progress
    // (0..1, or kIndeterminate) it stays in the closed notch as a ring until dismissed.
    static constexpr float kNoProgress = -1.f, kIndeterminate = -2.f;
    std::wstring id;
    float progress = kNoProgress;
    std::wstring compact;        // short text beside the ring at rest ("42%", "3.1 MB/s")
    UINT32 accent = 0;           // 0xRRGGBB; 0 = default
    bool hasAccent = false;
    DWORD durationMs = 0;        // card time; 0 = default
    std::wstring action;         // on click (validated by the app)
    bool trusted = false;        // made by GlassIsland itself (may use internal actions)
    UINT tick = 0;               // indeterminate animation step (advances per update)
    std::wstring title, sub, button;  // button empty = none
    std::wstring button2;             // a second button, left of the first (live activities)
    std::wstring action1, action2;    // what each button does (live activities; validated by the app)
    std::wstring target;              // notification: app id; heat: unused
    DWORD pid = 0;                    // heat: the busy process
    UINT iconW = 0, iconH = 0;
    std::vector<BYTE> icon;           // premultiplied BGRA, optional
};

// The Dynamic Island window: a top-centre, click-through-outside-the-pill,
// never-activating topmost window. The island shows one "view" at a time
// (clock, media, volume, battery...). Each view has its own shape; switching
// views just retargets springs, so the pill morphs and content cross-fades.
// When every spring is at rest the island draws nothing and uses no CPU.
class Island {
public:
    ~Island();

    bool Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop);
    void Show();
    void SetHidden(bool hidden);  // fullscreen apps: out of the way entirely
    void SetFocusTint(bool on);  // Focus on: an amber edge
    // the next timed meeting (Smart resting content shows it in the last hour before it); empty title: none
    void SetNextEvent(const std::wstring& title, ULONGLONG startUtc);
    void SetSlim(bool slim);      // notch over a fullscreen app: a thin sliver at rest
    void SetCompact(bool compact);  // a window reaches under it: stay visible but don't widen for text
    void SetCaptureExcluded(bool excluded);
    void OnBackdropUpdated();
    HWND Hwnd() const { return m_hwnd; }
    int BackdropTarget() const { return m_bdTarget; }
    void ApplySettings(const Settings& settings);

    bool IsAnimating() const { return m_animating; }
    HANDLE FrameWaitHandle() const { return m_renderer.FrameWaitHandle(); }
    void Tick();  // advance springs one frame and render

    void SetState(IslandState state);
    void ShowExpanded(UINT autoCollapseMs);
    void OpenTab(int tab);  // open on a tab: 0 Now, 1 Clipboard, 2 Shelf, 3 Timer
    void ShowOsd(OsdKind kind, float level, bool muted = false);
    void SetMedia(const MediaInfo& info);
    void SetTopInset(float inset);  // gap above the pill: 8 normally, small inside the top bar
    void SetPrivacy(bool camera, bool microphone);  // green / orange dots beside the pill
    void ShowActivity(const IslandActivity& activity);
    // Live Activities: show (announce) or quietly update the activity with this id.
    void UpdateLive(IslandActivity activity, bool announce);
    void DismissLive(const std::wstring& id);
    // Ongoing live progress by owner, for the dock's rings: L"::downloads" for browser downloads,
    // else the activity's "app" (lower-case exe name or AUMID). value: 0..1 or kIndeterminate;
    // second: the update count, which turns an indeterminate ring one step per update.
    std::map<std::wstring, std::pair<float, UINT>> LiveProgress() const;
    std::function<void()> onLivesChanged;
    bool HasLive(const std::wstring& id) const;
    void SetBattery(int percent, bool charging);    // resting "battery" content
    void SetCpuLoad(float load);                    // resting "pulse dot" content (0..1)

    // drop shelf (called by the OLE drop target)
    void OnDragHover(bool over);
    void OnFilesDropped(const std::vector<std::wstring>& files);

    // clipboard shelf: newest first. added = something was just copied (a small nudge)
    void SetClips(const std::vector<IslandClip>& clips, bool added);
    std::function<void(int)> onClipChosen;   // copy this entry again
    std::function<void(int)> onClipRemoved;  // right-click
    std::function<void()> onClipsCleared;
    std::function<void(int)> onClipPinned;   // pin / unpin (index into the clips)
    std::function<void(int, const std::vector<std::wstring>&)> onShelfAction;  // ShelfActions::Action on the held files

    std::function<void(POINT)> onContextMenu;
    std::function<void(MediaCommand)> onMediaCommand;
    std::function<void(double)> onSeek;        // drag the music card's progress bar: seconds
    std::function<void(POINT)> onOutputMenu;   // the music card's speaker button: pick an output
    std::function<void(float)> onScrollVolume;  // wheel over the island: volume delta (0..1 units)
    std::function<float()> peakSource;          // output level for the audio-reactive bars
    std::function<void()> onWake;
    std::function<bool()> isTyping;  // quiet mode: hold cards while the user types  // glass needs a fresh backdrop (snapshot mode)
    std::function<void(int)> onTaskDone;  // a task was ticked off
    void SetTasks(const std::vector<std::wstring>& tasks);
    void OpenTasks();
    std::function<void()> onTimerDone;  // the countdown reached zero (Focus pomodoro)
    void StartTimer(int minutes);
    std::function<void(const IslandActivity&, int button)> onActivity;  // card (0) or button 1 / 2 clicked

private:
    enum : UINT_PTR { kTimerCollapse = 1, kTimerClock, kTimerOsd, kTimerProgress, kTimerTrim, kTimerMeter, kTimerActivity,
                      kTimerCountdown, kTimerHoverIntent, kTimerLiveGc, kTimerClipCaret, kTimerLyric, kTimerQuiet, kTimerAppVol, kTimerAppVolRead, kTimerStopwatch };
    enum View { kNone, kIdleMedia, kPeekClock, kPeekMedia, kExpClock, kExpMedia, kOsd, kShelf, kActivity, kClips, kTimer, kIdleTimer, kIdleLive, kTasks, kViewCount };
    struct ShelfItem {
        std::wstring path, name;
        ComPtrWic wic;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
        UINT gen = 0xFFFFFFFF;
        bool tried = false;
    };

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    void Kick();  // start (or continue) the animation loop
    void Impulse(float strength);  // liquid "boing" on interaction
    void Layout();
    void ConfigureSprings();
    View ActiveView() const;
    void UpdateTargets();
    void UpdateInfo();
    void ScheduleClock();
    void UpdateRegion();
    int HitButton(float x, float y) const;
    double MediaPosition() const;
    void DecodeArt(const std::vector<uint8_t>& bytes);
    const float* MediaTint() const;

    void EnsureResources(ID2D1DeviceContext* ctx);
    void Render();
    // Phase 20: the island as a notch growing out of the top edge of the screen
    bool Notch() const { return m_settings.islandStyle == 0; }
    bool Calm() const { return m_settings.islandEffects == 0; }  // fewer effects: no bounce, squash, gloss or glow
    void RenderNotch();
    IslandShape ShapeOf(View v) const;
    void DrawViews(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc);
    void ApplyTop();
    float m_insetWanted = 8.f;
    void DrawArt(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rect, float radius, float a);
    void DrawGlyph(ID2D1DeviceContext* ctx, wchar_t glyph, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect,
                   const D2D1_COLOR_F& color);
    void DrawIdleMedia(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawPeekClock(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawPeekMedia(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawExpClock(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawExpMedia(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawOsd(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawIdle(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawShelf(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawActivity(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawClips(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    // Phase 20.2: tabs in the open island (Now, Clipboard, Shelf, Timer) and a timer
    static bool Tabbed(View v) { return v == kExpClock || v == kExpMedia || v == kClips || v == kShelf || v == kTimer || v == kTasks; }
    D2D1_RECT_F TabRect(const D2D1_RECT_F& pill, int i) const;
    int HitTab(float x, float y) const;
    void SelectTab(int tab);
    void DrawTabs(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawTimer(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawStopwatch(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawTasks(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    int HitTask(float x, float y) const;
    D2D1_RECT_F ClockWidget(const D2D1_RECT_F& pill, int i) const;  // 0 tasks, 1 timer
    ULONGLONG StopwatchMs() const;
    std::vector<std::wstring> m_tasks;
    int m_hoverTask = -1;
    bool m_swOn = false;
    ULONGLONG m_swStart = 0, m_swHeld = 0;  // running since / time kept from before
    void DrawIdleTimer(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawIdleLive(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawRing(ID2D1DeviceContext* ctx, float cx, float cy, float r, float progress, UINT tick, D2D1_COLOR_F c, float a);
    void ExpireLives();
    int HitTimer(float x, float y) const;  // 0..4 preset, 10 pause/resume, 11 cancel, -1 none
    void TimerTick();
    ULONGLONG TimerLeft() const;  // ms
    int m_tab = 0, m_hoverTab = -1, m_hoverTimer = -1;
    bool m_slim = false, m_compact = false;
    Spring m_tabX;
    bool m_timerOn = false, m_timerPaused = false;
    ULONGLONG m_timerEnd = 0, m_timerLeftPaused = 0, m_timerTotal = 0, m_timerShownSec = 0;
    int HitClip(float x, float y) const;  // index into m_clips, -1 none
    D2D1_RECT_F ActivityButton(const D2D1_RECT_F& rc, int which = 1) const;  // 1 right button, 2 the one left of it
    bool Vanished() const;  // "hide while idle" and nothing to show
    void DrawPrivacy(ID2D1DeviceContext* ctx, float right, float cy);
    // A second bubble left of the resting pill when two things run at once: the pill shows a
    // timer or live activity, the bubble the music (album art) or a second activity's ring.
    enum Bubble { kBubbleNone, kBubbleMusic, kBubbleLive };
    Bubble SecondBubble() const;
    void DrawBubble(ID2D1DeviceContext* ctx, float left, float cy, float h);
    bool HitBubble(float x, float y) const;
    Bubble m_bubbleKind = kBubbleNone;  // what the bubble last showed (kept while it fades out)
    void DrawShelfButton(ID2D1DeviceContext* ctx, wchar_t glyph, float x, float y, float a);
    void EnsureShelfIcon(ShelfItem& item, ID2D1DeviceContext* ctx);
    D2D1_RECT_F PillRect(View v) const;
    int HitShelf(float x, float y) const;
    int HitShelfButton(float x, float y) const;  // 1 open shelf, 2 back, 3 clear
    void DragOut(int index);
    void UpdateMeter();
    float Bar(int i, float fallback) const;
    void CanvasPixels(UINT& w, UINT& h) const;

    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    Backdrop* m_backdrop = nullptr;  // shared, owned by App
    int m_bdTarget = -1;
    Settings m_settings;
    float m_dpi = 96.f;
    IslandState m_state = IslandState::Idle;
    View m_view = kNone;

    // animated properties (DIPs / 0..1)
    Spring m_w, m_h, m_r, m_hoverA, m_specX, m_osdLevel;
    int m_screenL = INT_MIN, m_screenT = 0;  // canvas' top-left on screen (pixels)
    void PublishEdges();
    std::array<Spring, kViewCount> m_viewA;
    std::array<Spring, 3> m_btnA;
    std::vector<Spring*> m_springs;
    Spring m_camA, m_micA, m_vanish, m_bubA;
    bool m_camera = false, m_mic = false;

    float m_bars[4]{};
    double m_meterT = 0;
    bool m_meterOn = false;
    int m_hscroll = 0;
    DWORD m_lastSkip = 0;

    struct ClipSlot {
        IslandClip clip;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
        UINT gen = 0xFFFFFFFF;
    };
    std::vector<ClipSlot> m_clips;
    int m_clipFirst = 0, m_pressClip = -1, m_hoverClip = -1;
    // search (v1.0 Phase 5): the island takes the keyboard while the field is open
    bool m_clipSearch = false;
    std::wstring m_clipQuery;
    std::vector<int> m_clipView;  // indices into m_clips that match the query
    void RebuildClipView();
    void EndClipSearch();
    int HitClipPin(float x, float y) const;
    std::vector<std::pair<int, D2D1_RECT_F>> m_shelfPills;  // action buttons, as last drawn
    int HitShelfPill(float x, float y) const;
    int m_hoverPill = -1;
    DWORD m_copiedAt = 0;
    std::vector<ShelfItem> m_shelf;
    bool m_dragOver = false;
    int m_pressShelf = -1;
    POINT m_pressPt{};
    Microsoft::WRL::ComPtr<IDropTarget> m_dropTarget;
    bool m_animating = false;
    LARGE_INTEGER m_freq{}, m_last{};

    bool m_hovered = false, m_tracking = false, m_openedOnPress = false;
    int m_hoverBtn = -1;
    RECT m_lastRgn{};
    bool m_clockOn = false, m_trimPending = false;

    bool m_osdActive = false, m_osdMuted = false;
    bool m_activityActive = false;
    IslandActivity m_activity;
    struct LiveItem {
        IslandActivity act;
        ULONGLONG updated = 0;
    };
    std::vector<LiveItem> m_lives;  // ongoing live activities, newest last
    int m_liveSel = -1;             // which one the resting ring shows (-1: the newest); the wheel steps through them
    const IslandActivity& LiveShown() const {
        const int n = static_cast<int>(m_lives.size());
        return m_lives[static_cast<size_t>(m_liveSel < 0 || m_liveSel >= n ? n - 1 : m_liveSel)].act;
    }
    ComPtr<ID2D1Bitmap1> m_activityBmp;
    int m_battery = 100;
    bool m_charging = false;
    int m_cpuBand = 0;  // 0 calm, 1 busy, 2 hot
    OsdKind m_osdKind = OsdKind::Volume;
    float m_osdValue = 0.f;

    MediaInfo m_media;
    int m_appVolPct = -1;
    // music card: the progress bar can be dragged (seek) and a speaker button picks the output
    D2D1_RECT_F m_seekRc{}, m_outRc{};  // last drawn (DIP); empty when not on screen
    bool m_seeking = false, m_hoverSeek = false, m_hoverOut = false;
    float m_seekFrac = 0.f;
    bool InRect(const D2D1_RECT_F& r, float x, float y) const {
        return r.right > r.left && x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    }
    int m_cardVolPct = -1;  // the music app's own volume, read shortly after the card opens (-1 unknown)
    bool m_focusTint = false;  // Focus is on: an amber edge
    std::wstring m_nextTitle;
    ULONGLONG m_nextStart = 0;  // FILETIME (UTC, 100 ns)
    bool NextSoon(int* minutes = nullptr) const;  // a meeting within the hour (Smart resting content)
    // the deliberate open: the width leads, the height follows a beat later, then the content fades in
    ULONGLONG m_holdH = 0, m_holdContent = 0;  // GetTickCount64 deadlines
    float m_hPending = -1.f;
    int m_contentPending = -1;  // wheel over the music card: the music app's own volume, shown for a moment
    std::vector<IslandActivity> m_held;  // cards waiting for a pause in typing (quiet mode)
    ULONGLONG m_heldSince = 0;
    // synced lyrics (lrclib.net): the line under the play head shows in the notch
    std::vector<LyricLine> m_lyrics;
    std::wstring m_lyricsKey;
    int m_lyricIdx = -1;
    Spring m_lyricA;  // the current line fades in when it changes
    int LyricIndex() const;
    const std::wstring* CurrentLyric() const;
    void ScheduleLyric();
    uint32_t m_artId = 0;
    UINT m_artPx = 0;
    float m_artTint[3]{};
    bool m_hasTint = false;
    ComPtr<IWICImagingFactory> m_wic;
    ComPtr<IWICBitmap> m_artWic;
    ComPtr<ID2D1BitmapBrush1> m_artBrush;

    wchar_t m_time[32]{}, m_date[64]{}, m_stats[96]{};

    struct Resources {
        UINT generation = 0xFFFFFFFF;
        bool dirty = true;
        ComPtr<ID2D1SolidColorBrush> solid;
        ComPtr<ID2D1LinearGradientBrush> body, gloss, rim;
        ComPtr<ID2D1RadialGradientBrush> spec;
        ComPtr<ID2D1StrokeStyle> dash;
    } m_res;

    ComPtr<IDWriteTextFormat> m_fmtTime, m_fmtLabelR, m_fmtBig, m_fmtDate, m_fmtSmall;
    ComPtr<IDWriteTextFormat> m_fmtTitle, m_fmtArtist, m_fmtPeekTitle, m_fmtPeekArtist;
    ComPtr<IDWriteTextFormat> m_fmtTimeL, m_fmtTimeR, m_fmtPercent, m_fmtOsdLabel, m_fmtIcon, m_fmtIconBig, m_fmtShelfName, m_fmtClip, m_fmtIconSmall;
};
