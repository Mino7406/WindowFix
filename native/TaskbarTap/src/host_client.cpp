#include "host_client.h"

#include <algorithm>

namespace wf
{
    namespace
    {
        constexpr HRESULT kNotReady = HRESULT_FROM_WIN32(ERROR_NOT_READY);
        constexpr HRESULT kTimedOut = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        constexpr DWORD kReplyTimeoutMs = 2000; // the server thread never waits for anything, so this is generous

        struct Handle
        {
            HANDLE value;
            ~Handle()
            {
                if (value)
                    CloseHandle(value);
            }
        };

        DWORD PidOf(HWND window)
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            return pid;
        }

        DWORD Remaining(ULONGLONG deadline, DWORD atMost)
        {
            const ULONGLONG now = GetTickCount64();
            return now >= deadline ? 1 : static_cast<DWORD>((std::min<ULONGLONG>)(deadline - now, atMost));
        }

        // False when the window is gone or did not answer in time.
        bool Ask(HWND server, UINT message, WPARAM w, LPARAM l, DWORD timeoutMs, LRESULT& reply)
        {
            DWORD_PTR result = 0;
            if (!SendMessageTimeoutW(server, message, w, l, SMTO_NORMAL, timeoutMs, &result))
                return false;
            reply = static_cast<LRESULT>(result);
            return true;
        }

        struct Exclusive
        {
            explicit Exclusive(SRWLOCK& lock) : lock_(lock) { AcquireSRWLockExclusive(&lock_); }
            ~Exclusive() { ReleaseSRWLockExclusive(&lock_); }
            Exclusive(const Exclusive&) = delete;
            Exclusive& operator=(const Exclusive&) = delete;

        private:
            SRWLOCK& lock_;
        };
    }

    HWND FindServer(DWORD pid)
    {
        HWND window = nullptr;
        while ((window = FindWindowExW(HWND_MESSAGE, window, kServerClass, nullptr)) != nullptr)
            if (PidOf(window) == pid)
                return window;
        return nullptr;
    }

    HRESULT HostClient::Attach(HWND taskbar, DWORD hostPid, DWORD timeoutMs, LoadTap loadTap)
    {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        const DWORD pid = PidOf(taskbar);
        if (pid == 0)
            return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);

        bool loading = false;
        for (;;)
        {
            bool needsTap = true;
            if (const HWND server = FindServer(pid))
            {
                needsTap = false;
                LRESULT hello = 0;
                if (Ask(server, kMsgHello, 0, 0, Remaining(deadline, kReplyTimeoutMs), hello) && hello != 0)
                {
                    if (HelloVersion(hello) != WF_TASKBAR_API_VERSION)
                        return HRESULT_FROM_WIN32(ERROR_PRODUCT_VERSION);
                    if (HelloState(hello) == ServerState::Ready)
                        return Bind(server, pid, hostPid, deadline);
                    needsTap = HelloState(hello) == ServerState::Failed;
                }
            }
            if (needsTap && !loading)
                loading = loadTap(pid, deadline);
            if (PidOf(taskbar) != pid)
                return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE); // Explorer ended meanwhile
            if (GetTickCount64() >= deadline)
                return kTimedOut;
            Sleep(15); // only while attaching, never longer than timeoutMs
        }
    }

    HRESULT HostClient::Bind(HWND server, DWORD pid, DWORD hostPid, ULONGLONG deadline)
    {
        // Explorer may not be allowed to open an elevated WindowFix, so WindowFix hands over the handle itself.
        const Handle host{OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, hostPid)};
        if (!host.value)
            return HRESULT_FROM_WIN32(GetLastError());
        const Handle explorer{OpenProcess(PROCESS_DUP_HANDLE, FALSE, pid)};
        if (!explorer.value)
            return HRESULT_FROM_WIN32(GetLastError());
        HANDLE there = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), host.value, explorer.value, &there, 0, FALSE, DUPLICATE_SAME_ACCESS))
            return HRESULT_FROM_WIN32(GetLastError());

        LRESULT ticket = 0;
        if (!Ask(server, kMsgAttach, reinterpret_cast<WPARAM>(there), hostPid, Remaining(deadline, kReplyTimeoutMs), ticket))
            return kTimedOut; // it may still take the handle later, so it is not closed here
        if (ticket == 0)
        {
            DuplicateHandle(explorer.value, there, nullptr, nullptr, 0, FALSE, DUPLICATE_CLOSE_SOURCE);
            return E_FAIL;
        }

        const Exclusive hold(lock_);
        link_ = {server, pid, static_cast<uint32_t>(ticket)};
        return S_OK;
    }

    HRESULT HostClient::Apply(const WfTaskbarAppearance& look)
    {
        return Tell(kMsgApply, &look, static_cast<LPARAM>(look.tintArgb));
    }

    HRESULT HostClient::ApplyTo(HWND taskbar, const WfTaskbarAppearance& look)
    {
        return Tell(kMsgApplyTo, &look, PackTarget(taskbar, look.tintArgb));
    }

    HRESULT HostClient::Restore()
    {
        return Tell(kMsgRestore, nullptr, 0);
    }

    HRESULT HostClient::Tell(UINT message, const WfTaskbarAppearance* look, LPARAM l)
    {
        Link link;
        {
            const Exclusive hold(lock_);
            link = link_;
        }
        if (!link.server || PidOf(link.server) != link.pid)
            return kNotReady; // never attached, or that Explorer is gone

        const WPARAM w = look ? PackApply(link.ticket, look->style, look->hideTopLine != 0) : link.ticket;
        LRESULT reply = 0;
        if (!Ask(link.server, message, w, l, kReplyTimeoutMs, reply))
            return PidOf(link.server) == link.pid ? kTimedOut : kNotReady;
        switch (static_cast<Reply>(reply))
        {
        case Reply::Done:
            return S_OK;
        case Reply::NotCurrentHost:
            return S_FALSE;
        case Reply::NoSuchTaskbar:
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        default:
            return E_FAIL;
        }
    }
}
