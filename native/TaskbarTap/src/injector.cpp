#include "injector.h"

#include <objbase.h>

#include <cstdio>
#include <memory>
#include <mutex>
#include <set>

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

        std::mutex lock;
        std::set<DWORD> connecting; // processes with an attempt under way; guarded by lock

        void Finished(DWORD pid)
        {
            const std::scoped_lock hold(lock);
            connecting.erase(pid);
        }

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
            // An Explorer that has just started may not have its XAML threads yet: keep trying until the deadline, or
            // until that Explorer ends.
            const HANDLE explorer = OpenProcess(SYNCHRONIZE, FALSE, request.pid);
            while (connect && explorer && !Connect(connect, request.pid, dllPath)
                && GetTickCount64() + 100 < request.deadline && WaitForSingleObject(explorer, 100) == WAIT_TIMEOUT)
            {
            }
            if (explorer)
                CloseHandle(explorer);
            FreeLibrary(xaml);
        }

        DWORD WINAPI ThreadMain(void* parameter)
        {
            std::unique_ptr<Request> request(static_cast<Request*>(parameter));
            const HMODULE self = request->self;
            const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            Work(*request);
            if (SUCCEEDED(apartment))
                CoUninitialize();
            Finished(request->pid);
            request.reset();
            // WindowFix may have freed the DLL meanwhile, so nothing of ours may run after this reference is gone.
            FreeLibraryAndExitThread(self, 0);
        }
    }

    bool LoadTapInto(DWORD pid, ULONGLONG deadline)
    {
        {
            const std::scoped_lock hold(lock);
            if (!connecting.insert(pid).second)
                return false; // it may hang in the XAML runtime and yet succeed
        }
        HMODULE self = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&ThreadMain), &self))
        {
            std::unique_ptr<Request> request(new (std::nothrow) Request{pid, deadline, self});
            if (const HANDLE thread = request ? CreateThread(nullptr, 0, ThreadMain, request.get(), 0, nullptr) : nullptr)
            {
                (void)request.release(); // now owned by the thread
                CloseHandle(thread);
                return true;
            }
            FreeLibrary(self);
        }
        Finished(pid);
        return false;
    }
}
