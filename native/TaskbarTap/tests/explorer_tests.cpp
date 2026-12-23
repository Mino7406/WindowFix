// Runs the DLL inside the real Explorer and looks at the real taskbar.
//
// This changes the desktop colour and the theme, and KILLS EXPLORER. It refuses to run anywhere but on a throw-away
// GitHub-hosted machine. Exit code: 0 passed, 1 failed, 2 not tested (no XAML taskbar here), 3 refused.
//   --effects    this machine was set up to show transparency effects, so blur and glass really have to blur
#include "helpers.h"
#include "injector.h"

#include <objidl.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <thread>
#include <utility>

namespace Gdiplus // its headers expect the min and max macros
{
    using std::max;
    using std::min;
}
#include <gdiplus.h>

using namespace helpers;

namespace
{
    constexpr uint32_t kGreen = 0xFF00FF00, kBlue = 0xFF0000FF, kRed = 0xFFFF0000, kGrey = 0xFF404040;
    constexpr uint32_t kDesktop = 0xFFFF00FF;

    struct Image
    {
        int width = 0, height = 0;
        std::vector<uint32_t> pixels;
    };

    bool Near(uint32_t a, uint32_t b, int tolerance)
    {
        for (int shift : {0, 8, 16})
            if (std::abs(static_cast<int>((a >> shift) & 0xFF) - static_cast<int>((b >> shift) & 0xFF)) > tolerance)
                return false;
        return true;
    }

    HWND FindTray()
    {
        HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
        return tray && IsWindowVisible(tray) ? tray : nullptr;
    }

