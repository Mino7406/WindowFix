// Things both test programs need: the DLL under test, child processes and waiting.
#pragma once

#include "check.h"
#include "wf_taskbar.h"

#include <string>
#include <utility>
#include <vector>

namespace helpers
{
    inline constexpr HRESULT kNotReady = HRESULT_FROM_WIN32(ERROR_NOT_READY);
    inline constexpr HRESULT kTimedOut = HRESULT_FROM_WIN32(WAIT_TIMEOUT);
    inline constexpr HRESULT kNotFound = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    inline constexpr HRESULT kOtherVersion = HRESULT_FROM_WIN32(ERROR_PRODUCT_VERSION);

    inline std::wstring ExeFolder()
    {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring text = path;
        return text.substr(0, text.find_last_of(L'\\') + 1);
    }

    inline std::wstring ExePath()
    {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        return path;
    }

    // The five exports, looked up by their plain names just like P/Invoke does.
    struct Dll
    {
        HMODULE module;
        decltype(&WfTaskbar_GetVersion) GetVersion;
        decltype(&WfTaskbar_Attach) Attach;
        decltype(&WfTaskbar_Apply) Apply;
        decltype(&WfTaskbar_ApplyTo) ApplyTo;
        decltype(&WfTaskbar_Restore) Restore;

        explicit Dll(const std::wstring& path = ExeFolder() + L"WindowFixTaskbar.dll")
        {
            module = LoadLibraryW(path.c_str());
            if (!module)
                throw std::runtime_error("cannot load WindowFixTaskbar.dll, error " + std::to_string(GetLastError()));
            Find(GetVersion, "WfTaskbar_GetVersion");
            Find(Attach, "WfTaskbar_Attach");
            Find(Apply, "WfTaskbar_Apply");
            Find(ApplyTo, "WfTaskbar_ApplyTo");
            Find(Restore, "WfTaskbar_Restore");
        }

        static Dll& Get()
        {
            static Dll dll;
            return dll;
        }

