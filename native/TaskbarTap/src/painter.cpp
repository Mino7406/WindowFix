#include "painter.h"

#include <vector>

using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Media;
using namespace winrt::Windows::UI::Xaml::Media::Animation;
using winrt::Windows::UI::Core::CoreDispatcherPriority;
using winrt::Windows::UI::Xaml::Shapes::Shape;

namespace wf
{
    namespace
    {
        winrt::Windows::UI::Color ColorOf(uint32_t argb)
        {
            return {static_cast<uint8_t>(argb >> 24), static_cast<uint8_t>(argb >> 16), static_cast<uint8_t>(argb >> 8),
                static_cast<uint8_t>(argb)};
        }

        void Tint(const Brush& brush, const BrushPlan& plan)
        {
            if (plan.kind == BrushKind::Solid)
            {
                brush.as<SolidColorBrush>().Color(ColorOf(plan.argb));
                return;
            }
            const auto acrylic = brush.as<AcrylicBrush>();
            acrylic.TintColor(ColorOf(plan.argb | 0xFF000000));
            acrylic.TintOpacity((plan.argb >> 24) / 255.0);
            acrylic.FallbackColor(ColorOf(plan.argb));
        }

        Brush MakeBrush(const BrushPlan& plan)
        {
            Brush brush{nullptr};
            if (plan.kind == BrushKind::Solid)
                brush = SolidColorBrush();
            else
            {
                AcrylicBrush acrylic;
                acrylic.BackgroundSource(AcrylicBackgroundSource::Backdrop);
                brush = acrylic;
            }
            Tint(brush, plan);
            return brush;
        }

        Storyboard MakeOverlay(const Shape& shape, const Brush& brush)
        {
            DiscreteObjectKeyFrame frame;
            frame.KeyTime(KeyTimeHelper::FromTimeSpan({}));
            frame.Value(brush);
            ObjectAnimationUsingKeyFrames animation;
            animation.KeyFrames().Append(frame);
            Storyboard::SetTarget(animation, shape);
            Storyboard::SetTargetProperty(animation, L"Fill");
            Storyboard overlay;
            overlay.FillBehavior(FillBehavior::HoldEnd);
            overlay.Children().Append(animation);
            return overlay;
        }

        // Other surfaces of Explorer (flyouts, previews) use the same element names.
        bool IsInsideTaskbarFrame(const Shape& shape)
        {
            for (DependencyObject at = VisualTreeHelper::GetParent(shape); at; at = VisualTreeHelper::GetParent(at))
                if (winrt::get_class_name(at) == L"Taskbar.TaskbarFrame")
                    return true;
            return false;
        }
    }

    ServerState Painter::State()
    {
        if (backgrounds_ > 0)
            return ServerState::Ready;
        return watchFailed_ ? ServerState::Failed : ServerState::Starting;
    }

    void Painter::Want(const std::optional<WfTaskbarAppearance>& look)
    {
        std::vector<UiThread*> threads;
        {
            const std::scoped_lock hold(lock_);
            wanted_ = look;
            ++request_;
            for (const auto& [id, thread] : threads_)
                threads.push_back(thread.get());
        }
        for (UiThread* thread : threads)
            QueueRefresh(*thread);
    }

    void Painter::QueueRefresh(UiThread& thread)
    {
        winrt::Windows::UI::Core::CoreDispatcher dispatcher{nullptr};
        {
            const std::scoped_lock hold(lock_);
            if (thread.refreshQueued)
                return; // that refresh will read the newest look
            thread.refreshQueued = true;
            dispatcher = thread.dispatcher;
        }
        try
        {
            [[maybe_unused]] const auto queued = dispatcher.RunAsync(CoreDispatcherPriority::Normal, [this, &thread] {
                try
                {
                    Refresh(thread);
                }
                catch (...)
                {
                }
            });
        }
        catch (...)
        {
            const std::scoped_lock hold(lock_);
            thread.refreshQueued = false; // the UI thread is shutting down
        }
    }

    void Painter::Refresh(UiThread& thread)
    {
        std::optional<WfTaskbarAppearance> wanted;
        uint64_t request = 0;
        {
            const std::scoped_lock hold(lock_);
            thread.refreshQueued = false;
            wanted = wanted_;
            request = request_;
        }
        for (auto at = thread.pieces.begin(); at != thread.pieces.end();)
        {
            Piece& piece = at->second;
            try
            {
                if (piece.removed)
                    Unpaint(piece);
                else if (piece.onTaskbar)
                    Paint(thread, at->first, piece, PlanBrush(piece.part, wanted), request);
            }
            catch (...)
            {
                // One broken shape must not keep the others from changing.
            }
            at = piece.removed ? thread.pieces.erase(at) : std::next(at);
        }
    }

    Painter::UiThread* Painter::CurrentThread()
    {
        const std::scoped_lock hold(lock_);
        const auto found = threads_.find(GetCurrentThreadId());
        return found == threads_.end() ? nullptr : found->second.get();
    }