    DWORD PidOf(HWND window)
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        return pid;
    }

    Image Capture(HWND tray)
    {
        RECT area{};
        GetWindowRect(tray, &area);
        Image image{area.right - area.left, area.bottom - area.top, {}};
        image.pixels.resize(static_cast<size_t>(image.width) * image.height);
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), image.width, -image.height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        const HDC screen = GetDC(nullptr);
        const HDC memory = CreateCompatibleDC(screen);
        void* bits = nullptr;
        const HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        const HGDIOBJ old = SelectObject(memory, bitmap);
        const BOOL copied = BitBlt(memory, 0, 0, image.width, image.height, screen, area.left, area.top, SRCCOPY | CAPTUREBLT);
        GdiFlush();
        if (copied)
            memcpy(image.pixels.data(), bits, image.pixels.size() * sizeof(uint32_t));
        SelectObject(memory, old);
        DeleteObject(bitmap);
        DeleteDC(memory);
        ReleaseDC(nullptr, screen);
        if (!copied)
            throw std::runtime_error("cannot read the screen, error " + std::to_string(GetLastError()));
        return image;
    }

    void SavePng(const Image& image, const std::wstring& name)
    {
        static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        Gdiplus::Bitmap bitmap(image.width, image.height, image.width * 4, PixelFormat32bppRGB,
            reinterpret_cast<BYTE*>(const_cast<uint32_t*>(image.pixels.data())));
        bitmap.Save((ExeFolder() + L"screenshots\\" + name + L".png").c_str(), &png, nullptr);
    }

    void SaveScreen(const std::wstring& name)
    {
        const HDC screen = GetDC(nullptr);
        const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
        const HDC memory = CreateCompatibleDC(screen);
        const HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
        const HGDIOBJ old = SelectObject(memory, bitmap);
        BitBlt(memory, 0, 0, width, height, screen, 0, 0, SRCCOPY | CAPTUREBLT);
        SelectObject(memory, old);
        static const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        Gdiplus::Bitmap(bitmap, nullptr).Save((ExeFolder() + L"screenshots\\" + name + L".png").c_str(), &png, nullptr);
        DeleteObject(bitmap);
        DeleteDC(memory);
        ReleaseDC(nullptr, screen);
    }

    // The taskbar as it was before the DLL came near it, and which pixels are background rather than icons and clock.
    HWND tray = nullptr;
    DWORD explorer = 0;
    Image original;
    std::vector<size_t> background;
    int shot = 0;

    void ExplorerIsUnharmed()
    {
        CHECK(IsWindow(tray));
        CHECK_EQ(explorer, PidOf(tray));
    }

    // Share of background pixels for which `matches(pixel, index)` holds.
    template <typename F>
    double Share(const Image& now, F&& matches)
    {
        if (now.pixels.size() != original.pixels.size() || background.empty())
            return 0;
        size_t count = 0;
        for (size_t at : background)
            count += matches(now.pixels[at], at) ? 1 : 0;
        return static_cast<double>(count) / static_cast<double>(background.size());
    }

    // Waits until nearly the whole background matches, saves what is there and reports it.
    template <typename F>
    void Expect(const wchar_t* name, F&& matches, DWORD timeoutMs = 8000)
    {
        Image now;
        double share = 0;
        WaitUntil([&] {
            Sleep(60);
            now = Capture(tray);
            share = Share(now, matches);
            return share > 0.95;
        }, timeoutMs);
        wchar_t numbered[80];
        swprintf_s(numbered, L"%02d-%s", ++shot, name);
        SavePng(now, numbered);
        const uint32_t sample = background.empty() ? 0 : now.pixels[background[background.size() / 2]] & 0xFFFFFF;
        printf("       %ls: %.1f%% of the background matches, middle pixel #%06X\n", numbered, share * 100, sample);
        ExplorerIsUnharmed();
        CHECK(share > 0.95);
    }

    void ExpectColour(const wchar_t* name, uint32_t colour, int tolerance = 6)
    {
        Expect(name, [&](uint32_t pixel, size_t) { return Near(pixel, colour, tolerance); });
    }

    void ExpectOriginal(const wchar_t* name)
    {
        Expect(name, [&](uint32_t pixel, size_t at) { return Near(pixel, original.pixels[at], 8); });
    }

    void Attach()
    {
        const ULONGLONG start = GetTickCount64();
        CHECK_EQ(S_OK, Dll::Get().Attach(tray, GetCurrentProcessId(), 15000));
        printf("       attached in %llu ms\n", GetTickCount64() - start);
        ExplorerIsUnharmed();
    }

    void Apply(uint32_t style, uint32_t argb, bool hideTopLine = true)
    {
        const WfTaskbarAppearance look = Look(style, argb, hideTopLine);
        CHECK_EQ(S_OK, Dll::Get().Apply(&look));
    }

    void ApplyTo(HWND taskbar, uint32_t style, uint32_t argb, bool hideTopLine = true)
    {
        const WfTaskbarAppearance look = Look(style, argb, hideTopLine);
        CHECK_EQ(S_OK, Dll::Get().ApplyTo(taskbar, &look));
    }

    bool effects = false;

    void PlainDesktop()
    {
        SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(L""), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
        const INT part = COLOR_DESKTOP;
        const COLORREF colour = RGB(0xFF, 0x00, 0xFF);
        SetSysColors(1, &part, &colour);
    }

    // Black and white stripes, 32 pixels each: sharp when seen directly, an even grey when blurred.
    void StripedDesktop()
    {
        const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
        BITMAPINFOHEADER info{sizeof(info), width, height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        BITMAPFILEHEADER file{};
        file.bfType = 0x4D42;
        file.bfOffBits = sizeof(file) + sizeof(info);
        file.bfSize = file.bfOffBits + width * height * 4;
        std::vector<uint32_t> pixels(static_cast<size_t>(width) * height);
        for (size_t i = 0; i < pixels.size(); ++i)
            pixels[i] = (i % width / 32) % 2 ? 0xFFFFFFFF : 0xFF000000;
        std::wstring path = ExeFolder() + L"stripes.bmp";
        std::ofstream out(path.c_str(), std::ios::binary);
        out.write(reinterpret_cast<const char*>(&file), sizeof(file));
        out.write(reinterpret_cast<const char*>(&info), sizeof(info));
        out.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size() * 4));
        out.close();
        CHECK(SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, path.data(), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE));
    }

    // How far the dark and the bright parts of the background are apart, 0 to 255.
    int Spread(const Image& now)
    {
        std::vector<uint32_t> greens;
        for (size_t at : background)
            greens.push_back((now.pixels[at] >> 8) & 0xFF);
        std::sort(greens.begin(), greens.end());
        return greens.empty() ? 0 : static_cast<int>(greens[greens.size() * 95 / 100] - greens[greens.size() * 5 / 100]);
    }

    uint32_t Average(const Image& now)
    {
        uint64_t sum[3]{};
        for (size_t at : background)
            for (int i = 0; i < 3; ++i)
                sum[i] += (now.pixels[at] >> (8 * i)) & 0xFF;
        const uint64_t count = std::max<size_t>(background.size(), 1);
        return static_cast<uint32_t>((sum[2] / count) << 16 | (sum[1] / count) << 8 | (sum[0] / count));
    }

    Image Shoot(const wchar_t* name)
    {
        const Image now = Capture(tray);
        wchar_t numbered[80];
        swprintf_s(numbered, L"%02d-%s", ++shot, name);
        SavePng(now, numbered);
        printf("       %ls: spread %d, average #%06X\n", numbered, Spread(now), Average(now));
        ExplorerIsUnharmed();
        return now;
    }

    // Reads a few background pixels as fast as the screen allows and counts how often they are not `colour`.
    class Sampler
    {
    public:
        explicit Sampler(uint32_t colour) : colour_(colour), reader_([this] { Read(); }) {}
        ~Sampler() { Stop(); }
        void Stop()
        {
            stop_ = true;
            if (reader_.joinable())
                reader_.join();
        }
        int frames = 0, others = 0;
        uint32_t firstOther = 0;

    private:
        void Read()
        {
            RECT area{};
            GetWindowRect(tray, &area);
            const int width = area.right - area.left;
            const int row = static_cast<int>(background[background.size() / 2]) / width;
            const int column = static_cast<int>(background[background.size() / 2]) % width;
            const HDC screen = GetDC(nullptr);
            const HDC memory = CreateCompatibleDC(screen);
            const HBITMAP bitmap = CreateCompatibleBitmap(screen, 1, 1);
            const HGDIOBJ old = SelectObject(memory, bitmap);
            while (!stop_)
            {
                BitBlt(memory, 0, 0, 1, 1, screen, area.left + column, area.top + row, SRCCOPY | CAPTUREBLT);
                const COLORREF bgr = GetPixel(memory, 0, 0);
                const uint32_t pixel = static_cast<uint32_t>(GetRValue(bgr) << 16 | GetGValue(bgr) << 8 | GetBValue(bgr));
                ++frames;
                if (!Near(pixel, colour_, 40) && others++ == 0)
                    firstOther = pixel;
            }
            SelectObject(memory, old);
            DeleteObject(bitmap);
            DeleteDC(memory);
            ReleaseDC(nullptr, screen);
        }

        uint32_t colour_;
        std::atomic<bool> stop_ = false;
        std::thread reader_;
    };

    bool HasModule(DWORD pid, const wchar_t* name)
    {
        const Handle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid));
        HMODULE modules[1024];
        DWORD size = 0;
        if (!process.value || !EnumProcessModulesEx(process, modules, sizeof(modules), &size, LIST_MODULES_64BIT))
            return false;
        for (DWORD i = 0; i < size / sizeof(HMODULE) && i < 1024; ++i)
        {
            wchar_t base[MAX_PATH];
            if (GetModuleBaseNameW(process, modules[i], base, MAX_PATH) && _wcsicmp(base, name) == 0)
                return true;
        }
        return false;
    }

    // A taskbar that has been there and looked the same for a while.
    bool WaitForTaskbar(DWORD notPid, DWORD timeoutMs)
    {
        if (!WaitUntil([&] { return (tray = FindTray()) != nullptr && PidOf(tray) != notPid; }, timeoutMs))
            return false;
        explorer = PidOf(tray);
        Image before = Capture(tray);
        int calm = 0;
        WaitUntil([&] {
            Sleep(250);
            Image now = Capture(tray);
            calm = now.pixels == before.pixels ? calm + 1 : 0;
            before = std::move(now);
            return calm >= 8;
        }, 15000);
        return true;
    }

    DWORD LightTheme()
    {
        DWORD value = 1, size = sizeof(value);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
        return value;
    }

    void SetLightTheme(DWORD light)
    {
        CHECK_EQ(ERROR_SUCCESS, RegSetKeyValueW(HKEY_CURRENT_USER,
                                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                    L"SystemUsesLightTheme", REG_DWORD, &light, sizeof(light)));
        DWORD_PTR ignored = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"),
            SMTO_ABORTIFHUNG, 2000, &ignored);
    }

    bool OnThrowAwayMachine()
    {
        wchar_t actions[16]{}, kind[32]{};
        GetEnvironmentVariableW(L"GITHUB_ACTIONS", actions, 16);
        GetEnvironmentVariableW(L"RUNNER_ENVIRONMENT", kind, 32);
        return wcscmp(actions, L"true") == 0 && wcscmp(kind, L"github-hosted") == 0;
    }
}