    private:
        template <typename F>
        void Find(F& function, const char* name)
        {
            function = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name)));
            if (!function)
                throw std::runtime_error(std::string("missing export ") + name);
        }
    };

    inline WfTaskbarAppearance Look(uint32_t style, uint32_t argb, bool hideTopLine)
    {
        return {sizeof(WfTaskbarAppearance), style, argb, hideTopLine ? 1u : 0u};
    }

    template <typename F>
    bool WaitUntil(F&& condition, DWORD timeoutMs = 10000)
    {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        while (!condition())
        {
            if (GetTickCount64() >= deadline)
                return false;
            Sleep(10);
        }
        return true;
    }

    struct Handle
    {
        HANDLE value = nullptr;
        Handle() = default;
        explicit Handle(HANDLE h) : value(h) {}
        Handle(Handle&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
        Handle& operator=(Handle&& other) noexcept
        {
            std::swap(value, other.value);
            return *this;
        }
        ~Handle()
        {
            if (value)
                CloseHandle(value);
        }
        operator HANDLE() const { return value; }
    };

    inline Handle InheritableEvent()
    {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        return Handle(CreateEventW(&inherit, FALSE, FALSE, nullptr));
    }

    // Every child dies with the test program, however that ends.
    inline HANDLE ChildJob()
    {
        static const HANDLE job = [] {
            HANDLE created = CreateJobObjectW(nullptr, nullptr);
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(created, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
            return created;
        }();
        return job;
    }

    struct Child
    {
        Handle process;
        DWORD pid = 0;

        // `token`: run as this token instead of our own.
        explicit Child(std::wstring commandLine, HANDLE token = nullptr)
        {
            STARTUPINFOW startup{sizeof(startup)};
            PROCESS_INFORMATION info{};
            const BOOL started = token ? CreateProcessAsUserW(token, nullptr, commandLine.data(), nullptr, nullptr, TRUE,
                                             CREATE_SUSPENDED, nullptr, nullptr, &startup, &info)
                                       : CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE,
                                             CREATE_SUSPENDED, nullptr, nullptr, &startup, &info);
            if (!started)
                throw std::runtime_error("cannot start a child process, error " + std::to_string(GetLastError()));
            AssignProcessToJobObject(ChildJob(), info.hProcess);
            ResumeThread(info.hThread);
            CloseHandle(info.hThread);
            process = Handle(info.hProcess);
            pid = info.dwProcessId;
        }
        Child(Child&&) = default;
        ~Child() { Kill(); }

        bool Alive() const { return WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }
        void Kill()
        {
            if (!process.value)
                return;
            TerminateProcess(process, 99);
            WaitForSingleObject(process, 5000);
        }
    };

    // Makes the XAML runtime of `pid` load a diagnostics DLL, the way ours and those of other tools get there.
    inline HRESULT ConnectToXaml(DWORD pid, const std::wstring& dllPath, const CLSID& tap)
    {
        using Connect = HRESULT(WINAPI*)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, CLSID, LPCWSTR);
        static const auto connect = reinterpret_cast<Connect>(reinterpret_cast<void*>(GetProcAddress(
            LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32), "InitializeXamlDiagnosticsEx")));
        return connect ? connect(L"VisualDiagConnection1", pid, L"", dllPath.c_str(), tap, nullptr) : E_NOTIMPL;
    }

    inline HWND FindWindowOf(DWORD pid, const wchar_t* className, HWND parent = nullptr)
    {
        HWND window = nullptr;
        while ((window = FindWindowExW(parent, window, className, nullptr)) != nullptr)
        {
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            if (owner == pid)
                return window;
        }
        return nullptr;
    }

    // Another WindowFix process: attaches, applies `argb`, gives `single` (if any) a look of its own, then waits. Ends only
    // when killed.
    inline constexpr uint32_t kSingleTint = 0x55AA5500;
    struct Host
    {
        Handle ready = InheritableEvent();
        Handle next = InheritableEvent();
        Child child;

        Host(HWND taskbar, uint32_t argb, HWND single = nullptr)
            : child(L"\"" + ExePath() + L"\" --host " + Number(taskbar) + L" " + std::to_wstring(argb) + L" " +
                  Number(ready.value) + L" " + Number(next.value) + L" " + Number(single))
        {
            WaitReady("attach and apply");
        }

        // Once another host has attached: this one calls Restore too late, then Apply and ApplyTo too late.
        // Fails unless the call says S_FALSE, "ignored, you are not the current host".
        void RestoreTooLate()
        {
            SetEvent(next);
            WaitReady("have its late Restore ignored");
        }
        void ApplyTooLate()
        {
            SetEvent(next);
            WaitReady("have its late Apply ignored");
        }

    private:
        static std::wstring Number(const void* value) { return std::to_wstring(reinterpret_cast<uintptr_t>(value)); }
        void WaitReady(const char* what)
        {
            HANDLE either[] = {ready.value, child.process.value};
            if (WaitForMultipleObjects(2, either, FALSE, 30000) == WAIT_OBJECT_0)
                return;
            DWORD result = 0;
            GetExitCodeProcess(child.process, &result);
            char text[120];
            sprintf_s(text, "the host process did not %s, it got 0x%08lX", what, result);
            throw std::runtime_error(text);
        }
    };

    // Arguments of `--host`, and its body. An unexpected result becomes the exit code.
    inline constexpr int kHostArguments = 7;
    inline int RunHost(wchar_t** args)
    {
        const auto handle = [&](int i) { return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(_wcstoui64(args[i], nullptr, 10))); };
        const HANDLE ready = handle(2), next = handle(3);
        const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, static_cast<uint32_t>(_wcstoui64(args[1], nullptr, 10)), false);
        Dll& dll = Dll::Get();
        if (const HRESULT result = dll.Attach(static_cast<HWND>(handle(0)), GetCurrentProcessId(), 15000); result != S_OK)
            return result;
        if (const HRESULT result = dll.Apply(&look); result != S_OK)
            return result;
        const WfTaskbarAppearance singleLook = Look(WfTaskbarStyle_Clear, kSingleTint, false);
        if (handle(4))
            if (const HRESULT result = dll.ApplyTo(static_cast<HWND>(handle(4)), &singleLook); result != S_OK)
                return result;
        SetEvent(ready);
        WaitForSingleObject(next, INFINITE);
        if (const HRESULT result = dll.Restore(); result != S_FALSE)
            return result;
        SetEvent(ready);
        WaitForSingleObject(next, INFINITE);
        if (const HRESULT result = dll.Apply(&look); result != S_FALSE)
            return result;
        if (const HRESULT result = dll.ApplyTo(static_cast<HWND>(handle(0)), &look); result != S_FALSE)
            return result;
        SetEvent(ready);
        Sleep(INFINITE);
        return 0;
    }
}