    void Painter::ShapeAdded(uint64_t handle, Part part, const Shape& shape)
    {
        UiThread* thread = CurrentThread();
        const auto dispatcher = shape.Dispatcher();
        if (!dispatcher)
            return; // its UI thread is shutting down
        if (!thread || thread->dispatcher != dispatcher)
        {
            auto created = std::make_unique<UiThread>();
            created->dispatcher = dispatcher;
            thread = created.get();
            const std::scoped_lock hold(lock_);
            auto& slot = threads_[GetCurrentThreadId()];
            // Windows reuses thread ids. What an ended UI thread left behind can no longer be released safely.
            (void)slot.release();
            slot = std::move(created);
        }

        Piece& piece = thread->pieces[handle];
        piece.part = part;
        piece.shape = shape;
        piece.removed = false;
        if (shape.IsLoaded())
            ShapeLoaded(*thread, handle);
        else if (!piece.loaded)
            piece.loaded = shape.Loaded([this, thread, handle](auto&&, auto&&) {
                try
                {
                    ShapeLoaded(*thread, handle);
                }
                catch (...)
                {
                }
            });
    }

    void Painter::ShapeLoaded(UiThread& thread, uint64_t handle)
    {
        const auto found = thread.pieces.find(handle);
        if (found == thread.pieces.end() || found->second.removed)
            return;
        Piece& piece = found->second;
        if (piece.loaded)
            piece.shape.Loaded(std::exchange(piece.loaded, {}));
        if (piece.onTaskbar)
            return;
        if (!IsInsideTaskbarFrame(piece.shape))
        {
            thread.pieces.erase(found);
            return;
        }
        piece.onTaskbar = true;
        if (piece.part == Part::Background)
            ++backgrounds_;
        QueueRefresh(thread);
    }

    void Painter::ElementRemoved(uint64_t handle)
    {
        UiThread* thread = CurrentThread();
        if (!thread)
            return;
        const auto found = thread->pieces.find(handle);
        if (found == thread->pieces.end() || found->second.removed)
            return;
        // XAML is in the middle of taking the element out, so only make a note here.
        Piece& piece = found->second;
        piece.removed = true;
        if (std::exchange(piece.onTaskbar, false) && piece.part == Part::Background)
            --backgrounds_;
        QueueRefresh(*thread);
    }

    void Painter::FillChanged(UiThread& thread, uint64_t handle)
    {
        const auto found = thread.pieces.find(handle);
        if (found == thread.pieces.end() || !found->second.brush || found->second.shape.Fill() == found->second.brush)
            return;
        // Called from inside the property change, so the answer has to wait for the next turn.
        found->second.covered = true;
        QueueRefresh(thread);
    }

    // Windows sets the fill a few times when the theme changes. Whoever does it far more often is another tool that puts
    // its own fill back each time: let that one win instead of repainting Explorer for ever. The next request tries again.
    bool Painter::MayCoverAgain(Piece& piece)
    {
        constexpr int kMost = 20;
        constexpr ULONGLONG kWithinMs = 2000;
        if (piece.coveredAgain > kMost)
            return false;
        const ULONGLONG now = GetTickCount64();
        if (now - piece.coveringSince > kWithinMs)
        {
            piece.coveringSince = now;
            piece.coveredAgain = 0;
        }
        return ++piece.coveredAgain <= kMost;
    }

    void Painter::Paint(UiThread& thread, uint64_t handle, Piece& piece, const BrushPlan& plan, uint64_t request)
    {
        if (std::exchange(piece.request, request) != request)
        {
            piece.coveredAgain = 0;
            piece.covered = true; // look below whether something lies on top
        }
        if (plan.kind == BrushKind::Original)
        {
            Unpaint(piece);
            return;
        }
        if (piece.brush && piece.plan.kind == plan.kind)
        {
            if (piece.plan != plan)
                Tint(piece.brush, plan);
            piece.plan = plan;
            if (std::exchange(piece.covered, false) && piece.shape.Fill() != piece.brush && MayCoverAgain(piece))
            {
                piece.overlay.Stop();
                piece.overlay.Begin();
            }
            return;
        }

        Unpaint(piece);
        const Brush brush = MakeBrush(plan);
        piece.overlay = MakeOverlay(piece.shape, brush);
        piece.brush = brush;
        piece.plan = plan;
        piece.fillWatch = piece.shape.RegisterPropertyChangedCallback(Shape::FillProperty(),
            [this, &thread, handle](auto&&, auto&&) {
                try
                {
                    FillChanged(thread, handle);
                }
                catch (...)
                {
                }
            });
        piece.overlay.Begin();
    }

    void Painter::Unpaint(Piece& piece)
    {
        if (piece.loaded)
            piece.shape.Loaded(std::exchange(piece.loaded, {}));
        if (piece.fillWatch)
            piece.shape.UnregisterPropertyChangedCallback(Shape::FillProperty(), std::exchange(piece.fillWatch, 0));
        const Storyboard overlay = std::exchange(piece.overlay, nullptr);
        piece.brush = nullptr;
        piece.plan = {};
        piece.covered = false;
        if (overlay)
            overlay.Stop();
    }
}
