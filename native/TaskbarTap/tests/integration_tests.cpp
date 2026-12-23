// Runs the real DLL against fake_taskbar.exe: loading into another process, XAML, every host and taskbar change.
//   integration_tests [--medium-target] [filter...]
// --medium-target: this program is elevated, the fake Explorer is not (WindowFix run as administrator).
#include "fake_taskbar.h"
#include "helpers.h"
#include "injector.h"
#include "protocol.h"

#include <memory>
#include <thread>

#include <psapi.h>
#include <winsafer.h>

using namespace helpers;

namespace
{
    bool mediumTarget = false;

    constexpr uint32_t kTint = 0x40102030;
    constexpr uint32_t kToolFill = 0xFF00CC00;
    constexpr LRESULT kOriginalLight = fake::Brush(fake::kSolid, fake::kLightFill);
    constexpr LRESULT kOriginalDark = fake::Brush(fake::kSolid, fake::kDarkFill);
    constexpr LRESULT kOriginalTopLine = fake::Brush(fake::kSolid, fake::kTopLineFill);
    constexpr LRESULT kOriginalDecoy = fake::Brush(fake::kSolid, fake::kDecoyFill);

    void Require(BOOL ok, const char* what)
    {
        if (!ok)
            throw std::runtime_error(std::string(what) + " failed, error " + std::to_string(GetLastError()));
    }

    // The token Windows gives programs that are not run as administrator.
    HANDLE MediumToken()
    {
        static const HANDLE token = [] {
            SAFER_LEVEL_HANDLE level = nullptr;
            Require(SaferCreateLevel(SAFER_SCOPEID_USER, SAFER_LEVELID_NORMALUSER, SAFER_LEVEL_OPEN, &level, nullptr),
                "SaferCreateLevel");
            HANDLE created = nullptr;
            Require(SaferComputeTokenFromLevel(level, nullptr, &created, 0, nullptr), "SaferComputeTokenFromLevel");
            SaferCloseLevel(level);

            SID_IDENTIFIER_AUTHORITY authority = SECURITY_MANDATORY_LABEL_AUTHORITY;
            PSID medium = nullptr;
            Require(AllocateAndInitializeSid(&authority, 1, SECURITY_MANDATORY_MEDIUM_RID, 0, 0, 0, 0, 0, 0, 0, &medium),
                "AllocateAndInitializeSid");
            TOKEN_MANDATORY_LABEL label{};
            label.Label.Attributes = SE_GROUP_INTEGRITY;
            label.Label.Sid = medium;
            Require(SetTokenInformation(created, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid(medium)),
                "SetTokenInformation");
            FreeSid(medium);
            return created;
        }();
        return token;
    }

