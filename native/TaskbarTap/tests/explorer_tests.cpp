// Runs the DLL inside the real Explorer and looks at the real taskbar.
//
// This changes the desktop colour and the theme, and KILLS EXPLORER. It refuses to run anywhere but on a throw-away
// GitHub-hosted machine. Exit code: 0 passed, 1 failed, 2 not tested (no XAML taskbar here), 3 refused.
#include "helpers.h"
#include "injector.h"

#include <objidl.h>
#include <psapi.h>

#include <algorithm>
#include <cstdlib>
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
    constexpr uint32_t kGreen = 0xFF00FF00, kBlue = 0xFF0000FF, kRed = 0xFFFF0000;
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

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CreateDirectoryW((ExeFolder() + L"screenshots").c_str(), nullptr);
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR gdiplus = 0;
    Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr);

    // A plain desktop colour, so "transparent" has one right answer.
    SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(L""), SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    const INT part = COLOR_DESKTOP;
    const COLORREF colour = RGB(0xFF, 0x00, 0xFF);
    SetSysColors(1, &part, &colour);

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