// The cases build on each other and run in this order.

TEST(Attach_FindsTheRealTaskbar)
{
    Attach();
    Apply(WfTaskbarStyle_Clear, kGreen);
    // Whatever turns green is background; from here on only those pixels count.
    Image now;
    WaitUntil([&] {
        Sleep(60);
        now = Capture(tray);
        background.clear();
        for (size_t i = 0; i < now.pixels.size(); ++i)
            if (Near(now.pixels[i], kGreen, 6))
                background.push_back(i);
        return background.size() > now.pixels.size() * 4 / 10;
    }, 8000);
    SavePng(now, L"01-clear-opaque-green");
    shot = 1;
    printf("       %.1f%% of the taskbar turned green\n", 100.0 * static_cast<double>(background.size()) / static_cast<double>(now.pixels.size()));
    ExplorerIsUnharmed();
    CHECK(background.size() > now.pixels.size() * 4 / 10);
}

TEST(Restore_LooksLikeBefore)
{
    CHECK_EQ(S_OK, Dll::Get().Restore());
    ExpectOriginal(L"restored");
}

TEST(Clear_ShowsTheDesktopBehind)
{
    Apply(WfTaskbarStyle_Clear, 0);
    ExpectColour(L"clear-transparent", kDesktop);
    SaveScreen(L"screen-clear-transparent");
}

