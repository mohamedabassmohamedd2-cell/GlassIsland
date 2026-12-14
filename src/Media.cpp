#include "Media.h"
#include "Log.h"

#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include "BackgroundTasks.h"

using namespace winrt;
using namespace winrt::Windows::Media::Control;
using namespace winrt::Windows::Storage::Streams;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
using Session = GlobalSystemMediaTransportControlsSession;

namespace {
constexpr uint64_t kMaxThumbBytes = 4u * 1024u * 1024u;

// Run work on the Win32 thread pool (implicit MTA), never blocking the UI thread.
void RunOnPool(std::function<void()> fn) {
    auto* heap = new std::function<void()>(std::move(fn));
    const BOOL ok = TrySubmitThreadpoolCallback(
        [](PTP_CALLBACK_INSTANCE, void* ctx) {
            std::unique_ptr<std::function<void()>> f(static_cast<std::function<void()>*>(ctx));
            try {
                (*f)();
            } catch (...) {
            }
        },
        heap, nullptr);
    if (!ok) delete heap;
}
}  // namespace

struct MediaWatcher::Impl : std::enable_shared_from_this<MediaWatcher::Impl> {
    HWND hwnd = nullptr;
    UINT msg = 0;

    mutable std::mutex lock;  // guards info + session + tokens
    MediaInfo info;
    Manager mgr{nullptr};
    Session session{nullptr};
    event_token tokSession{}, tokProps{}, tokPlay{}, tokTime{};

    std::mutex refreshLock;  // one refresh at a time
    std::wstring thumbKey;
    std::shared_ptr<const std::vector<uint8_t>> thumb;
    uint32_t thumbId = 0;

    Session Current() const {
        std::lock_guard g(lock);
        return session;
    }

    void Unsubscribe() {  // lock held
        if (!session) return;
        try {
            session.MediaPropertiesChanged(tokProps);
            session.PlaybackInfoChanged(tokPlay);
            session.TimelinePropertiesChanged(tokTime);
        } catch (...) {
        }
    }

    void Attach() {
        Session s{nullptr};
        try {
            s = mgr.GetCurrentSession();
        } catch (...) {
        }
        {
            std::lock_guard g(lock);
            Unsubscribe();
            session = s;
            if (s) {
                std::weak_ptr<Impl> weak = weak_from_this();
                auto cb = [weak](auto&&, auto&&) {
                    if (auto self = weak.lock()) self->Refresh();
                };
                tokProps = s.MediaPropertiesChanged(cb);
                tokPlay = s.PlaybackInfoChanged(cb);
                tokTime = s.TimelinePropertiesChanged(cb);
            }
        }
        Refresh();
    }

