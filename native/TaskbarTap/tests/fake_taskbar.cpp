// Stand-in for explorer.exe: taskbars drawn in XAML islands with the element names of the real one.
//   --no-taskbar      start the XAML runtime but show no taskbar
//   --late <ms>       start XAML and the first taskbar only after this long
#include "fake_taskbar.h"

#undef GetCurrentTime

#include <unknwn.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Markup.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace winrt;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Xaml::Hosting;
using namespace winrt::Windows::UI::Xaml::Media;
using XamlRectangle = winrt::Windows::UI::Xaml::Shapes::Rectangle; // plain Rectangle is a GDI function

namespace
{
    // The real one is a XAML control of Explorer; only its class name matters to the DLL.
    struct TaskbarFrame : GridT<TaskbarFrame>
    {
        hstring GetRuntimeClassName() const { return L"Taskbar.TaskbarFrame"; }
    };

    constexpr wchar_t kFrameContent[] = LR"(
<Grid xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml">
  <Grid.Resources>
    <ResourceDictionary>
      <ResourceDictionary.ThemeDictionaries>
        <ResourceDictionary x:Key="Light"><SolidColorBrush x:Key="FakeTaskbarFill" Color="#FF112233"/></ResourceDictionary>
        <ResourceDictionary x:Key="Dark"><SolidColorBrush x:Key="FakeTaskbarFill" Color="#FF445566"/></ResourceDictionary>
      </ResourceDictionary.ThemeDictionaries>
    </ResourceDictionary>
  </Grid.Resources>
  <Grid x:Name="BackgroundControl">
    <Rectangle x:Name="BackgroundFill" Fill="{ThemeResource FakeTaskbarFill}"/>
    <Rectangle x:Name="BackgroundStroke" Height="1" VerticalAlignment="Top" Fill="#FF778899"/>
  </Grid>
  <TextBlock x:Name="Clock" Text="12:00" HorizontalAlignment="Right"/>
</Grid>)";

    constexpr wchar_t kOutside[] = LR"(
<StackPanel xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
            HorizontalAlignment="Right">
  <Rectangle x:Name="BackgroundFill" Width="8" Height="8" Fill="#FFABCDEF"/>
  <Grid x:Name="Churn"/>