    DWORD IntegrityOf(HANDLE process)
    {
        HANDLE token = nullptr;
        Require(OpenProcessToken(process, TOKEN_QUERY, &token), "OpenProcessToken");
        const Handle owner(token);
        alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[128];
        DWORD size = 0;
        Require(GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof(buffer), &size), "GetTokenInformation");
        const PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer)->Label.Sid;
        return *GetSidSubAuthority(sid, static_cast<DWORD>(*GetSidSubAuthorityCount(sid) - 1));
    }

    struct FakeTaskbar
    {
        HWND window;

        LRESULT Ask(UINT message, WPARAM w = 0) const
        {
            DWORD_PTR reply = 0;
            Require(SendMessageTimeoutW(window, message, w, 0, SMTO_NORMAL, 10000, &reply) != 0, "asking the fake taskbar");
            return static_cast<LRESULT>(reply);
        }
        LRESULT Fill() const { return Ask(fake::kQueryBrush, fake::kFill); }
        LRESULT TopLine() const { return Ask(fake::kQueryBrush, fake::kTopLine); }
        LRESULT Decoy() const { return Ask(fake::kQueryBrush, fake::kDecoy); }
        void SetFill(uint32_t argb) const { PostMessageW(window, fake::kSetFill, 0, argb); }
        void SetTheme(bool light) const { PostMessageW(window, fake::kSetTheme, light ? 1 : 0, 0); }
        void StartTool(uint32_t argb) const { Do(fake::kToolStart, 0, argb); }
        void StopTool(bool insists = false) const { Do(fake::kToolStop, insists ? 1 : 0, 0); }
        // Returns once the change has been made.
        void Do(UINT message, WPARAM w, LPARAM l) const
        {
            PostMessageW(window, message, w, l);
            Ask(fake::kIsLoaded);
        }
        void Remove(bool endThread = false) const { PostMessageW(window, fake::kRemove, endThread ? 1 : 0, 0); }

        void ExpectFill(LRESULT expected) const
        {
            WaitUntil([&] { return Fill() == expected; });
            CHECK_EQ(expected, Fill());
        }
        void ExpectTopLine(LRESULT expected) const
        {
            WaitUntil([&] { return TopLine() == expected; });
            CHECK_EQ(expected, TopLine());
        }
    };

    struct FakeExplorer
    {
        Child process;
        HWND tray = nullptr;

        explicit FakeExplorer(const std::wstring& options = L"")
            : process(L"\"" + ExeFolder() + L"fake_taskbar.exe\" " + options, mediumTarget ? MediumToken() : nullptr)
        {
            if (!WaitUntil([&] { return (tray = FindWindowOf(process.pid, fake::kTrayClass)) != nullptr || !process.Alive(); }) ||
                !tray)
                throw std::runtime_error("fake_taskbar.exe did not start");
        }

        std::vector<FakeTaskbar> Taskbars() const
        {
            std::vector<FakeTaskbar> found;
            HWND window = nullptr;
            while ((window = FindWindowExW(nullptr, window, fake::kTaskbarClass, nullptr)) != nullptr)
            {
                DWORD owner = 0;
                GetWindowThreadProcessId(window, &owner);
                if (owner == process.pid)
                    found.push_back({window});
            }
            return found;
        }

        std::vector<FakeTaskbar> WaitForTaskbars(size_t count) const
        {
            std::vector<FakeTaskbar> found;
            if (!WaitUntil([&] {
                    found = Taskbars();
                    if (found.size() != count)
                        return false;
                    for (const FakeTaskbar& taskbar : found)
                        if (!taskbar.Ask(fake::kIsLoaded))
                            return false;
                    return true;
                }))
                throw std::runtime_error("the fake taskbars did not load; found " + std::to_string(found.size()));
            return found;
        }

        FakeTaskbar First() const { return WaitForTaskbars(1).front(); }

        HRESULT Attach(DWORD timeoutMs = 15000) const
        {
            return Dll::Get().Attach(tray, GetCurrentProcessId(), timeoutMs);
        }

        LRESULT RemovedShapesAlive() const { return FakeTaskbar{tray}.Ask(fake::kRemovedAlive); }

        // Adds and removes `count` elements; returns how many KB the process grew.
        long long Churn(size_t count) const
        {
            const auto rounds = [&] { return reinterpret_cast<uintptr_t>(GetPropW(tray, fake::kChurnDone)); };
            const long long before = PrivateKb();
            const uintptr_t done = rounds();
            PostMessageW(tray, fake::kChurn, count, 0);
            CHECK(WaitUntil([&] { return rounds() == done + 1; }, 120000));
            return PrivateKb() - before;
        }

        long long PrivateKb() const
        {
            const Handle handle(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, process.pid));
            PROCESS_MEMORY_COUNTERS_EX counters{sizeof(counters)};
            Require(GetProcessMemoryInfo(handle, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)),
                "GetProcessMemoryInfo");
            return static_cast<long long>(counters.PrivateUsage / 1024);
        }

        ULONGLONG CpuMs() const
        {
            FILETIME created, exited, kernel, user;
            Require(GetProcessTimes(process.process, &created, &exited, &kernel, &user), "GetProcessTimes");
            const auto ticks = [](const FILETIME& t) { return (static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
            return (ticks(kernel) + ticks(user)) / 10000;
        }
    };

    void Apply(uint32_t style, uint32_t argb, bool hideTopLine)
    {
        const WfTaskbarAppearance look = Look(style, argb, hideTopLine);
        CHECK_EQ(S_OK, Dll::Get().Apply(&look));
    }

    void ApplyTo(const FakeTaskbar& taskbar, uint32_t style, uint32_t argb, bool hideTopLine)
    {
        const WfTaskbarAppearance look = Look(style, argb, hideTopLine);
        CHECK_EQ(S_OK, Dll::Get().ApplyTo(taskbar.window, &look));
    }

    // The window of a taskbar whose content only shows up fake::kEmptyMs later.
    FakeTaskbar AddEmptyTaskbar(const FakeExplorer& explorer, const FakeTaskbar& first)
    {
        PostMessageW(explorer.tray, fake::kAddTaskbar, 2, 0);
        std::vector<FakeTaskbar> found;
        CHECK(WaitUntil([&] { return (found = explorer.Taskbars()).size() == 2; }));
        const FakeTaskbar empty = found[0].window == first.window ? found[1] : found[0];
        CHECK_EQ(0, empty.Ask(fake::kIsLoaded));
        return empty;
    }

    // TranslucentTB's DLL, by its name. The real one is in Explorer before the tool touches the taskbar, and never leaves.
    void LoadToolDll(const FakeExplorer& explorer)
    {
        const std::wstring folder = ExeFolder() + L"other tool\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        CHECK(CopyFileW((ExeFolder() + L"other_tap.dll").c_str(), (folder + L"ExplorerTAP.dll").c_str(), FALSE) ||
              GetLastError() == ERROR_SHARING_VIOLATION);
        CHECK_EQ(S_OK, ConnectToXaml(explorer.process.pid, folder + L"ExplorerTAP.dll", fake::kOtherTapClsid));
        CHECK(WaitUntil([&] { return GetPropW(explorer.tray, fake::kOtherTapReady) != nullptr; }));
    }

    int CountServers(DWORD pid)
    {
        int count = 0;
        HWND window = nullptr;
        while ((window = FindWindowExW(HWND_MESSAGE, window, wf::kServerClass, nullptr)) != nullptr)
        {
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            count += owner == pid ? 1 : 0;
        }
        return count;
    }
}

// The stand-in itself has to be right before anything else means something.
TEST(Fake_StartsWithItsOwnColours)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(kOriginalLight, taskbar.Fill());
    CHECK_EQ(kOriginalTopLine, taskbar.TopLine());
    CHECK_EQ(kOriginalDecoy, taskbar.Decoy());
    taskbar.SetTheme(false);
    taskbar.ExpectFill(kOriginalDark);
}

