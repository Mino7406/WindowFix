// The WindowFix end of the channel.
#pragma once

#include "protocol.h"
#include "wf_taskbar.h"

namespace wf
{
    // The server window inside process `pid`, or null.
    HWND FindServer(DWORD pid);

    class HostClient
    {
    public:
        // Starts loading the DLL into process `pid` and returns at once. False when that could not be started just now;
        // Attach then asks again.
        using LoadTap = bool (*)(DWORD pid, ULONGLONG deadline);

        HRESULT Attach(HWND taskbar, DWORD hostPid, DWORD timeoutMs, LoadTap loadTap);
        HRESULT Apply(const WfTaskbarAppearance& look);
        HRESULT ApplyTo(HWND taskbar, const WfTaskbarAppearance& look);
        HRESULT Restore();

    private:
        struct Link
        {
            HWND server = nullptr;
            DWORD pid = 0;
            uint32_t ticket = 0;
        };

        HRESULT Bind(HWND server, DWORD pid, DWORD hostPid, ULONGLONG deadline);
        // `look` is null for kMsgRestore.
        HRESULT Tell(UINT message, const WfTaskbarAppearance* look, LPARAM l);

        SRWLOCK lock_ = SRWLOCK_INIT;
        Link link_{};
    };
}
