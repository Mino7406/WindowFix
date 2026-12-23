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
        // Loads the DLL into process `pid`. Must return at once; called at most once per Attach.
        using LoadTap = void (*)(DWORD pid, ULONGLONG deadline);

        HRESULT Attach(HWND taskbar, DWORD hostPid, DWORD timeoutMs, LoadTap loadTap);
        HRESULT Apply(const WfTaskbarAppearance& look);
        HRESULT Restore();

    private:
        struct Link
        {
            HWND server = nullptr;
            DWORD pid = 0;
            uint32_t ticket = 0;
        };

        HRESULT Bind(HWND server, DWORD pid, DWORD hostPid, ULONGLONG deadline);
        HRESULT Tell(UINT message, uint32_t style, bool hideTopLine, uint32_t tint);

        SRWLOCK lock_ = SRWLOCK_INIT;
        Link link_{};
    };
}