TEST(Fake_RunsAtTheAskedIntegrityLevel)
{
    FakeExplorer explorer;
    const DWORD own = IntegrityOf(GetCurrentProcess());
    const DWORD target = IntegrityOf(explorer.process.process);
    printf("       this program: 0x%lX, fake Explorer: 0x%lX\n", own, target);
    if (mediumTarget)
    {
        CHECK_EQ(static_cast<DWORD>(SECURITY_MANDATORY_HIGH_RID), own);
        CHECK_EQ(static_cast<DWORD>(SECURITY_MANDATORY_MEDIUM_RID), target);
    }
    else
        CHECK_EQ(own, target);
}

TEST(Clear_ReplacesOnlyTheTaskbarBackground)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    CHECK_EQ(kOriginalTopLine, taskbar.TopLine());
    CHECK_EQ(kOriginalDecoy, taskbar.Decoy());
}

TEST(TopLine_HidesAndComesBack)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, true);
    taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
    Apply(WfTaskbarStyle_Clear, kTint, false);
    taskbar.ExpectTopLine(kOriginalTopLine);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
}

TEST(Glass_IsAcrylicWithTheTintAsFallback)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Glass, kTint, false);
    taskbar.ExpectFill(fake::Brush(fake::kAcrylic, kTint));
    CHECK_EQ(static_cast<LRESULT>(kTint), taskbar.Ask(fake::kQueryFallback));
    Apply(WfTaskbarStyle_Glass, 0xC0FFFFFF, false);
    taskbar.ExpectFill(fake::Brush(fake::kAcrylic, 0xC0FFFFFF));
    Apply(WfTaskbarStyle_Clear, 0, false);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, 0));
}

TEST(Blur_IsAcrylicThatTakesItsBrightnessFromTheTint)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Blur, kTint, true);
    taskbar.ExpectFill(fake::Brush(fake::kBlur, kTint));
    taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
    CHECK_EQ(static_cast<LRESULT>(kTint), taskbar.Ask(fake::kQueryFallback));
    Apply(WfTaskbarStyle_Blur, 0, true);
    taskbar.ExpectFill(fake::Brush(fake::kBlur, 0));
    Apply(WfTaskbarStyle_Blur, 0xC0FFFFFF, true); // same brush, other strength
    taskbar.ExpectFill(fake::Brush(fake::kBlur, 0xC0FFFFFF));
    Apply(WfTaskbarStyle_Glass, kTint, true);
    taskbar.ExpectFill(fake::Brush(fake::kAcrylic, kTint));
}

TEST(Normal_IsWindowsFillWithOrWithoutTheTopLine)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Normal, kTint, true);
    taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
    CHECK_EQ(kOriginalLight, taskbar.Fill());
    Apply(WfTaskbarStyle_Clear, kTint, true);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    Apply(WfTaskbarStyle_Normal, kTint, false);
    taskbar.ExpectFill(kOriginalLight);
    taskbar.ExpectTopLine(kOriginalTopLine);
}

TEST(ApplyTo_GivesEachTaskbarItsOwnLook)
{
    FakeExplorer explorer;
    explorer.First();
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0); // same UI thread, like the taskbars of a second monitor
    explorer.WaitForTaskbars(2);
    PostMessageW(explorer.tray, fake::kAddTaskbar, 1, 0); // UI thread of its own
    const std::vector<FakeTaskbar> all = explorer.WaitForTaskbars(3);
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, 0x10000000, false);
    ApplyTo(all[0], WfTaskbarStyle_Clear, 0x20000000, true);
    ApplyTo(all[1], WfTaskbarStyle_Normal, 0, true);
    all[0].ExpectFill(fake::Brush(fake::kSolid, 0x20000000));
    all[0].ExpectTopLine(fake::Brush(fake::kSolid, 0));
    all[1].ExpectTopLine(fake::Brush(fake::kSolid, 0));
    all[1].ExpectFill(kOriginalLight);
    all[2].ExpectFill(fake::Brush(fake::kSolid, 0x10000000));
    CHECK_EQ(kOriginalTopLine, all[2].TopLine());

    ApplyTo(all[2], WfTaskbarStyle_Blur, kTint, false);
    all[2].ExpectFill(fake::Brush(fake::kBlur, kTint));
    CHECK_EQ(fake::Brush(fake::kSolid, 0x20000000), all[0].Fill());

    // The next Apply sets every taskbar again, even when it brings the same look as the one before.
    Apply(WfTaskbarStyle_Clear, 0x10000000, false);
    for (const FakeTaskbar& taskbar : all)
    {
        taskbar.ExpectFill(fake::Brush(fake::kSolid, 0x10000000));
        taskbar.ExpectTopLine(kOriginalTopLine);
    }
}

TEST(ApplyTo_NewTaskbarsGetTheLookForAll)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, 0x10000000, false);
    ApplyTo(first, WfTaskbarStyle_Clear, 0x20000000, false);
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    for (const FakeTaskbar& taskbar : explorer.WaitForTaskbars(2))
        taskbar.ExpectFill(fake::Brush(fake::kSolid, taskbar.window == first.window ? 0x20000000 : 0x10000000));
}

TEST(ApplyTo_BeforeTheTaskbarIsDrawn_IsKept)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, 0x10000000, false);
    const FakeTaskbar second = AddEmptyTaskbar(explorer, first);
    ApplyTo(second, WfTaskbarStyle_Clear, 0x20000000, false);
    explorer.WaitForTaskbars(2);
    second.ExpectFill(fake::Brush(fake::kSolid, 0x20000000));
    first.ExpectFill(fake::Brush(fake::kSolid, 0x10000000));
}

