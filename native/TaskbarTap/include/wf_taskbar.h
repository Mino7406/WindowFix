// WindowFixTaskbar.dll: contract between WindowFix (C#) and the DLL that lives inside explorer.exe.
// Owned by the coordinating session. Changing anything here means changing src/WindowFix.Core/Taskbar too.
#pragma once

#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

// Raise when the struct, an export or the in-Explorer protocol changes. 2: WfTaskbar_ApplyTo, Blur, Normal.
#define WF_TASKBAR_API_VERSION 2u

typedef enum WfTaskbarStyle
{
    WfTaskbarStyle_Clear = 0, // plain colour using the alpha of tintArgb
    WfTaskbarStyle_Glass = 1, // acrylic tinted with tintArgb; Windows shows tintArgb flat when transparency effects are off
    WfTaskbarStyle_Blur = 2,  // what is behind the taskbar, blurred, under tintArgb; same fallback as Glass
    WfTaskbarStyle_Normal = 3 // Windows' own background (tintArgb unused); hideTopLine still counts
} WfTaskbarStyle;

typedef struct WfTaskbarAppearance
{
    uint32_t size;        // sizeof(WfTaskbarAppearance) == 16
    uint32_t style;       // WfTaskbarStyle
    uint32_t tintArgb;    // 0xAARRGGBB
    uint32_t hideTopLine; // 0 or 1
} WfTaskbarAppearance;

// Version compiled into this DLL (WF_TASKBAR_API_VERSION).
HRESULT __stdcall WfTaskbar_GetVersion(uint32_t* version);

// Gets the DLL running inside the Explorer that owns `taskbar` (Shell_TrayWnd) and binds it to `hostPid`.
// Safe to call again: a live, matching DLL is reused. When the bound host process ends in any way, every taskbar goes
// back to its original look. Only the most recently attached host counts (an older one ending changes nothing).
//   S_OK                                        ready
//   HRESULT_FROM_WIN32(ERROR_PRODUCT_VERSION)   0x80070666: another API version is still loaded in this Explorer
//   HRESULT_FROM_WIN32(WAIT_TIMEOUT)            0x80070102: Explorer did not get ready within timeoutMs
//   HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE) 0x80070578: no such taskbar, or its Explorer ended meanwhile: find the new one
HRESULT __stdcall WfTaskbar_Attach(HWND taskbar, DWORD hostPid, DWORD timeoutMs);

// Applies to every taskbar on every monitor, and to taskbars that show up later. Returns without waiting for a repaint.
//   S_FALSE   ignored: another process attached after this one (same for WfTaskbar_Restore)
HRESULT __stdcall WfTaskbar_Apply(const WfTaskbarAppearance* appearance);

// Same for a single taskbar window (Shell_TrayWnd or Shell_SecondaryTrayWnd). Its look stays until the next ApplyTo for it
// or the next WfTaskbar_Apply or WfTaskbar_Restore, or until the host ends. Taskbars that show up later get the
// WfTaskbar_Apply look. To follow a situation call only this: Apply first would show the common look for a moment.
//   S_OK                                  also for a window that has not drawn its content yet: used once it does
//   HRESULT_FROM_WIN32(ERROR_NOT_FOUND)   0x80070490: no such taskbar (any more)
//   E_FAIL                                0x80004005: its background is not found yet; remembered, call again to retry
HRESULT __stdcall WfTaskbar_ApplyTo(HWND taskbar, const WfTaskbarAppearance* appearance);

// Puts the original background and top line back on every taskbar and forgets single looks. The DLL stays loaded but idle.
HRESULT __stdcall WfTaskbar_Restore(void);

#ifdef __cplusplus
}
#endif
