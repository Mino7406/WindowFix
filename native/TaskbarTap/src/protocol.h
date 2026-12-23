// Messages between WindowFix and the DLL inside Explorer.
//
// The DLL inside Explorer owns a message-only window. Explorer creates it at medium integrity, so WindowFix can send to
// it whether it runs elevated or not, and it disappears together with Explorer.
#pragma once

#include <stdint.h>
#include <windows.h>

namespace wf
{
    // The class name and kMsgHello must never change: that is how a newer WindowFix recognises an older DLL.
    inline constexpr wchar_t kServerClass[] = L"WindowFixTaskbar.Server";

    enum class ServerState : uint32_t
    {
        Starting = 0, // no taskbar background seen yet
        Ready = 1,
        Failed = 2, // the XAML tree could not be watched; loading the tap again may help
    };

    // -> MakeHello(version, state)
    inline constexpr UINT kMsgHello = WM_APP + 1;
    // wParam: handle to the host process, valid inside Explorer (SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION)
    // lParam: pid of that process
    // -> ticket of this host (> 0), or 0 when the handle was refused (the caller still owns it then)
    inline constexpr UINT kMsgAttach = WM_APP + 2;
    // wParam: PackApply(ticket, look), lParam: tintArgb -> Reply
    inline constexpr UINT kMsgApply = WM_APP + 3;
    // wParam: ticket -> Reply
    inline constexpr UINT kMsgRestore = WM_APP + 4;
    // wParam: PackApply(ticket, look), lParam: PackTarget(taskbar, tintArgb) -> Reply
    inline constexpr UINT kMsgApplyTo = WM_APP + 5;

    // 0 is left out on purpose: that is what a failed or unknown message returns.
    enum class Reply : LRESULT
    {
        Done = 1,
        NotCurrentHost = 2, // another host has attached since; nothing was changed
        Failed = 3,
        NoSuchTaskbar = 4, // kMsgApplyTo only
    };

    constexpr LRESULT MakeHello(uint32_t version, ServerState state)
    {
        return static_cast<LRESULT>((static_cast<uint64_t>(state) << 32) | version);
    }
    constexpr uint32_t HelloVersion(LRESULT hello) { return static_cast<uint32_t>(static_cast<uint64_t>(hello)); }
    constexpr ServerState HelloState(LRESULT hello)
    {
        return static_cast<ServerState>(static_cast<uint32_t>(static_cast<uint64_t>(hello) >> 32));
    }

    constexpr WPARAM PackApply(uint32_t ticket, uint32_t style, bool hideTopLine)
    {
        return (static_cast<WPARAM>(ticket) << 32) | (hideTopLine ? 0x100u : 0u) | (style & 0xFFu);
    }
    constexpr uint32_t ApplyTicket(WPARAM w) { return static_cast<uint32_t>(w >> 32); }
    constexpr uint32_t ApplyStyle(WPARAM w) { return static_cast<uint32_t>(w & 0xFFu); }
    constexpr bool ApplyHidesTopLine(WPARAM w) { return (w & 0x100u) != 0; }

    // Window handles have 32 significant bits, also in 64-bit processes.
    inline LPARAM PackTarget(HWND taskbar, uint32_t tint)
    {
        return static_cast<LPARAM>((static_cast<uint64_t>(HandleToULong(taskbar)) << 32) | tint);
    }
    inline HWND TargetTaskbar(LPARAM l)
    {
        return static_cast<HWND>(LongToHandle(static_cast<LONG>(static_cast<uint64_t>(l) >> 32)));
    }
    constexpr uint32_t TargetTint(LPARAM l) { return static_cast<uint32_t>(l); }
}