TEST(ApplyTo_BeforeTheTaskbarIsDrawn_EndsWithApply)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    const FakeTaskbar second = AddEmptyTaskbar(explorer, first);
    ApplyTo(second, WfTaskbarStyle_Clear, 0x20000000, false);
    Apply(WfTaskbarStyle_Clear, 0x10000000, false);
    explorer.WaitForTaskbars(2);
    second.ExpectFill(fake::Brush(fake::kSolid, 0x10000000));
}

TEST(ApplyTo_BeforeTheTaskbarIsDrawn_EndsWithRestore)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    const FakeTaskbar second = AddEmptyTaskbar(explorer, first);
    ApplyTo(second, WfTaskbarStyle_Clear, 0x20000000, true);
    CHECK_EQ(S_OK, Dll::Get().Restore());
    explorer.WaitForTaskbars(2);
    Sleep(300);
    CHECK_EQ(kOriginalLight, second.Fill());
    CHECK_EQ(kOriginalTopLine, second.TopLine());
    // Not only late: the taskbar does react to a look of its own now.
    ApplyTo(second, WfTaskbarStyle_Clear, 0x20000000, false);
    second.ExpectFill(fake::Brush(fake::kSolid, 0x20000000));
    CHECK_EQ(kOriginalLight, first.Fill());
}

TEST(ApplyTo_TaskbarClosedBeforeItIsDrawn_IsForgotten)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, 0x10000000, false);
    const FakeTaskbar gone = AddEmptyTaskbar(explorer, first);
    ApplyTo(gone, WfTaskbarStyle_Clear, 0x20000000, false);
    PostMessageW(gone.window, WM_CLOSE, 0, 0);
    CHECK(WaitUntil([&] { return !IsWindow(gone.window); }));
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 0x20000000, false);
    CHECK_EQ(kNotFound, Dll::Get().ApplyTo(gone.window, &look));
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    for (const FakeTaskbar& taskbar : explorer.WaitForTaskbars(2))
        taskbar.ExpectFill(fake::Brush(fake::kSolid, 0x10000000));
}

TEST(ApplyTo_NotATaskbar_IsNotFound)
{
    FakeExplorer explorer;
    explorer.First();
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    const std::vector<FakeTaskbar> both = explorer.WaitForTaskbars(2);
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 0x20000000, false);
    CHECK_EQ(kNotFound, Dll::Get().ApplyTo(explorer.tray, &look)); // a window of Explorer, but no taskbar
    CHECK_EQ(kNotFound, Dll::Get().ApplyTo(GetDesktopWindow(), &look));
    both[0].Remove();
    explorer.WaitForTaskbars(1);
    CHECK_EQ(kNotFound, Dll::Get().ApplyTo(both[0].window, &look));
    both[1].ExpectFill(fake::Brush(fake::kSolid, kTint));
    FakeExplorer other;
    CHECK_EQ(kNotFound, Dll::Get().ApplyTo(other.First().window, &look)); // a taskbar of another process
}

TEST(ApplyTo_AfterATaskbarWasReplaced_ReachesTheNewOne)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, 0x10000000, false);
    for (int i = 0; i < 3; ++i) // the notebook leaves its dock and comes back
    {
        PostMessageW(explorer.tray, fake::kAddTaskbar, i % 2, 0); // on the same UI thread and on one of its own
        const std::vector<FakeTaskbar> both = explorer.WaitForTaskbars(2);
        const FakeTaskbar second = both[0].window == first.window ? both[1] : both[0];
        second.ExpectFill(fake::Brush(fake::kSolid, 0x10000000));
        ApplyTo(second, WfTaskbarStyle_Clear, 0x20000000, false);
        second.ExpectFill(fake::Brush(fake::kSolid, 0x20000000));
        CHECK_EQ(fake::Brush(fake::kSolid, 0x10000000), first.Fill());
        second.Remove(i % 2 != 0);
        explorer.WaitForTaskbars(1);
    }
}

// Which taskbar a background belongs to may be impossible to tell. That must neither stop the others nor last longer
// than that background.
TEST(ApplyTo_BackgroundWithoutATaskbar_DoesNotStopTheOthers)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, 0x10000000, false);
    PostMessageW(explorer.tray, fake::kAddTaskbar, 3, 0);
    FakeTaskbar odd{};
    CHECK(WaitUntil([&] {
        odd.window = FindWindowOf(explorer.process.pid, fake::kOddClass);
        return odd.window && odd.Ask(fake::kIsLoaded);
    }));
    odd.ExpectFill(fake::Brush(fake::kSolid, 0x10000000)); // it follows the look for all
    ApplyTo(first, WfTaskbarStyle_Clear, 0x20000000, false);
    first.ExpectFill(fake::Brush(fake::kSolid, 0x20000000));
    CHECK_EQ(fake::Brush(fake::kSolid, 0x10000000), odd.Fill());

    const FakeTaskbar second = AddEmptyTaskbar(explorer, first);
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 0x30000000, false);
    CHECK_EQ(E_FAIL, Dll::Get().ApplyTo(second.window, &look)); // the background might be the one of this taskbar
    odd.Remove();
    CHECK(WaitUntil([&] { return !IsWindow(odd.window); }));
    explorer.WaitForTaskbars(2);
    second.ExpectFill(fake::Brush(fake::kSolid, 0x30000000)); // remembered all the same
    CHECK_EQ(S_OK, Dll::Get().ApplyTo(second.window, &look));
}