TEST(Glass_IsTinted)
{
    Apply(WfTaskbarStyle_Glass, kRed);
    Expect(L"glass-opaque-red", [](uint32_t p, size_t) {
        return ((p >> 16) & 0xFF) > 180 && ((p >> 8) & 0xFF) < 70 && (p & 0xFF) < 70;
    });
    Apply(WfTaskbarStyle_Glass, 0x60000000);
    Sleep(1000); // acrylic fades to its new tint
    Expect(L"glass-dark", [&](uint32_t p, size_t at) { return !Near(p, kRed, 60) && !Near(p, original.pixels[at], 2); });
    CHECK_EQ(S_OK, Dll::Get().Restore());
    ExpectOriginal(L"restored-after-glass");
}

TEST(Blur_SmearsWhatIsBehind)
{
    StripedDesktop();
    struct Undo // also when a check fails: the later cases expect the plain desktop
    {
        ~Undo() { PlainDesktop(); }
    } undo;
    Apply(WfTaskbarStyle_Clear, 0);
    CHECK(WaitUntil([] { return Spread(Capture(tray)) > 200; }, 10000));
    Sleep(500);
    Shoot(L"stripes-clear");

    Apply(WfTaskbarStyle_Blur, 0);
    WaitUntil([] { return Spread(Capture(tray)) < 60; }, 3000);
    const int blurred = Spread(Shoot(L"stripes-blur"));
    Apply(WfTaskbarStyle_Blur, 0x80FF0000);
    Sleep(1000);
    const Image red = Shoot(L"stripes-blur-red");
    Apply(WfTaskbarStyle_Glass, 0x40000000);
    WaitUntil([] { return Spread(Capture(tray)) < 60; }, 3000);
    Sleep(1000);
    const int glass = Spread(Shoot(L"stripes-glass"));
    Apply(WfTaskbarStyle_Clear, kGrey);
    ExpectColour(L"stripes-opaque", kGrey);
    CHECK(Spread(Capture(tray)) < 4); // blurred stripes still differ more than this

    // The tint has to lie on top as it does without effects: a dark one darkens, a light one brightens.
    const auto expectAverage = [](const wchar_t* name, uint32_t tint, uint32_t expected, int tolerance) {
        Apply(WfTaskbarStyle_Blur, tint);
        WaitUntil([&] { return Near(Average(Capture(tray)), expected, tolerance); }, 3000);
        Sleep(300);
        CHECK(Near(Average(Shoot(name)), expected, tolerance));
    };
    expectAverage(L"stripes-blur-half-black", 0x80000000, 0x3F3F3F, 12);
    expectAverage(L"stripes-blur-half-white", 0x80FFFFFF, 0xBFBFBF, 12);
    expectAverage(L"stripes-blur-half-red", 0x80FF0000, 0xBF3F3F, 24);

    if (blurred > 200)
        printf("       transparency effects are off here: blur is shown as its flat tint\n");
    if (effects)
    {
        // Smeared, but not covered: some of the stripes is still there.
        CHECK(glass < 60 && glass >= 4);
        CHECK(blurred < 60 && blurred >= 4);
        CHECK(Share(red, [](uint32_t p, size_t) {
            const int r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
            return r > g + 60 && r > b + 60;
        }) > 0.95);
    }
    else
        CHECK(blurred > 200 || blurred < 60);
    if (blurred > 200)
        CHECK(Share(red, [](uint32_t p, size_t) { return Near(p, 0xFF7F7F, 16) || Near(p, 0x800000, 16); }) > 0.9);

    CHECK_EQ(S_OK, Dll::Get().Restore());
    PlainDesktop();
    ExpectOriginal(L"plain-desktop-again");
}

