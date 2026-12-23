#include "server.h"

namespace wf
{
    namespace
    {
        HINSTANCE ThisModule()
        {
            HMODULE module = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&ThisModule), &module);
            return module;
        }
    }

    HRESULT TaskbarServer::Run()
    {
        WNDCLASSW definition{};
        definition.lpfnWndProc = WindowProc;
        definition.hInstance = ThisModule();
        definition.lpszClassName = kServerClass;
        if (!RegisterClassW(&definition) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return HRESULT_FROM_WIN32(GetLastError());
        if (!CreateWindowExW(0, kServerClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, definition.hInstance, this))
            return HRESULT_FROM_WIN32(GetLastError());

        for (;;)
        {
            // The host comes first in the wait, so its end is always handled before messages sent after it.
            const DWORD hosts = host_ ? 1 : 0;
            const DWORD woke = MsgWaitForMultipleObjectsEx(hosts, &host_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (woke == WAIT_OBJECT_0 + hosts)
            {
                MSG message;
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                    DispatchMessageW(&message);
            }
            else if (hosts != 0)
                HostEnded(); // or its handle broke; without a watch the original look is the safe one
            else
                return HRESULT_FROM_WIN32(GetLastError());
        }
    }

    LRESULT CALLBACK TaskbarServer::WindowProc(HWND window, UINT message, WPARAM w, LPARAM l)
    {
        if (message == WM_NCCREATE)
        {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto* server = reinterpret_cast<TaskbarServer*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (server && message >= kMsgHello && message <= kMsgApplyTo)
        {
            try
            {
                return server->Handle(message, w, l);
            }
            catch (...)
            {
                return message == kMsgHello || message == kMsgAttach ? 0 : static_cast<LRESULT>(Reply::Failed);
            }
        }
        if (message == WM_CLOSE)
            return 0; // nobody but Explorer's end closes this window
        return DefWindowProcW(window, message, w, l);
    }

    LRESULT TaskbarServer::Handle(UINT message, WPARAM w, LPARAM l)
    {
        switch (message)
        {
        case kMsgHello:
            return MakeHello(WF_TASKBAR_API_VERSION, sink_.State());
        case kMsgAttach:
            return Bind(reinterpret_cast<HANDLE>(w), static_cast<DWORD>(l));
        case kMsgApply:
            if (ticket_ == 0 || ApplyTicket(w) != ticket_)
                return static_cast<LRESULT>(Reply::NotCurrentHost);
            sink_.Apply({sizeof(WfTaskbarAppearance), ApplyStyle(w), static_cast<uint32_t>(l), ApplyHidesTopLine(w) ? 1u : 0u});
            return static_cast<LRESULT>(Reply::Done);
        case kMsgApplyTo:
            if (ticket_ == 0 || ApplyTicket(w) != ticket_)
                return static_cast<LRESULT>(Reply::NotCurrentHost);
            return static_cast<LRESULT>(sink_.ApplyTo(TargetTaskbar(l),
                {sizeof(WfTaskbarAppearance), ApplyStyle(w), TargetTint(l), ApplyHidesTopLine(w) ? 1u : 0u}));
        case kMsgRestore:
            if (ticket_ == 0 || w != ticket_)
                return static_cast<LRESULT>(Reply::NotCurrentHost);
            sink_.Restore();
            return static_cast<LRESULT>(Reply::Done);
        default:
            return 0;
        }
    }

    uint32_t TaskbarServer::Bind(HANDLE process, DWORD pid)
    {
        // Proves the handle is what the caller says before it is owned (and later closed) here.
        if (!process || pid == 0 || GetProcessId(process) != pid)
            return 0;
        if (host_)
            CloseHandle(host_);
        host_ = process;
        lastTicket_ = lastTicket_ == UINT32_MAX ? 1 : lastTicket_ + 1;
        ticket_ = lastTicket_;
        return ticket_;
    }

    void TaskbarServer::HostEnded()
    {
        CloseHandle(host_);
        host_ = nullptr;
        ticket_ = 0;
        try
        {
            sink_.Restore();
        }
        catch (...)
        {
        }
    }
}