TEST(EveryLook_CanBeRestored)
{
    FakeExplorer explorer;
    explorer.First();
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    const std::vector<FakeTaskbar> both = explorer.WaitForTaskbars(2);
    CHECK_EQ(S_OK, explorer.Attach());
    constexpr uint32_t kStyles[] = {WfTaskbarStyle_Clear, WfTaskbarStyle_Glass, WfTaskbarStyle_Blur, WfTaskbarStyle_Normal};
    for (const uint32_t all : kStyles)
        for (const uint32_t one : kStyles)
        {
            Apply(all, kTint, true);
            ApplyTo(both[0], one, 0x20000000, true);
            both[0].ExpectTopLine(fake::Brush(fake::kSolid, 0));
            both[1].ExpectTopLine(fake::Brush(fake::kSolid, 0));
            CHECK_EQ(S_OK, Dll::Get().Restore());
            for (const FakeTaskbar& taskbar : both)
            {
                taskbar.ExpectTopLine(kOriginalTopLine);
                taskbar.ExpectFill(kOriginalLight);
            }
        }
    ApplyTo(both[0], WfTaskbarStyle_Clear, kTint, false);
    both[0].ExpectFill(fake::Brush(fake::kSolid, kTint));
    CHECK_EQ(kOriginalLight, both[1].Fill());
}

TEST(HostKilled_AlsoEndsTheLookOfASingleTaskbar)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    const std::vector<FakeTaskbar> both = explorer.WaitForTaskbars(2);
    Host host(explorer.tray, 0x10000000, first.window);
    for (const FakeTaskbar& taskbar : both)
        taskbar.ExpectFill(fake::Brush(fake::kSolid, taskbar.window == first.window ? kSingleTint : 0x10000000));
    host.child.Kill();
    for (const FakeTaskbar& taskbar : both)
        taskbar.ExpectFill(kOriginalLight);
}

TEST(ChangingTheLook_NeverShowsTheOriginal)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    PostMessageW(taskbar.window, fake::kWatchFill, 0, 0);
    for (int i = 0; i < 10; ++i)
    {
        ApplyTo(taskbar, WfTaskbarStyle_Glass, kTint, false);
        taskbar.ExpectFill(fake::Brush(fake::kAcrylic, kTint));
        ApplyTo(taskbar, WfTaskbarStyle_Blur, kTint, false);
        taskbar.ExpectFill(fake::Brush(fake::kBlur, kTint));
        ApplyTo(taskbar, WfTaskbarStyle_Clear, kTint, false);
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    }
    printf("       30 changes of style: Fill changed %lld times, %lld times to the original\n",
        static_cast<long long>(taskbar.Ask(fake::kFillChanges)), static_cast<long long>(taskbar.Ask(fake::kOriginalsShown)));
    CHECK(taskbar.Ask(fake::kFillChanges) >= 30);
    CHECK_EQ(0, taskbar.Ask(fake::kOriginalsShown));
}

TEST(ChangingTheLookOften_DoesNotLeak)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    const auto change = [&](int times) {
        for (int i = 0; i < times; ++i)
        {
            constexpr uint32_t kStyles[] = {WfTaskbarStyle_Clear, WfTaskbarStyle_Glass, WfTaskbarStyle_Blur};
            constexpr fake::Kind kKinds[] = {fake::kSolid, fake::kAcrylic, fake::kBlur};
            ApplyTo(taskbar, kStyles[i % 3], kTint, i % 2 == 0);
            const ULONGLONG deadline = GetTickCount64() + 5000;
            while (taskbar.Fill() != fake::Brush(kKinds[i % 3], kTint) && GetTickCount64() < deadline)
                Sleep(1);
            CHECK_EQ(fake::Brush(kKinds[i % 3], kTint), taskbar.Fill());
        }
    };
    change(300);
    const long long before = explorer.PrivateKb();
    change(900);
    const long long grown = explorer.PrivateKb() - before;
    printf("       900 changes of style: %lld KB\n", grown);
    CHECK(grown < 3 * 1024);
}

TEST(Restore_BringsBothPartsBack)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Glass, kTint, true);
    taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
    CHECK_EQ(S_OK, Dll::Get().Restore());
    taskbar.ExpectFill(kOriginalLight);
    taskbar.ExpectTopLine(kOriginalTopLine);
    // Still attached: the switch can be turned on again.
    Apply(WfTaskbarStyle_Clear, kTint, false);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
}

TEST(WindowsChangingTheFill_KeepsOurLookAndBecomesTheOriginal)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    for (uint32_t windowsColour : {0xFF0000AAu, 0xFF0000BBu})
    {
        taskbar.SetFill(windowsColour);
        taskbar.Ask(fake::kIsLoaded); // the posted change has been made
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
        Sleep(200);
        CHECK_EQ(fake::Brush(fake::kSolid, kTint), taskbar.Fill());
    }
    CHECK_EQ(S_OK, Dll::Get().Restore());
    taskbar.ExpectFill(fake::Brush(fake::kSolid, 0xFF0000BB));
}

TEST(ThemeChange_KeepsOurLookAndRestoresToTheNewTheme)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    taskbar.SetTheme(false);
    taskbar.Ask(fake::kIsLoaded);
    Sleep(200);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    CHECK_EQ(S_OK, Dll::Get().Restore());
    taskbar.ExpectFill(kOriginalDark);
    // The original still follows the theme by itself.
    taskbar.SetTheme(true);
    taskbar.ExpectFill(kOriginalLight);
}

