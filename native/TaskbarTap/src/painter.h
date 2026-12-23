// Runs inside Explorer: knows the taskbar shapes and which look they should have.
#pragma once

#include "brush_plan.h"
#include "server.h"
#include "xaml.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace wf
{
    // Each shape belongs to the UI thread that created it and is only touched there. The wanted look is shared.
    //
    // Windows' own brush is never overwritten. Ours is laid over it as an animation that has already ended and holds its
    // value, which XAML ranks above the property's own value. Whatever Windows sets meanwhile (theme change, accent
    // colour) lands underneath, and stopping the animation shows the current original again.
    class Painter final : public TaskbarSink
    {
    public:
        // Server thread. These only post work to the UI threads.
        ServerState State() override;
        void Apply(const WfTaskbarAppearance& look) override { Want(look); }
        Reply ApplyTo(HWND, const WfTaskbarAppearance&) override { return Reply::Failed; }
        void Restore() override { Want(std::nullopt); }

        // UI thread that owns the element.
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
            bool removed = false;         // left the tree; cleaned up on the next refresh
            bool covered = false;         // the fill was set after us, so ours may have to go on top again
            uint64_t request = 0;         // the last one that was painted
            ULONGLONG coveringSince = 0;
            int coveredAgain = 0;         // times ours went on top again since then
            BrushPlan plan{};
            winrt::Windows::UI::Xaml::Media::Brush brush{nullptr};
            winrt::Windows::UI::Xaml::Media::Animation::Storyboard overlay{nullptr};
            int64_t fillWatch = 0;
        };

        struct UiThread
        {
            winrt::Windows::UI::Core::CoreDispatcher dispatcher{nullptr};
            bool refreshQueued = false;     // guarded by lock_
            std::map<uint64_t, Piece> pieces; // only touched on that thread
        };

        void Want(const std::optional<WfTaskbarAppearance>& look);
        void QueueRefresh(UiThread& thread);
        void Refresh(UiThread& thread);
        UiThread* CurrentThread();

        void ShapeLoaded(UiThread& thread, uint64_t handle);
        void FillChanged(UiThread& thread, uint64_t handle);
        void Paint(UiThread& thread, uint64_t handle, Piece& piece, const BrushPlan& plan, uint64_t request);
        static bool MayCoverAgain(Piece& piece);
        static void Unpaint(Piece& piece);

        std::mutex lock_;
        std::optional<WfTaskbarAppearance> wanted_;            // guarded by lock_
        uint64_t request_ = 0;                                 // counts the changes of wanted_; guarded by lock_
        std::map<DWORD, std::unique_ptr<UiThread>> threads_;   // guarded by lock_; never freed
        std::atomic<int> backgrounds_ = 0;
        std::atomic<bool> watchFailed_ = false;
    };
}