    void Refresh() {
        std::lock_guard rg(refreshLock);
        MediaInfo m;
        if (Session s = Current()) {
            try {
                auto props = s.TryGetMediaPropertiesAsync().get();
                auto pb = s.GetPlaybackInfo();
                m.hasSession = true;
                m.playing = pb.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                if (auto c = pb.Controls()) {
                    m.canPrev = c.IsPreviousEnabled();
                    m.canNext = c.IsNextEnabled();
                    m.canSeek = c.IsPlaybackPositionEnabled();
                }
                m.title = props.Title();
                m.artist = props.Artist();
                m.source = s.SourceAppUserModelId();

                using secs = std::chrono::duration<double>;
                auto tl = s.GetTimelineProperties();
                m.duration = std::chrono::duration_cast<secs>(tl.EndTime() - tl.StartTime()).count();
                m.position = std::chrono::duration_cast<secs>(tl.Position() - tl.StartTime()).count();
                if (m.playing && m.duration > 0) {
                    const auto age = winrt::clock::now() - tl.LastUpdatedTime();
                    const double ageS = std::chrono::duration_cast<secs>(age).count();
                    if (ageS > 0 && ageS < 24 * 3600) m.position += ageS;
                }
                if (m.duration < 0) m.duration = 0;

                // Album art: fetch only when the track changes (or arrives late).
                const std::wstring key = m.title + L"\x1f" + m.artist;
                auto ref = props.Thumbnail();
                if (key != thumbKey || (!thumb && ref)) {
                    thumbKey = key;
                    thumb.reset();
                    ++thumbId;
                    if (ref) {
                        auto stream = ref.OpenReadAsync().get();
                        const auto size = static_cast<uint32_t>(std::min<uint64_t>(stream.Size(), kMaxThumbBytes));
                        if (size) {
                            Buffer buf(size);
                            auto read = stream.ReadAsync(buf, size, InputStreamOptions::None).get();
                            auto bytes = std::make_shared<std::vector<uint8_t>>(read.Length());
                            DataReader::FromBuffer(read).ReadBytes(*bytes);
                            thumb = std::move(bytes);
                        }
                    }
                }
                m.thumb = thumb;
                m.thumbId = thumbId;
            } catch (hresult_error const& e) {
                Log(L"Media refresh failed: 0x%08X", static_cast<unsigned>(e.code().value));
            } catch (...) {
            }
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        m.stampQpc = now.QuadPart;
        {
            std::lock_guard g(lock);
            info = std::move(m);
        }
        PostMessageW(hwnd, msg, 0, 0);
    }
};

MediaWatcher::MediaWatcher() : m_impl(std::make_shared<Impl>()) {}

MediaWatcher::~MediaWatcher() {
    std::lock_guard g(m_impl->lock);
    m_impl->Unsubscribe();
    try {
        if (m_impl->mgr) m_impl->mgr.CurrentSessionChanged(m_impl->tokSession);
    } catch (...) {
    }
}

void MediaWatcher::Start(HWND notify, UINT msg) {
    m_impl->hwnd = notify;
    m_impl->msg = msg;

    // Keep the multi-threaded apartment alive for WinRT callbacks for the app's lifetime.
    CO_MTA_USAGE_COOKIE cookie{};
    CoIncrementMTAUsage(&cookie);

    std::weak_ptr<Impl> weak = m_impl;
    BackgroundTasks::Start(L"media sessions", [weak] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try {
            Manager mgr = Manager::RequestAsync().get();
            if (auto self = weak.lock()) {
                {
                    std::lock_guard g(self->lock);
                    self->mgr = mgr;
                    self->tokSession = mgr.CurrentSessionChanged([weak](auto&&, auto&&) {
                        if (auto s = weak.lock()) s->Attach();
                    });
                }
                self->Attach();
            }
        } catch (hresult_error const& e) {
            Log(L"Media watcher unavailable: 0x%08X", static_cast<unsigned>(e.code().value));
        } catch (...) {
        }
        winrt::uninit_apartment();
    });
}

MediaInfo MediaWatcher::Get() const {
    std::lock_guard g(m_impl->lock);
    return m_impl->info;
}

void MediaWatcher::PlayPause() {
    std::weak_ptr<Impl> weak = m_impl;
    RunOnPool([weak] {
        if (auto self = weak.lock())
            if (Session s = self->Current()) s.TryTogglePlayPauseAsync().get();
    });
}

void MediaWatcher::Next() {
    std::weak_ptr<Impl> weak = m_impl;
    RunOnPool([weak] {
        if (auto self = weak.lock())
            if (Session s = self->Current()) s.TrySkipNextAsync().get();
    });
}

void MediaWatcher::Seek(double seconds) {
    {  // answer at once: the bar shouldn't spring back while the app catches up
        std::lock_guard g(m_impl->lock);
        m_impl->info.position = std::max(seconds, 0.0);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        m_impl->info.stampQpc = now.QuadPart;
    }
    std::weak_ptr<Impl> weak = m_impl;
    RunOnPool([weak, seconds] {
        if (auto self = weak.lock())
            if (Session s = self->Current()) {
                const auto start = s.GetTimelineProperties().StartTime();
                const auto target = start + std::chrono::duration_cast<winrt::Windows::Foundation::TimeSpan>(
                                                std::chrono::duration<double>(std::max(seconds, 0.0)));
                s.TryChangePlaybackPositionAsync(target.count()).get();
            }
    });
}

void MediaWatcher::Previous() {
    std::weak_ptr<Impl> weak = m_impl;
    RunOnPool([weak] {
        if (auto self = weak.lock())
            if (Session s = self->Current()) s.TrySkipPreviousAsync().get();
    });
}