TEST(NewTaskbars_GetTheLastLook)
{
    FakeExplorer explorer;
    explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, true);
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0); // same UI thread
    explorer.WaitForTaskbars(2);
    PostMessageW(explorer.tray, fake::kAddTaskbar, 1, 0); // UI thread of its own
    for (const FakeTaskbar& taskbar : explorer.WaitForTaskbars(3))
    {
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
        taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
        CHECK_EQ(kOriginalDecoy, taskbar.Decoy());
    }
    CHECK_EQ(S_OK, Dll::Get().Restore());
    for (const FakeTaskbar& taskbar : explorer.Taskbars())
    {
        taskbar.ExpectFill(kOriginalLight);
        taskbar.ExpectTopLine(kOriginalTopLine);
    }
}

TEST(RemovedTaskbar_LeavesTheOthersWorking)
{
    FakeExplorer explorer;
    explorer.First();
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    const std::vector<FakeTaskbar> both = explorer.WaitForTaskbars(2);
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, true);
    both[0].ExpectFill(fake::Brush(fake::kSolid, kTint));
    both[1].ExpectFill(fake::Brush(fake::kSolid, kTint));
    both[0].Remove();
    explorer.WaitForTaskbars(1);
    Apply(WfTaskbarStyle_Clear, 0x80000000, true);
    both[1].ExpectFill(fake::Brush(fake::kSolid, 0x80000000));
    CHECK_EQ(S_OK, Dll::Get().Restore());
    both[1].ExpectFill(kOriginalLight);
    WaitUntil([&] { return explorer.RemovedShapesAlive() == 0; }, 3000);
    CHECK_EQ(0, explorer.RemovedShapesAlive()); // nothing in the DLL keeps the closed taskbar in memory
    CHECK(explorer.process.Alive());
}

TEST(HostKilled_BringsTheOriginalBack)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    Host host(explorer.tray, kTint);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    host.child.Kill();
    taskbar.ExpectFill(kOriginalLight);
}

TEST(HostReplaced_OnlyTheNewestCounts)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    Host older(explorer.tray, 0x10000000);
    Host newer(explorer.tray, kTint);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    const auto staysNew = [&] {
        Sleep(300);
        CHECK_EQ(fake::Brush(fake::kSolid, kTint), taskbar.Fill());
    };
    older.RestoreTooLate();
    staysNew();
    older.ApplyTooLate();
    staysNew();
    older.child.Kill();
    staysNew();
    newer.child.Kill();
    taskbar.ExpectFill(kOriginalLight);
}

TEST(AttachAgain_ReusesTheLoadedDll)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    const ULONGLONG start = GetTickCount64();
    CHECK_EQ(S_OK, explorer.Attach());
    CHECK(GetTickCount64() - start < 500);

    // Another WindowFix build with the same API version, in its own folder.
    const std::wstring folder = ExeFolder() + L"other build\\";
    CreateDirectoryW(folder.c_str(), nullptr);
    CHECK(CopyFileW((ExeFolder() + L"WindowFixTaskbar.dll").c_str(), (folder + L"WindowFixTaskbar.dll").c_str(), FALSE) ||
          GetLastError() == ERROR_SHARING_VIOLATION);
    Dll other(folder + L"WindowFixTaskbar.dll");
    CHECK_EQ(S_OK, other.Attach(explorer.tray, GetCurrentProcessId(), 15000));
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, kTint, false);
    CHECK_EQ(S_OK, other.Apply(&look));
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    CHECK_EQ(1, CountServers(explorer.process.pid));
}

// Tools like ours leave their DLL in Explorer when they close. Ours has to work next to it.
TEST(AnotherToolsDllInExplorer_DoesNotStopOurs)
{
    FakeExplorer explorer;
    explorer.First();
    CHECK_EQ(S_OK, ConnectToXaml(explorer.process.pid, ExeFolder() + L"other_tap.dll", fake::kOtherTapClsid));
    CHECK(WaitUntil([&] { return GetPropW(explorer.tray, fake::kOtherTapReady) != nullptr; }));

    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, true);
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    for (const FakeTaskbar& taskbar : explorer.WaitForTaskbars(2))
    {
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
        taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
    }
    CHECK_EQ(S_OK, Dll::Get().Restore());
    for (const FakeTaskbar& taskbar : explorer.Taskbars())
        taskbar.ExpectFill(kOriginalLight);
}

// XAML reports changes only to the newest connection, and Attach may connect again when Explorer was slow to answer.
TEST(ConnectedTwice_NewTaskbarsStillGetTheLook)
{
    FakeExplorer explorer;
    explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, true);
    CHECK_EQ(S_OK, ConnectToXaml(explorer.process.pid, ExeFolder() + L"WindowFixTaskbar.dll", wf::kTapClsid));
    Sleep(300);
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    for (const FakeTaskbar& taskbar : explorer.WaitForTaskbars(2))
    {
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
        taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
    }
    CHECK_EQ(1, CountServers(explorer.process.pid));
    CHECK_EQ(S_OK, Dll::Get().Restore());
    for (const FakeTaskbar& taskbar : explorer.Taskbars())
    {
        taskbar.ExpectFill(kOriginalLight);
        taskbar.ExpectTopLine(kOriginalTopLine);
    }
}

TEST(AttachWhileExplorerHangs_WorksOnALaterTry)
{
    FakeExplorer explorer;
    explorer.First();
    PostMessageW(explorer.tray, fake::kHang, 2500, 0);
    Sleep(50);
    CHECK_EQ(kTimedOut, explorer.Attach(700));
    CHECK_EQ(kTimedOut, explorer.Attach(700));
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    PostMessageW(explorer.tray, fake::kAddTaskbar, 0, 0);
    for (const FakeTaskbar& taskbar : explorer.WaitForTaskbars(2))
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
}