TEST(Normal_IsWindowsBackgroundWithoutTheTopLine)
{
    Apply(WfTaskbarStyle_Clear, kGreen);
    ExpectColour(L"before-normal", kGreen);
    Apply(WfTaskbarStyle_Normal, kRed, true);
    ExpectOriginal(L"normal");
    // The line is the first row of pixels.
    const int width = Capture(tray).width;
    const auto lineIsThere = [&] {
        const Image now = Capture(tray);
        return Near(now.pixels[4], original.pixels[4], 4);
    };
    CHECK(!Near(original.pixels[4], original.pixels[4 + 4 * static_cast<size_t>(width)], 4)); // or this proves nothing
    CHECK(WaitUntil([&] { return !lineIsThere(); }, 5000));
    Apply(WfTaskbarStyle_Normal, kRed, false);
    CHECK(WaitUntil(lineIsThere, 5000));
    CHECK_EQ(S_OK, Dll::Get().Restore());
    ExpectOriginal(L"normal-restored");
}

TEST(ApplyTo_ReachesTheRealTaskbar)
{
    Apply(WfTaskbarStyle_Clear, kBlue);
    ExpectColour(L"apply-blue", kBlue);
    ApplyTo(tray, WfTaskbarStyle_Clear, kGreen);
    ExpectColour(L"apply-to-green", kGreen);
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, kRed, true);
    CHECK_EQ(kNotFound, Dll::Get().ApplyTo(GetDesktopWindow(), &look));
    CHECK_EQ(kNotFound, Dll::Get().ApplyTo(FindWindowW(L"Progman", nullptr), &look));
    ExpectColour(L"others-not-found-still-green", kGreen);
    Apply(WfTaskbarStyle_Clear, kBlue);
    ExpectColour(L"apply-blue-again", kBlue);
    ApplyTo(tray, WfTaskbarStyle_Normal, 0);
    ExpectOriginal(L"apply-to-normal");
    ApplyTo(tray, WfTaskbarStyle_Clear, kGreen);
    ExpectColour(L"apply-to-green-again", kGreen);
    CHECK_EQ(S_OK, Dll::Get().Restore());
    ExpectOriginal(L"apply-to-restored");
}