</StackPanel>)";

    struct Taskbar
    {
        DesktopWindowXamlSource source{nullptr};
        Grid root{nullptr};
        XamlRectangle shapes[3]{nullptr, nullptr, nullptr};
        Grid churn{nullptr};
        LRESULT guarded = 0;
        Brush foundByTool[2]{nullptr, nullptr};
        Brush original{nullptr}; // set while the Fill is watched
        LRESULT changes = 0;
        LRESULT originalsShown = 0;
    };

    std::vector<weak_ref<XamlRectangle>> removedShapes; // of taskbars on the main UI thread
    DWORD mainThread = 0;

    HWND trayWindow = nullptr;
    HWND firstTaskbar = nullptr;

    uint32_t Pack(winrt::Windows::UI::Color c)
    {
        return (static_cast<uint32_t>(c.A) << 24) | (static_cast<uint32_t>(c.R) << 16) |
               (static_cast<uint32_t>(c.G) << 8) | c.B;
    }

    SolidColorBrush Solid(uint32_t argb)
    {
        return SolidColorBrush(winrt::Windows::UI::Color{static_cast<uint8_t>(argb >> 24),
            static_cast<uint8_t>(argb >> 16), static_cast<uint8_t>(argb >> 8), static_cast<uint8_t>(argb)});
    }

    LRESULT Describe(Brush const& brush)
    {
        if (!brush)
            return fake::Brush(fake::kNothing, 0);
        if (auto solid = brush.try_as<SolidColorBrush>())
            return fake::Brush(fake::kSolid, Pack(solid.Color()));
        if (auto acrylic = brush.try_as<AcrylicBrush>())
        {
            const auto alpha = static_cast<uint32_t>(std::lround(acrylic.TintOpacity() * 255));
            const auto luminosity = acrylic.TintLuminosityOpacity();
            const bool blur = luminosity && std::lround(luminosity.Value() * 255) == static_cast<long>(alpha);
            return fake::Brush(blur ? fake::kBlur : fake::kAcrylic, (alpha << 24) | (Pack(acrylic.TintColor()) & 0xFFFFFF));
        }
        return fake::Brush(fake::kOther, 0);
    }

    // From now on the Fill is put back whenever it changes.
    void Guard(Taskbar* taskbar, Brush const& brush)
    {
        taskbar->shapes[0].RegisterPropertyChangedCallback(winrt::Windows::UI::Xaml::Shapes::Shape::FillProperty(),
            [taskbar, brush](DependencyObject const& sender, DependencyProperty const&) {
                const auto shape = sender.as<winrt::Windows::UI::Xaml::Shapes::Shape>();
                if (shape.Fill() == brush)
                    return;
                ++taskbar->guarded;
                shape.Fill(brush);
            });
        taskbar->shapes[0].Fill(brush);
    }

    LRESULT CALLBACK TaskbarProc(HWND window, UINT message, WPARAM w, LPARAM l)
    {
        auto* taskbar = reinterpret_cast<Taskbar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!taskbar)
            return DefWindowProcW(window, message, w, l);
        switch (message)
        {
        case fake::kIsLoaded:
            return taskbar->shapes[0].IsLoaded() ? 1 : 0;
        case fake::kQueryBrush:
            return Describe(taskbar->shapes[w].Fill());
        case fake::kQueryFallback:
            return Pack(taskbar->shapes[0].Fill().as<AcrylicBrush>().FallbackColor());
        case fake::kSetFill:
            taskbar->shapes[0].Fill(Solid(static_cast<uint32_t>(l)));
            return 0;
        case fake::kGuardFill:
            Guard(taskbar, Solid(static_cast<uint32_t>(l)));
            return 0;
        case fake::kGuardCount:
            return taskbar->guarded;
        case fake::kToolStart:
            for (const auto part : {fake::kFill, fake::kTopLine})
            {
                taskbar->foundByTool[part] = taskbar->shapes[part].Fill();
                taskbar->shapes[part].Fill(Solid(static_cast<uint32_t>(l)));
            }
            return 0;
        case fake::kToolStop:
            for (const auto part : {fake::kFill, fake::kTopLine})
                taskbar->shapes[part].Fill(taskbar->foundByTool[part]);
            if (w)
                Guard(taskbar, taskbar->foundByTool[fake::kFill]);
            return 0;
        case fake::kWatchFill:
            if (!taskbar->original)
            {
                taskbar->original = Solid(fake::kLightFill);
                taskbar->shapes[0].RegisterPropertyChangedCallback(winrt::Windows::UI::Xaml::Shapes::Shape::FillProperty(),
                    [taskbar](DependencyObject const& sender, DependencyProperty const&) {
                        ++taskbar->changes;
                        if (Describe(sender.as<winrt::Windows::UI::Xaml::Shapes::Shape>().Fill()) == Describe(taskbar->original))
                            ++taskbar->originalsShown;
                    });
            }
            taskbar->changes = taskbar->originalsShown = 0;
            return 0;
        case fake::kFillChanges:
            return taskbar->changes;
        case fake::kOriginalsShown:
            return taskbar->originalsShown;
        case fake::kSetTheme:
            taskbar->root.RequestedTheme(w ? ElementTheme::Light : ElementTheme::Dark);
            return 0;
        case fake::kRemove:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            if (GetCurrentThreadId() == mainThread)
            {
                removedShapes.push_back(make_weak(taskbar->shapes[fake::kFill]));
                removedShapes.push_back(make_weak(taskbar->shapes[fake::kTopLine]));
            }
            taskbar->source.Close();
            delete taskbar;
            DestroyWindow(window);
            if (w)
                PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(window, message, w, l);
        }
    }

    HWND CreateTaskbarWindow(const wchar_t* className = fake::kTaskbarClass)
    {
        return CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, className, L"", WS_POPUP,
            GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), 320, 8, nullptr, nullptr,
            GetModuleHandleW(nullptr), nullptr);
    }

    void FillTaskbar(HWND window, bool withFrame)
    {
        auto taskbar = std::make_unique<Taskbar>();
        taskbar->source = DesktopWindowXamlSource();
        const auto native = taskbar->source.as<IDesktopWindowXamlSourceNative>();
        check_hresult(native->AttachToWindow(window));
        HWND island = nullptr;
        check_hresult(native->get_WindowHandle(&island));
        SetWindowPos(island, nullptr, 0, 0, 320, 8, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);

        taskbar->root = Grid();
        taskbar->root.RequestedTheme(ElementTheme::Light);
        if (withFrame)
        {
            const auto content = Markup::XamlReader::Load(kFrameContent).as<Grid>();
            taskbar->shapes[fake::kFill] = content.FindName(L"BackgroundFill").as<XamlRectangle>();
            taskbar->shapes[fake::kTopLine] = content.FindName(L"BackgroundStroke").as<XamlRectangle>();
            const auto frame = make<TaskbarFrame>().as<Grid>();
            frame.Children().Append(content);
            taskbar->root.Children().Append(frame);
        }
        const auto outside = Markup::XamlReader::Load(kOutside).as<StackPanel>();
        taskbar->shapes[fake::kDecoy] = outside.FindName(L"BackgroundFill").as<XamlRectangle>();
        if (!withFrame)
            taskbar->shapes[fake::kFill] = taskbar->shapes[fake::kDecoy];
        taskbar->churn = outside.FindName(L"Churn").as<Grid>();
        taskbar->root.Children().Append(outside);
        taskbar->source.Content(taskbar->root);

        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(taskbar.release()));
        ShowWindow(window, SW_SHOWNOACTIVATE);
    }

    HWND CreateTaskbar(bool withFrame)
    {
        const HWND window = CreateTaskbarWindow();
        FillTaskbar(window, withFrame);
        return window;
    }

    void Pump()
    {
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    // Adds and removes named elements, a few hundred per turn so the UI thread stays responsive.
    void Churn(size_t remaining)
    {
        auto* taskbar = reinterpret_cast<Taskbar*>(GetWindowLongPtrW(firstTaskbar, GWLP_USERDATA));
        static const std::wstring padding(1000, L'x');
        static uint64_t next = 0;
        const auto children = taskbar->churn.Children();
        for (int i = 0; i < 200 && remaining > 0; ++i, --remaining)
        {
            Border element;
            element.Name(hstring(padding + std::to_wstring(next++)));
            children.Append(element);
            children.RemoveAt(children.Size() - 1);
        }
        if (remaining > 0)
            PostMessageW(trayWindow, fake::kChurn, remaining, 0);
        else
            SetPropW(trayWindow, fake::kChurnDone,
                reinterpret_cast<HANDLE>(reinterpret_cast<uintptr_t>(GetPropW(trayWindow, fake::kChurnDone)) + 1));
    }

    LRESULT CALLBACK TrayProc(HWND window, UINT message, WPARAM w, LPARAM l)
    {
        switch (message)
        {
        case fake::kAddTaskbar:
            if (w == 0)
                CreateTaskbar(true);
            else if (w == 2)
                SetTimer(CreateTaskbarWindow(), 1, fake::kEmptyMs, [](HWND empty, UINT, UINT_PTR timer, DWORD) {
                    KillTimer(empty, timer);
                    FillTaskbar(empty, true);
                });
            else if (w == 3)
                FillTaskbar(CreateTaskbarWindow(fake::kOddClass), true);
            else
                std::thread([] {
                    init_apartment(apartment_type::single_threaded);
                    const auto manager = WindowsXamlManager::InitializeForCurrentThread();
                    CreateTaskbar(true);
                    Pump();
                    manager.Close();
                }).detach();
            return 0;
        case fake::kHang:
            Sleep(static_cast<DWORD>(w));
            return 0;
        case fake::kChurn:
            Churn(w);
            return 0;
        case fake::kRemovedAlive:
            return std::count_if(removedShapes.begin(), removedShapes.end(), [](auto const& shape) { return shape.get() != nullptr; });
        default:
            return DefWindowProcW(window, message, w, l);
        }
    }

    void Register(const wchar_t* name, WNDPROC proc)
    {
        WNDCLASSW definition{};
        definition.lpfnWndProc = proc;
        definition.hInstance = GetModuleHandleW(nullptr);
        definition.lpszClassName = name;
        RegisterClassW(&definition);
    }
}

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int)
{
    bool withFrame = true;
    DWORD late = 0;
    for (int i = 1; i < __argc; ++i)
    {
        const std::wstring option = __wargv[i];
        if (option == L"--no-taskbar")
            withFrame = false;
        else if (option == L"--late" && i + 1 < __argc)
            late = std::wcstoul(__wargv[++i], nullptr, 10);
    }

    mainThread = GetCurrentThreadId();
    init_apartment(apartment_type::single_threaded);
    Register(fake::kTrayClass, TrayProc);
    Register(fake::kTaskbarClass, TaskbarProc);
    Register(fake::kOddClass, TaskbarProc);
    trayWindow = CreateWindowExW(WS_EX_TOOLWINDOW, fake::kTrayClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    Sleep(late);
    const auto manager = WindowsXamlManager::InitializeForCurrentThread();
    firstTaskbar = CreateTaskbar(withFrame);
    Pump();
    return 0;
}
