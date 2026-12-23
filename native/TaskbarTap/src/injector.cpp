#include "injector.h"

#include <objbase.h>

#include <atomic>
#include <cstdio>
#include <memory>

namespace wf
{
    namespace
    {
        using InitializeXamlDiagnosticsEx = HRESULT(WINAPI*)(LPCWSTR endPointName, DWORD pid,
            LPCWSTR wszDllXamlDiagnostics, LPCWSTR wszTAPDllName, CLSID tapClsid, LPCWSTR wszInitializationData);

        // Every XAML UI thread of a process registers "VisualDiagConnection<n>", counting up from 1. The numbers of
        // threads that have ended stay unused, so the first one that answers is taken. One connection covers them all.
        constexpr int kLastEndpoint = 200;

        struct Request
        {
            DWORD pid;
            ULONGLONG deadline;
            HMODULE self; // reference held by the thread
        };

        std::atomic<bool> running = false;

        bool Connect(InitializeXamlDiagnosticsEx connect, DWORD pid, const wchar_t* dllPath)
        {
            for (int i = 1; i <= kLastEndpoint; ++i)
            {
                wchar_t endpoint[32];
                swprintf_s(endpoint, L"VisualDiagConnection%d", i);
                if (SUCCEEDED(connect(endpoint, pid, L"", dllPath, kTapClsid, nullptr)))
                    return true;
            }
            return false;
        }

        void Work(const Request& request)
        {
            wchar_t dllPath[MAX_PATH]; // the XAML runtime takes no longer path either
            const DWORD length = GetModuleFileNameW(request.self, dllPath, MAX_PATH);
            if (length == 0 || length >= MAX_PATH)
                return;
            const HMODULE xaml = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!xaml)
                return;
            const auto connect = reinterpret_cast<InitializeXamlDiagnosticsEx>(
                reinterpret_cast<void*>(GetProcAddress(xaml, "InitializeXamlDiagnosticsEx")));
            // An Explorer that has just started may not have its XAML threads yet: keep trying until the deadline.
            while (connect && !Connect(connect, request.pid, dllPath) && GetTickCount64() + 100 < request.deadline)
                Sleep(100);
            FreeLibrary(xaml);
        }

        DWORD WINAPI ThreadMain(void* parameter)
        {
            const std::unique_ptr<Request> request(static_cast<Request*>(parameter));
            const HMODULE self = request->self;
            const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            Work(*request);
            if (SUCCEEDED(apartment))
                CoUninitialize();
            running = false;
            FreeLibrary(self); // the DLL stays: WindowFix still holds it
            return 0;
        }
    }

    void LoadTapInto(DWORD pid, ULONGLONG deadline)
    {
        if (running.exchange(true))
            return; // an earlier attempt still hangs in the XAML runtime; it may yet succeed
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&ThreadMain), &self);
        std::unique_ptr<Request> request(new (std::nothrow) Request{pid, deadline, self});
        const HANDLE thread = request ? CreateThread(nullptr, 0, ThreadMain, request.get(), 0, nullptr) : nullptr;
        if (thread)
        {
            request.release();
            CloseHandle(thread);
            return;
        }
        if (self)
            FreeLibrary(self);
        running = false;
    }
}