TEST(ChangingTheLook_NeverShowsTheOriginal)
{
    ApplyTo(tray, WfTaskbarStyle_Clear, kGreen);
    ExpectColour(L"before-changing", kGreen);
    int changes = 0;
    Sampler sampler(kGreen);
    for (const ULONGLONG end = GetTickCount64() + 6000; GetTickCount64() < end; ++changes)
    {
        constexpr uint32_t kStyles[] = {WfTaskbarStyle_Glass, WfTaskbarStyle_Clear, WfTaskbarStyle_Blur, WfTaskbarStyle_Clear};
        ApplyTo(tray, kStyles[changes % 4], kGreen);
        Sleep(70);
    }
    sampler.Stop();
    printf("       %d changes of style, %d looks at the screen, %d of them not green (first #%06X)\n", changes,
        sampler.frames, sampler.others, sampler.firstOther);
    CHECK(sampler.frames > 100);
    CHECK_EQ(0, sampler.others);
    CHECK_EQ(S_OK, Dll::Get().Restore());
    ExpectOriginal(L"after-changing");
}

TEST(AttachAgain_KeepsWorking)
{
    Attach();
    Apply(WfTaskbarStyle_Clear, kBlue);
    ExpectColour(L"attached-again-blue", kBlue);
    CHECK_EQ(S_OK, Dll::Get().Restore());
    ExpectOriginal(L"restored-again");
}

TEST(ConnectedTwice_KeepsWorking)
{
    CHECK_EQ(S_OK, ConnectToXaml(explorer, ExeFolder() + L"WindowFixTaskbar.dll", wf::kTapClsid));
    Sleep(1000);
    ExplorerIsUnharmed();
    Apply(WfTaskbarStyle_Clear, kGreen);
    ExpectColour(L"connected-twice-green", kGreen);
    CHECK_EQ(S_OK, Dll::Get().Restore());
    ExpectOriginal(L"connected-twice-restored");
}

TEST(HostKilled_BringsTheOriginalBack)
{
    Host host(tray, kGreen);
    ExpectColour(L"host-green", kGreen);
    host.child.Kill();
    ExpectOriginal(L"host-killed");
}

TEST(HostReplaced_OnlyTheNewestCounts)
{
    Host older(tray, kGreen);
    Host newer(tray, kBlue);
    ExpectColour(L"newer-host-blue", kBlue);
    older.RestoreTooLate();
    Sleep(500);
    ExpectColour(L"older-host-restored-late", kBlue);
    older.ApplyTooLate();
    Sleep(500);
    ExpectColour(L"older-host-applied-late", kBlue);
    older.child.Kill();
    Sleep(500);
    ExpectColour(L"older-host-killed", kBlue);
    newer.child.Kill();
    ExpectOriginal(L"newer-host-killed");
}

TEST(ThemeChange_KeepsOurLookAndTheOriginalFollows)
{
    const DWORD before = LightTheme();
    Attach();
    Apply(WfTaskbarStyle_Clear, kGreen);
    ExpectColour(L"before-theme-change", kGreen);
    SetLightTheme(before ? 0 : 1);
    Sleep(2000);
    ExpectColour(L"theme-changed-still-green", kGreen);
    CHECK_EQ(S_OK, Dll::Get().Restore());
    Expect(L"restored-to-other-theme", [&](uint32_t p, size_t at) { return !Near(p, original.pixels[at], 40); });
    SetLightTheme(before);
    ExpectOriginal(L"first-theme-again");
}