TEST(AttachRightAfterExplorerDied_StartsFresh)
{
    {
        FakeExplorer dying(L"--late 60000");
        std::thread later([&] {
            Sleep(300);
            dying.process.Kill();
        });
        const ULONGLONG start = GetTickCount64();
        const HRESULT result = dying.Attach(8000);
        later.join();
        CHECK(FAILED(result));
        CHECK(GetTickCount64() - start < 2000);
    }
    FakeExplorer explorer;
    CHECK_EQ(S_OK, explorer.Attach(5000));
}

// A tool that starts while our look shows takes it for the original one, and puts it there when it ends.
TEST(AnotherToolEndingAfterRestore_DoesNotLeaveOurLookBehind)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, true);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
    LoadToolDll(explorer);
    taskbar.StartTool(kToolFill);
    CHECK_EQ(S_OK, Dll::Get().Restore()); // what WindowFix does when it sees the other tool
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kToolFill));
    taskbar.ExpectTopLine(fake::Brush(fake::kSolid, kToolFill));
    taskbar.StopTool();
    taskbar.ExpectFill(kOriginalLight);
    taskbar.ExpectTopLine(kOriginalTopLine);
    // And again, now that the original had to be put back.
    Apply(WfTaskbarStyle_Glass, kTint, true);
    taskbar.ExpectFill(fake::Brush(fake::kAcrylic, kTint));
    taskbar.StartTool(kToolFill);
    CHECK_EQ(S_OK, Dll::Get().Restore());
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kToolFill));
    taskbar.StopTool();
    taskbar.ExpectFill(kOriginalLight);
    taskbar.ExpectTopLine(kOriginalTopLine);
}

TEST(AnotherToolEndingBeforeRestore_DoesNotLeaveOurLookBehind)
{
    // The look may stay the same, change its colour or change its kind while the other tool runs.
    constexpr uint32_t kStyles[] = {WfTaskbarStyle_Clear, WfTaskbarStyle_Clear, WfTaskbarStyle_Glass};
    constexpr uint32_t kTints[] = {kTint, 0x30000000, kTint};
    constexpr fake::Kind kKinds[] = {fake::kSolid, fake::kSolid, fake::kAcrylic};
    for (int i = 0; i < 3; ++i)
    {
        FakeExplorer explorer;
        const FakeTaskbar taskbar = explorer.First();
        CHECK_EQ(S_OK, explorer.Attach());
        Apply(WfTaskbarStyle_Clear, kTint, true);
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
        taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
        LoadToolDll(explorer);
        taskbar.StartTool(kToolFill);
        Apply(kStyles[i], kTints[i], true);
        taskbar.ExpectFill(fake::Brush(kKinds[i], kTints[i]));
        taskbar.StopTool();
        Sleep(200);
        taskbar.ExpectFill(fake::Brush(kKinds[i], kTints[i])); // still switched on
        taskbar.ExpectTopLine(fake::Brush(fake::kSolid, 0));
        CHECK_EQ(S_OK, Dll::Get().Restore());
        taskbar.ExpectFill(kOriginalLight);
        taskbar.ExpectTopLine(kOriginalTopLine);
    }
}

// The colours may have changed under our look before the other tool came.
TEST(AnotherToolEnding_BringsBackTheNewestOriginal)
{
    for (const bool theme : {false, true})
    {
        FakeExplorer explorer;
        const FakeTaskbar taskbar = explorer.First();
        CHECK_EQ(S_OK, explorer.Attach());
        Apply(WfTaskbarStyle_Clear, kTint, false);
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
        if (theme)
            taskbar.Do(fake::kSetTheme, 0, 0);
        else
            taskbar.Do(fake::kSetFill, 0, 0xFF0000AA);
        Sleep(200);
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
        LoadToolDll(explorer);
        taskbar.StartTool(kToolFill);
        Sleep(200);
        CHECK_EQ(S_OK, Dll::Get().Restore());
        taskbar.ExpectFill(fake::Brush(fake::kSolid, kToolFill));
        taskbar.StopTool();
        printf("       %s\n", theme ? "new theme" : "new colour");
        taskbar.ExpectFill(theme ? kOriginalDark : fake::Brush(fake::kSolid, 0xFF0000AA));
    }
}

TEST(AnotherToolInsistingOnOurOldLook_IsNotFoughtForEver)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    LoadToolDll(explorer);
    taskbar.StartTool(kToolFill);
    CHECK_EQ(S_OK, Dll::Get().Restore());
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kToolFill));
    taskbar.StopTool(true);
    CHECK(WaitUntil([&] { return taskbar.Ask(fake::kGuardCount) > 0; }));
    Sleep(1500);
    const LRESULT count = taskbar.Ask(fake::kGuardCount);
    Sleep(2500);
    printf("       repaired %lld times before giving in\n", static_cast<long long>(count));
    CHECK_EQ(count, taskbar.Ask(fake::kGuardCount));
}

