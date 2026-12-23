// How the integration tests talk to fake_taskbar.exe. Queries are sent, changes are posted.
#pragma once

#include <windows.h>

namespace fake
{
    // One per process, no XAML in it: stands for Shell_TrayWnd.
    inline constexpr wchar_t kTrayClass[] = L"WfFakeTray";
    // One per monitor, each with its own XAML island. Ends like Shell_TrayWnd and Shell_SecondaryTrayWnd.
    inline constexpr wchar_t kTaskbarClass[] = L"WfFake_SecondaryTrayWnd";

    // A window that is not a taskbar, although a frame with the same shapes is in it.
    inline constexpr wchar_t kOddClass[] = L"WfFakeOdd";

    // To the tray window
    inline constexpr UINT kAddTaskbar = WM_APP + 100; // wParam: 1 = on a UI thread of its own, 2 = empty for kEmptyMs, 3 = in a kOddClass window
    inline constexpr UINT kEmptyMs = 700;
    inline constexpr UINT kHang = WM_APP + 101;       // wParam: ms the UI thread stops responding
    inline constexpr UINT kChurn = WM_APP + 102;      // wParam: elements to add and remove again
    inline constexpr wchar_t kChurnDone[] = L"WfChurnDone"; // window property, counts finished churns

    inline constexpr UINT kRemovedAlive = WM_APP + 103; // -> shapes of removed taskbars that something still holds

    // To a taskbar window
    inline constexpr UINT kIsLoaded = WM_APP + 110;
    inline constexpr UINT kQueryBrush = WM_APP + 111; // wParam: Shape -> kind << 32 | argb
    inline constexpr UINT kQueryFallback = WM_APP + 112; // acrylic only -> argb
    inline constexpr UINT kSetFill = WM_APP + 113;  // lParam: argb; what Explorer does when its colours change
    inline constexpr UINT kSetTheme = WM_APP + 114; // wParam: 1 = light, 0 = dark
    inline constexpr UINT kRemove = WM_APP + 115; // wParam: 1 = its UI thread ends as well
    // From now on this Fill is put back whenever it changes, as another customisation tool might do.
    inline constexpr UINT kGuardFill = WM_APP + 116; // lParam: argb
    inline constexpr UINT kGuardCount = WM_APP + 117; // -> how often that was necessary

    // Starts counting how often the Fill changes, and how often the original one shows up.
    inline constexpr UINT kWatchFill = WM_APP + 118;
    inline constexpr UINT kFillChanges = WM_APP + 119;    // -> since kWatchFill
    inline constexpr UINT kOriginalsShown = WM_APP + 120; // -> since kWatchFill

    // Another tool with looks of its own. It takes the Fills it finds for the original ones and puts them back when it ends.
    inline constexpr UINT kToolStart = WM_APP + 121; // lParam: argb of its look
    inline constexpr UINT kToolStop = WM_APP + 122;  // wParam: 1 = from then on it insists on what it put back (kGuardCount)

    // other_tap.dll: another program's DLL that connected to XAML before ours.
    inline constexpr CLSID kOtherTapClsid = {0x9f3d2a61, 0x47c5, 0x4d0e, {0x8b, 0x1a, 0x60, 0x2e, 0xd4, 0x7b, 0x95, 0x3c}};
    inline constexpr wchar_t kOtherTapReady[] = L"WfOtherTapReady"; // property of the tray window

    enum Shape : WPARAM
    {
        kFill = 0,
        kTopLine = 1,
        kDecoy = 2, // also called BackgroundFill, but not inside a TaskbarFrame
    };

    enum Kind : LRESULT
    {
        kNothing = 0,
        kSolid = 1,
        kAcrylic = 2, // argb: TintOpacity as alpha, TintColor as rgb
        kOther = 3,
        kBlur = 4, // like kAcrylic, but its TintLuminosityOpacity is set, to the same as TintOpacity
    };

    constexpr LRESULT Brush(Kind kind, unsigned argb) { return (static_cast<LRESULT>(kind) << 32) | argb; }

    inline constexpr unsigned kLightFill = 0xFF112233;
    inline constexpr unsigned kDarkFill = 0xFF445566;
    inline constexpr unsigned kTopLineFill = 0xFF778899;
    inline constexpr unsigned kDecoyFill = 0xFFABCDEF;
}
