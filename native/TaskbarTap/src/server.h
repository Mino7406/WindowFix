// The Explorer end of the channel: answers WindowFix and watches the bound host process.
#pragma once

#include "protocol.h"
#include "wf_taskbar.h"

namespace wf
{
    // What the server drives. Called on the server thread; must not wait for a UI thread.
    struct TaskbarSink
    {
        virtual ServerState State() = 0;
        virtual void Apply(const WfTaskbarAppearance& look) = 0;
        // Done, or NoSuchTaskbar when `taskbar` is not (or no longer) a taskbar of this Explorer.
        virtual Reply ApplyTo(HWND taskbar, const WfTaskbarAppearance& look) = 0;
        virtual void Restore() = 0;

    protected:
        ~TaskbarSink() = default;
    };

    class TaskbarServer
    {
    public:
        explicit TaskbarServer(TaskbarSink& sink) : sink_(sink) {}
        TaskbarServer(const TaskbarServer&) = delete;
        TaskbarServer& operator=(const TaskbarServer&) = delete;

        // Creates the window and serves it on the calling thread. Sleeps in the kernel while nothing happens.
        // Only returns when the window cannot be created or the wait itself breaks.
        HRESULT Run();

    private:
        static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l);
        LRESULT Handle(UINT message, WPARAM w, LPARAM l);
        uint32_t Bind(HANDLE process, DWORD pid);
        void HostEnded();

        TaskbarSink& sink_;
        HANDLE host_ = nullptr;  // process WindowFix runs in; signalled when it ends in any way
        uint32_t ticket_ = 0;    // of the bound host; 0 when none is bound
        uint32_t lastTicket_ = 0;
    };
}