// Two tools that both insist on their own fill must not repaint Explorer for ever.
TEST(AnotherToolGuardingTheFill_WinsInsteadOfFlickering)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    PostMessageW(taskbar.window, fake::kGuardFill, 0, 0xFF00CC00);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, 0xFF00CC00));
    Apply(WfTaskbarStyle_Clear, kTint, false);
    CHECK(WaitUntil([&] { return taskbar.Ask(fake::kGuardCount) > 0; }));
    Sleep(1500);
    const LRESULT count = taskbar.Ask(fake::kGuardCount);
    Sleep(700);
    printf("       repainted %lld times before giving in\n", static_cast<long long>(count));
    CHECK_EQ(count, taskbar.Ask(fake::kGuardCount));
    // A new request from the user tries again.
    Apply(WfTaskbarStyle_Clear, 0x20000000, false);
    CHECK(WaitUntil([&] { return taskbar.Ask(fake::kGuardCount) > count; }));
}

TEST(RestoreRightAfterApply_Wins)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    for (int i = 0; i < 20; ++i)
    {
        Apply(i % 2 ? WfTaskbarStyle_Clear : WfTaskbarStyle_Glass, kTint, true);
        CHECK_EQ(S_OK, Dll::Get().Restore());
    }
    Sleep(300);
    CHECK_EQ(kOriginalLight, taskbar.Fill());
    CHECK_EQ(kOriginalTopLine, taskbar.TopLine());
}

TEST(HostKilledWhileExplorerHangs_BringsTheOriginalBack)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    Host host(explorer.tray, kTint);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
    PostMessageW(explorer.tray, fake::kHang, 1000, 0);
    host.child.Kill();
    taskbar.ExpectFill(kOriginalLight);
}

TEST(UiThreadEnding_LeavesTheOthersWorking)
{
    FakeExplorer explorer;
    const FakeTaskbar first = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    for (int i = 0; i < 3; ++i)
    {
        PostMessageW(explorer.tray, fake::kAddTaskbar, 1, 0);
        for (const FakeTaskbar& taskbar : explorer.WaitForTaskbars(2))
        {
            taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
            if (taskbar.window != first.window)
                taskbar.Remove(true);
        }
        explorer.WaitForTaskbars(1);
    }
    Apply(WfTaskbarStyle_Clear, 0x70000000, false);
    first.ExpectFill(fake::Brush(fake::kSolid, 0x70000000));
    CHECK(explorer.process.Alive());
}

TEST(AttachDuringExplorerStart_WaitsForTheTaskbar)
{
    FakeExplorer explorer(L"--late 1500");
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    explorer.First().ExpectFill(fake::Brush(fake::kSolid, kTint));
}

TEST(ExplorerWithoutKnownTaskbar_TimesOut)
{
    FakeExplorer explorer(L"--no-taskbar");
    const FakeTaskbar window = explorer.First();
    const ULONGLONG start = GetTickCount64();
    CHECK_EQ(kTimedOut, explorer.Attach(2500));
    CHECK(GetTickCount64() - start < 5000);
    CHECK_EQ(1, CountServers(explorer.process.pid)); // the DLL did get there
    CHECK_EQ(kOriginalDecoy, window.Decoy());
    CHECK(explorer.process.Alive());
}

TEST(BusyExplorer_NeverBlocksTheCaller)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    PostMessageW(explorer.tray, fake::kHang, 3000, 0);
    Sleep(100);
    const ULONGLONG start = GetTickCount64();
    for (uint32_t i = 0; i < 300; ++i)
        Apply(WfTaskbarStyle_Clear, i << 24 >> 1, false);
    Apply(WfTaskbarStyle_Clear, kTint, false);
    const ULONGLONG took = GetTickCount64() - start;
    printf("       301 changes while Explorer hangs: %llu ms\n", took);
    CHECK(took < 1000);
    taskbar.ExpectFill(fake::Brush(fake::kSolid, kTint));
}

TEST(Idle_UsesNoCpu)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Glass, kTint, true);
    taskbar.ExpectFill(fake::Brush(fake::kAcrylic, kTint));
    Sleep(2000); // let start-up work and the acrylic cross-fade finish
    const ULONGLONG applied = explorer.CpuMs();
    Sleep(4000);
    const ULONGLONG whileApplied = explorer.CpuMs() - applied;
    CHECK_EQ(S_OK, Dll::Get().Restore());
    taskbar.ExpectFill(kOriginalLight);
    Sleep(1000);
    const ULONGLONG restored = explorer.CpuMs();
    Sleep(4000);
    const ULONGLONG whileRestored = explorer.CpuMs() - restored;
    printf("       CPU time in 4 s: %llu ms applied, %llu ms restored\n", whileApplied, whileRestored);
    CHECK(whileApplied < 80);
    CHECK(whileRestored < 80);
}

TEST(ElementsComingAndGoing_DoNotLeak)
{
    FakeExplorer explorer;
    const FakeTaskbar taskbar = explorer.First();
    explorer.Churn(5000);
    const long long without = explorer.Churn(20000);
    CHECK_EQ(S_OK, explorer.Attach());
    Apply(WfTaskbarStyle_Clear, kTint, false);
    explorer.Churn(5000);
    const long long with = explorer.Churn(20000);
    printf("       20000 elements: %lld KB without the DLL, %lld KB with it\n", without, with);
    CHECK(explorer.process.Alive());
    CHECK(with < without + 8 * 1024);
}

int wmain(int argc, wchar_t** argv)
{
    if (argc == kHostArguments && std::wstring(argv[1]) == L"--host")
        return RunHost(argv + 2);
    std::vector<std::wstring> filters;
    for (int i = 1; i < argc; ++i)
    {
        if (std::wstring(argv[i]) == L"--medium-target")
            mediumTarget = true;
        else
            filters.push_back(argv[i]);
    }
    return check::Run(filters);
}
