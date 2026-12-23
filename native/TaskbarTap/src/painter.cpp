#include "painter.h"

#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

#include <algorithm>
#include <string_view>

using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Hosting;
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
            const double strength = (plan.argb >> 24) / 255.0;
            acrylic.TintColor(ColorOf(plan.argb | 0xFF000000));
            acrylic.TintOpacity(strength);
            // The tint alone only changes the hue, so black would do nothing. This part makes it darker or brighter. Left
            // alone, as for glass, Windows picks a value that also evens out the background.
            if (plan.kind == BrushKind::Blur)
                acrylic.TintLuminosityOpacity(strength);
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

        // The property's own value, whether or not our overlay is on.
        Brush Underneath(const Shape& shape)
        {
            return shape.GetAnimationBaseValue(Shape::FillProperty()).try_as<Brush>();
        }

        // TranslucentTB's part inside Explorer. It stays loaded when the program ends.
        bool OtherToolCame() { return GetModuleHandleW(L"ExplorerTAP.dll") != nullptr; }

        // Other surfaces of Explorer (flyouts, previews) use the same element names.
        bool IsInsideTaskbarFrame(const Shape& shape)
        {
            for (DependencyObject at = VisualTreeHelper::GetParent(shape); at; at = VisualTreeHelper::GetParent(at))
                if (winrt::get_class_name(at) == L"Taskbar.TaskbarFrame")
                    return true;
            return false;
        }

        // A taskbar window of this Explorer. Its content need not be there yet.
        bool IsTaskbar(HWND window)
        {
            DWORD pid = 0;
            wchar_t name[64]{};
            GetWindowThreadProcessId(window, &pid);
            if (pid != GetCurrentProcessId() || !GetClassNameW(window, name, ARRAYSIZE(name)))
                return false;
            // Shell_TrayWnd on the main monitor, Shell_SecondaryTrayWnd on the others.
            return std::wstring_view(name).ends_with(L"TrayWnd");
        }

        // On taskbar windows whose background is known. Goes away with the window.
        constexpr wchar_t kFound[] = L"WindowFixTaskbar.Found";
    }

    ServerState Painter::State()
    {
        if (backgrounds_ > 0)
            return ServerState::Ready;
        return watchFailed_ ? ServerState::Failed : ServerState::Starting;
    }

    void Painter::SetAll(const Looks::Look& look)
    {
        {
            const std::scoped_lock hold(lock_);
            if (!looks_.SetAll(look))
                return;
        }
        QueueRefreshes();
    }

    Reply Painter::ApplyTo(HWND taskbar, const WfTaskbarAppearance& look)
    {
        if (!IsTaskbar(taskbar))
            return Reply::NoSuchTaskbar;
        bool changed = false;
        {
            const std::scoped_lock hold(lock_);
            changed = looks_.SetOne(taskbar, look);
        }
        // A stray background might be the one of this taskbar. The refresh looks for its window again.
        const bool unsure = strays_ > 0 && !GetPropW(taskbar, kFound);
        if (changed || unsure)
            QueueRefreshes();
        return unsure ? Reply::Failed : Reply::Done;
    }

    void Painter::QueueRefreshes()
    {
        std::vector<UiThread*> threads;
        {
            const std::scoped_lock hold(lock_);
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
                return; // that refresh will read the newest looks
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
        Looks looks;
        {
            const std::scoped_lock hold(lock_);
            thread.refreshQueued = false;
            looks = looks_;
        }
        for (auto at = thread.pieces.begin(); at != thread.pieces.end();)
        {
            Piece& piece = at->second;
            try
            {
                if (piece.removed)
                    Forget(piece);
                else if (piece.onTaskbar)
                {
                    if (!piece.taskbar)
                        FindTaskbar(piece);
                    Paint(thread, at->first, piece, PlanBrush(piece.part, looks.For(piece.taskbar)));
                }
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

    void Painter::SourceAdded(const DesktopWindowXamlSource& source)
    {
        Sources sources;
        {
            const std::scoped_lock hold(lock_);
            sources = sources_[GetCurrentThreadId()];
        }
        std::erase_if(sources, [&](const auto& known) {
            const DesktopWindowXamlSource alive = known.get();
            return !alive || alive == source; // reported again to a second connection
        });
        sources.push_back(source);
        const std::scoped_lock hold(lock_);
        sources_[GetCurrentThreadId()].swap(sources);
    }

    HWND Painter::TaskbarOf(const Shape& shape)
    {
        Sources sources;
        {
            const std::scoped_lock hold(lock_);
            sources = sources_[GetCurrentThreadId()];
        }
        const XamlRoot root = shape.XamlRoot();
        if (!root)
            return nullptr;
        for (const auto& known : sources)
        {
            try
            {
                const DesktopWindowXamlSource source = known.get();
                const UIElement content = source ? source.Content() : nullptr;
                if (!content || content.XamlRoot() != root)
                    continue;
                HWND island = nullptr;
                winrt::check_hresult(source.as<IDesktopWindowXamlSourceNative>()->get_WindowHandle(&island));
                const HWND window = GetAncestor(island, GA_ROOT);
                return IsTaskbar(window) ? window : nullptr;
            }
            catch (...)
            {
                // A closed one must not hide the right one.
            }
        }
        return nullptr;
    }

    // For a piece that is on a taskbar but does not know on which.
    void Painter::FindTaskbar(Piece& piece)
    {
        try
        {
            piece.taskbar = TaskbarOf(piece.shape);
        }
        catch (...)
        {
            // It can still have the look for all.
        }
        if (piece.part != Part::Background)
            return;
        if (piece.taskbar)
            SetPropW(piece.taskbar, kFound, reinterpret_cast<HANDLE>(1));
        const bool stray = !piece.taskbar;
        if (std::exchange(piece.stray, stray) != stray)
            strays_ += stray ? 1 : -1;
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
        if (std::exchange(piece.stray, false))
            --strays_;
        QueueRefresh(*thread);
    }

    void Painter::FillChanged(UiThread& thread, uint64_t handle)
    {
        const auto found = thread.pieces.find(handle);
        if (found == thread.pieces.end())
            return;
        const Piece& piece = found->second;
        const Brush fill = piece.shape.Fill();
        // Without a look, all that matters is one of our old brushes coming back.
        if (piece.brush ? fill == piece.brush : !IsOurs(thread, fill))
            return;
        // Called from inside the property change, so the answer has to wait for the next turn.
        found->second.covered = true;
        QueueRefresh(thread);
    }

    // Windows sets the fill a few times when the theme changes. Whoever does it far more often is another tool that puts
    // its own fill back each time: let that one win instead of repainting Explorer for ever. The next look tries again.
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

    void Painter::Paint(UiThread& thread, uint64_t handle, Piece& piece, const BrushPlan& plan)
    {
        if (plan.kind == BrushKind::Original)
        {
            Unpaint(thread, piece);
            return;
        }
        // Once another tool is there, what lies under our look may be its brush. Without our look on, that tool has ended.
        const bool otherToolCame = OtherToolCame();
        // XAML gives the value the colours of a new theme only while nothing lies on it. No frame is drawn in between.
        const bool lift = std::exchange(piece.themeChanged, false) && piece.overlay && !otherToolCame;
        if (lift)
            piece.overlay.Stop();
        const Brush below = Underneath(piece.shape);
        if (!IsOurs(thread, below) && (!piece.overlay || !otherToolCame))
            piece.original = below;
        if (lift)
            Cover(piece, piece.brush);

        const bool changed = piece.plan != plan;
        if (changed)
            piece.coveredAgain = 0;

        if (piece.plan.kind != plan.kind)
            Cover(piece, NewBrush(thread, plan));
        else
        {
            if (changed)
                Tint(piece.brush, plan);
            // Something else may lie on top: either it was reported, or an earlier look gave in to it.
            const bool covered = std::exchange(piece.covered, false) || changed;
            if (covered && piece.shape.Fill() != piece.brush && MayCoverAgain(piece))
                Cover(piece, piece.brush);
        }
        piece.plan = plan;

        if (!piece.themeWatch)
            piece.themeWatch = piece.shape.ActualThemeChanged([this, &thread, handle](auto&&, auto&&) {
                try
                {
                    const auto found = thread.pieces.find(handle);
                    if (found == thread.pieces.end())
                        return;
                    found->second.themeChanged = true;
                    QueueRefresh(thread);
                }
                catch (...)
                {
                }
            });
        if (!piece.fillWatch)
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
    }

    Brush Painter::NewBrush(UiThread& thread, const BrushPlan& plan)
    {
        const Brush brush = MakeBrush(plan);
        std::erase_if(thread.brushes, [](const auto& known) { return !known.get(); });
        thread.brushes.push_back(brush);
        return brush;
    }

    bool Painter::IsOurs(const UiThread& thread, const Brush& brush)
    {
        return brush && std::ranges::any_of(thread.brushes, [&](const auto& known) { return known.get() == brush; });
    }

    // The new overlay takes the property over from the old one, which can then be stopped without uncovering the
    // original, not even for a frame.
    void Painter::Cover(Piece& piece, const Brush& brush)
    {
        const Storyboard overlay = MakeOverlay(piece.shape, brush);
        overlay.Begin();
        const Storyboard before = std::exchange(piece.overlay, overlay);
        piece.brush = brush;
        piece.covered = false;
        if (before)
            before.Stop();
    }

    void Painter::Unpaint(const UiThread& thread, Piece& piece)
    {
        const bool oursBelow = IsOurs(thread, Underneath(piece.shape));
        const Storyboard overlay = std::exchange(piece.overlay, nullptr);
        piece.brush = nullptr;
        piece.plan = {};
        piece.covered = false;
        if (overlay)
        {
            piece.coveredAgain = 0;
            overlay.Stop();
        }
        if (!oursBelow || !MayCoverAgain(piece))
            return;
        if (piece.original)
            piece.shape.Fill(piece.original);
        else
            piece.shape.ClearValue(Shape::FillProperty());
    }

    // For an element that left the tree.
    void Painter::Forget(Piece& piece)
    {
        if (piece.loaded)
            piece.shape.Loaded(std::exchange(piece.loaded, {}));
        if (piece.fillWatch)
            piece.shape.UnregisterPropertyChangedCallback(Shape::FillProperty(), std::exchange(piece.fillWatch, 0));
        if (piece.themeWatch)
            piece.shape.ActualThemeChanged(std::exchange(piece.themeWatch, {}));
        piece.brush = nullptr;
        if (const Storyboard overlay = std::exchange(piece.overlay, nullptr))
            overlay.Stop();
    }
}
