// Runs inside Explorer: knows the taskbar shapes and which look they should have.
#pragma once

#include "brush_plan.h"
#include "looks.h"
#include "server.h"
#include "xaml.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace wf
{
    // Each shape belongs to the UI thread that created it and is only touched there. The wanted look is shared.
    //
    // Windows' own brush is never overwritten. Ours is laid over it as an animation that has already ended and holds its
    // value, which XAML ranks above the property's own value. Whatever Windows sets meanwhile (theme change, accent
    // colour) lands underneath, and stopping the animation shows the current original again.
    //
    // Another tool that starts meanwhile reads our brush as the original one and puts it underneath when it ends. That is
    // the one case where the property itself is set: back to what was there before.
    class Painter final : public TaskbarSink
    {
    public:
        // Server thread. These only post work to the UI threads.
        ServerState State() override;
        void Apply(const WfTaskbarAppearance& look) override { SetAll(look); }
        Reply ApplyTo(HWND taskbar, const WfTaskbarAppearance& look) override;
        void Restore() override { SetAll(std::nullopt); }

        // UI thread that owns the element. A taskbar window shows its XAML through a source, which is reported first.
        void SourceAdded(const winrt::Windows::UI::Xaml::Hosting::DesktopWindowXamlSource& source);
        void ShapeAdded(uint64_t handle, Part part, const winrt::Windows::UI::Xaml::Shapes::Shape& shape);
        void ElementRemoved(uint64_t handle);

        void WatchFailed(bool failed) { watchFailed_ = failed; }

    private:
        struct Piece
        {
            Part part{};
            winrt::Windows::UI::Xaml::Shapes::Shape shape{nullptr};
            winrt::event_token loaded{};  // set while waiting for the element to load
            bool onTaskbar = false;       // found inside a TaskbarFrame
            HWND taskbar = nullptr;       // the window that frame is in, null while unknown
            bool stray = false;           // a background whose taskbar was looked for in vain
            bool removed = false;         // left the tree; cleaned up on the next refresh
            bool covered = false;         // the fill was set after us, so ours may have to go on top again
            ULONGLONG coveringSince = 0;
            int coveredAgain = 0;         // times ours went on top again since then
            BrushPlan plan{};
            winrt::Windows::UI::Xaml::Media::Brush brush{nullptr};
            winrt::Windows::UI::Xaml::Media::Animation::Storyboard overlay{nullptr};
            int64_t fillWatch = 0;        // from the first look until the element is gone, also while no look is on
            winrt::event_token themeWatch{}; // as long as fillWatch: new colours underneath are not reported as a new fill
            bool themeChanged = false;    // since the last refresh
            winrt::Windows::UI::Xaml::Media::Brush original{nullptr}; // last seen underneath that was not ours
        };

        struct UiThread
        {
            winrt::Windows::UI::Core::CoreDispatcher dispatcher{nullptr};
            bool refreshQueued = false;     // guarded by lock_
            std::map<uint64_t, Piece> pieces; // only touched on that thread, like the brushes
            std::vector<winrt::weak_ref<winrt::Windows::UI::Xaml::Media::Brush>> brushes; // all of ours that still exist
        };

        using Sources = std::vector<winrt::weak_ref<winrt::Windows::UI::Xaml::Hosting::DesktopWindowXamlSource>>;

        void SetAll(const Looks::Look& look);
        void QueueRefreshes();
        void QueueRefresh(UiThread& thread);
        void Refresh(UiThread& thread);
        UiThread* CurrentThread();

        void ShapeLoaded(UiThread& thread, uint64_t handle);
        void FillChanged(UiThread& thread, uint64_t handle);
        void FindTaskbar(Piece& piece);
        HWND TaskbarOf(const winrt::Windows::UI::Xaml::Shapes::Shape& shape);
        void Paint(UiThread& thread, uint64_t handle, Piece& piece, const BrushPlan& plan);
        static winrt::Windows::UI::Xaml::Media::Brush NewBrush(UiThread& thread, const BrushPlan& plan);
        static bool IsOurs(const UiThread& thread, const winrt::Windows::UI::Xaml::Media::Brush& brush);
        static void Cover(Piece& piece, const winrt::Windows::UI::Xaml::Media::Brush& brush);
        static bool MayCoverAgain(Piece& piece);
        static void Unpaint(const UiThread& thread, Piece& piece);
        static void Forget(Piece& piece);

        std::mutex lock_;
        Looks looks_;                                        // guarded by lock_
        std::map<DWORD, Sources> sources_;                   // by UI thread; guarded by lock_, but only used outside it
        std::map<DWORD, std::unique_ptr<UiThread>> threads_; // guarded by lock_; never freed
        std::atomic<int> backgrounds_ = 0;
        std::atomic<bool> watchFailed_ = false;
        std::atomic<int> strays_ = 0;
    };
}