TEST(ExplorerRestarted_CanBeAttachedAgain)
{
    Attach();
    Apply(WfTaskbarStyle_Clear, kGreen);
    ExpectColour(L"before-restart", kGreen);

    const DWORD oldPid = explorer;
    {
        const Handle process(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, oldPid));
        CHECK(process.value && TerminateProcess(process, 1));
        WaitForSingleObject(process, 5000);
    }
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, kGreen, true);
    CHECK_EQ(kNotReady, Dll::Get().Apply(&look));
    // Windows restarts its shell by itself; not every machine is set up that way.
    if (!WaitUntil([&] { return FindTray() && PidOf(FindTray()) != oldPid; }, 10000))
    {
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION info{};
        wchar_t command[] = L"explorer.exe";
        CHECK(CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info));
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }
    // Like WindowFix after "TaskbarCreated": attach while Explorer is still building the taskbar.
    CHECK(WaitUntil([&] { return (tray = FindTray()) != nullptr && PidOf(tray) != oldPid; }, 60000));
    explorer = PidOf(tray);
    printf("       Explorer %lu -> %lu\n", oldPid, explorer);
    Attach();
    Apply(WfTaskbarStyle_Clear, kGreen);
    ExpectColour(L"after-restart", kGreen);
}

TEST(Explorer_StaysAliveAfterwards)
{
    Apply(WfTaskbarStyle_Glass, 0x80000000);
    Sleep(5000);
    ExplorerIsUnharmed();
    CHECK_EQ(S_OK, Dll::Get().Restore());
    Sleep(2000);
    ExplorerIsUnharmed();
}

int wmain(int argc, wchar_t** argv)
{
    if (!OnThrowAwayMachine())
    {
        printf("REFUSED: this test kills Explorer and only runs on a GitHub-hosted machine.\n");
        return 3;
    }
    if (argc == kHostArguments && std::wstring(argv[1]) == L"--host")
        return RunHost(argv + 2);
    effects = argc == 2 && std::wstring(argv[1]) == L"--effects";
    if (argc > 1 && !effects)
    {
        printf("unknown option: %ls\n", argv[1]);
        return 1;
    }
    if (effects) // most people have animations on as well, and our look is held by one
        SystemParametersInfoW(SPI_SETCLIENTAREAANIMATION, 0, reinterpret_cast<void*>(TRUE), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    BOOL animations = FALSE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
    printf("       transparency effects turned on by the job: %d, Windows animations: %d\n", effects, animations);

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CreateDirectoryW((ExeFolder() + L"screenshots").c_str(), nullptr);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR gdiplus = 0;
    Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr);

    // A plain desktop colour, so "transparent" has one right answer.
    PlainDesktop();

    std::string missing;
    if (!WaitForTaskbar(0, 60000))
        missing = "there is no visible Shell_TrayWnd";
    else
    {
        SaveScreen(L"screen-original");
        wchar_t image[MAX_PATH]{};
        DWORD size = MAX_PATH;
        const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, explorer));
        QueryFullProcessImageNameW(process, 0, image, &size);
        RECT area{};
        GetWindowRect(tray, &area);
        printf("       taskbar of %ls (pid %lu), %ld x %ld at %ld,%ld, light theme %lu\n", image, explorer,
            area.right - area.left, area.bottom - area.top, area.left, area.top, LightTheme());
        if (!HasModule(explorer, L"Taskbar.View.dll"))
            missing = "this Explorer does not draw its taskbar with XAML (no Taskbar.View.dll)";
    }
    if (!missing.empty())
    {
        SaveScreen(L"screen-not-tested");
        printf("NOT TESTED: %s\n", missing.c_str());
        return 2;
    }

    original = Capture(tray);
    SavePng(original, L"00-original");
    return check::Run({});
}
