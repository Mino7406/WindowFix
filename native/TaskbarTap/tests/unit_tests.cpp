// Tests that need neither Explorer nor XAML: argument checks, the channel and the host watch.
#include "brush_plan.h"
#include "helpers.h"
#include "looks.h"
#include "protocol.h"
#include "server.h"

#include <memory>
#include <mutex>
#include <thread>

using namespace helpers;

namespace
{
    constexpr wchar_t kPlainClass[] = L"WfPlainWindow";

    // Any window of a process will do as the "taskbar": only its process matters.
    HWND CreatePlainWindow(const wchar_t* className, WNDPROC proc)
    {
        WNDCLASSW definition{};
        definition.lpfnWndProc = proc;
        definition.hInstance = GetModuleHandleW(nullptr);
        definition.lpszClassName = className;
        RegisterClassW(&definition);
        return CreateWindowExW(0, className, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, definition.hInstance, nullptr);
    }

    void Pump()
    {
        MSG message;
        while (GetMessageW(&message, nullptr, 0, 0) > 0)
            DispatchMessageW(&message);
    }

    // What the server is asked to do, instead of a taskbar.
    struct FakeSink final : wf::TaskbarSink
    {
        std::mutex lock;
        wf::ServerState state = wf::ServerState::Ready;
        std::vector<WfTaskbarAppearance> applied;
        HWND known = nullptr; // the only window that counts as a taskbar
        std::vector<WfTaskbarAppearance> appliedToKnown;
        int restores = 0;

        wf::ServerState State() override
        {
            std::scoped_lock hold(lock);
            return state;
        }
        void Apply(const WfTaskbarAppearance& look) override
        {
            std::scoped_lock hold(lock);
            applied.push_back(look);
        }
        wf::Reply ApplyTo(HWND taskbar, const WfTaskbarAppearance& look) override
        {
            std::scoped_lock hold(lock);
            if (taskbar != known)
                return wf::Reply::NoSuchTaskbar;
            appliedToKnown.push_back(look);
            return wf::Reply::Done;
        }
        void Restore() override
        {
            std::scoped_lock hold(lock);
            ++restores;
        }

        int Restores()
        {
            std::scoped_lock hold(lock);
            return restores;
        }
        size_t Applies()
        {
            std::scoped_lock hold(lock);
            return applied.size();
        }
        void Reset(wf::ServerState newState = wf::ServerState::Ready)
        {
            std::scoped_lock hold(lock);
            state = newState;
            applied.clear();
            known = nullptr;
            appliedToKnown.clear();
            restores = 0;
        }
    };

    // The server runs for the rest of the program, as it does in Explorer.
    struct Server
    {
        FakeSink sink;
        HWND taskbar = nullptr;
        HWND window = nullptr;

        Server()
        {
            std::thread([this] {
                taskbar = CreatePlainWindow(kPlainClass, DefWindowProcW);
                Pump();
            }).detach();
            std::thread([this] {
                wf::TaskbarServer server(sink);
                server.Run();
            }).detach();
            if (!WaitUntil([this] {
                    window = FindWindowOf(GetCurrentProcessId(), wf::kServerClass, HWND_MESSAGE);
                    return window != nullptr && taskbar != nullptr;
                }, 3000))
                throw std::runtime_error("the server window never appeared");
        }

        // Once this returns, the server has handled everything that was signalled or sent before.
        void Settle() const
        {
            DWORD_PTR reply = 0;
            CHECK(SendMessageTimeoutW(window, wf::kMsgHello, 0, 0, SMTO_NORMAL, 5000, &reply) != 0);
        }

        static Server& Get()
        {
            static Server* server = new Server();
            server->Settle(); // a host killed by the previous test still counts for that test
            server->sink.Reset();
            return *server;
        }
    };

    // A DLL of another version that is still in Explorer. All it says is its version.
    uint32_t otherVersion = 0;

    LRESULT CALLBACK OtherServerProc(HWND window, UINT message, WPARAM w, LPARAM l)
    {
        if (message == wf::kMsgHello)
            return wf::MakeHello(otherVersion, wf::ServerState::Ready);
        return DefWindowProcW(window, message, w, l);
    }

    HWND WaitForPlainWindow(const Child& child)
    {
        HWND window = nullptr;
        CHECK(WaitUntil([&] { return (window = FindWindowOf(child.pid, kPlainClass, HWND_MESSAGE)) != nullptr; }));
        return window;
    }
}

TEST(Appearance_Is16Bytes)
{
    CHECK_EQ(16u, sizeof(WfTaskbarAppearance));
}

TEST(GetVersion_IsTheOneOfTheHeader)
{
    uint32_t version = 0;
    CHECK_EQ(S_OK, Dll::Get().GetVersion(&version));
    CHECK_EQ(WF_TASKBAR_API_VERSION, version);
}

TEST(GetVersion_Null_IsInvalid)
{
    CHECK_EQ(E_INVALIDARG, Dll::Get().GetVersion(nullptr));
}

TEST(Attach_NullTaskbar_IsInvalid)
{
    CHECK_EQ(E_INVALIDARG, Dll::Get().Attach(nullptr, GetCurrentProcessId(), 100));
}

TEST(Attach_NoHost_IsInvalid)
{
    CHECK_EQ(E_INVALIDARG, Dll::Get().Attach(GetDesktopWindow(), 0, 100));
}

TEST(Apply_Null_IsInvalid)
{
    CHECK_EQ(E_INVALIDARG, Dll::Get().Apply(nullptr));
}

TEST(Apply_WrongSize_IsInvalid)
{
    WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 0, false);
    look.size = 12;
    CHECK_EQ(E_INVALIDARG, Dll::Get().Apply(&look));
    look.size = 20;
    CHECK_EQ(E_INVALIDARG, Dll::Get().Apply(&look));
}

TEST(Apply_UnknownStyle_IsInvalid)
{
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Normal + 1, 0, false);
    CHECK_EQ(E_INVALIDARG, Dll::Get().Apply(&look));
}

TEST(ApplyTo_InvalidArguments)
{
    WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 0, false);
    CHECK_EQ(E_INVALIDARG, Dll::Get().ApplyTo(nullptr, &look));
    CHECK_EQ(E_INVALIDARG, Dll::Get().ApplyTo(GetDesktopWindow(), nullptr));
    look.style = WfTaskbarStyle_Normal + 1;
    CHECK_EQ(E_INVALIDARG, Dll::Get().ApplyTo(GetDesktopWindow(), &look));
    look = Look(WfTaskbarStyle_Clear, 0, false);
    look.size = 12;
    CHECK_EQ(E_INVALIDARG, Dll::Get().ApplyTo(GetDesktopWindow(), &look));
}

TEST(BeforeAttach_ApplyAndRestore_AreNotReady)
{
    // A copy of the DLL, so it cannot have been attached by another test.
    const std::wstring copy = ExeFolder() + L"never_attached.dll";
    CHECK(CopyFileW((ExeFolder() + L"WindowFixTaskbar.dll").c_str(), copy.c_str(), FALSE));
    Dll dll(copy);
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 0, false);
    CHECK_EQ(kNotReady, dll.Apply(&look));
    CHECK_EQ(kNotReady, dll.ApplyTo(GetDesktopWindow(), &look));
    CHECK_EQ(kNotReady, dll.Restore());
}

TEST(Names_OnlyTheTwoTaskbarShapesCount)
{
    CHECK(wf::PartFromName(L"BackgroundFill") == wf::Part::Background);
    CHECK(wf::PartFromName(L"BackgroundStroke") == wf::Part::TopLine);
    CHECK(!wf::PartFromName(L"").has_value());
    CHECK(!wf::PartFromName(L"BackgroundFill2").has_value());
    CHECK(!wf::PartFromName(L"backgroundfill").has_value());
}

TEST(Brushes_Clear_IsTheTintAsItIs)
{
    CHECK(wf::PlanBrush(wf::Part::Background, Look(WfTaskbarStyle_Clear, 0x40FFFFFF, false)) ==
          (wf::BrushPlan{wf::BrushKind::Solid, 0x40FFFFFF}));
}

TEST(Brushes_Glass_IsAcrylic)
{
    CHECK(wf::PlanBrush(wf::Part::Background, Look(WfTaskbarStyle_Glass, 0x80102030, false)) ==
          (wf::BrushPlan{wf::BrushKind::Acrylic, 0x80102030}));
}

TEST(Brushes_Blur_IsNotAcrylic)
{
    CHECK(wf::PlanBrush(wf::Part::Background, Look(WfTaskbarStyle_Blur, 0x80102030, false)) ==
          (wf::BrushPlan{wf::BrushKind::Blur, 0x80102030}));
}

TEST(Brushes_Normal_KeepsWindowsFillButStillHidesTheTopLine)
{
    CHECK(wf::PlanBrush(wf::Part::Background, Look(WfTaskbarStyle_Normal, 0x80102030, true)) == wf::BrushPlan{});
    CHECK(wf::PlanBrush(wf::Part::TopLine, Look(WfTaskbarStyle_Normal, 0x80102030, true)) ==
          (wf::BrushPlan{wf::BrushKind::Solid, 0}));
    CHECK(wf::PlanBrush(wf::Part::TopLine, Look(WfTaskbarStyle_Normal, 0x80102030, false)) == wf::BrushPlan{});
}

namespace
{
    // Real windows, because closed ones are forgotten.
    struct TwoTaskbars
    {
        HWND a = CreatePlainWindow(kPlainClass, DefWindowProcW);
        HWND b = CreatePlainWindow(kPlainClass, DefWindowProcW);
        ~TwoTaskbars()
        {
            DestroyWindow(a);
            DestroyWindow(b);
        }
    };

    uint32_t TintFor(const wf::Looks& looks, HWND taskbar)
    {
        const auto look = looks.For(taskbar);
        return look ? look->tintArgb : 0xDEAD;
    }

    const WfTaskbarAppearance kOne = Look(WfTaskbarStyle_Clear, 1, true);
    const WfTaskbarAppearance kTwo = Look(WfTaskbarStyle_Clear, 2, true);
}

TEST(Looks_StartWithTheOriginalEverywhere)
{
    const TwoTaskbars taskbars;
    wf::Looks looks;
    CHECK(!looks.For(taskbars.a).has_value());
    CHECK(!looks.SetAll(std::nullopt));
}

TEST(Looks_OneTaskbarCanDiffer)
{
    const TwoTaskbars taskbars;
    wf::Looks looks;
    CHECK(looks.SetAll(kOne));
    CHECK(looks.SetOne(taskbars.a, kTwo));
    CHECK_EQ(2u, TintFor(looks, taskbars.a));
    CHECK_EQ(1u, TintFor(looks, taskbars.b));
    CHECK(looks.SetAll(kOne)); // the same as before, but it sets every taskbar again
    CHECK_EQ(1u, TintFor(looks, taskbars.a));
}

TEST(Looks_OneTaskbarCanHaveOneWhileTheOthersAreOriginal)
{
    const TwoTaskbars taskbars;
    wf::Looks looks;
    CHECK(looks.SetOne(taskbars.a, kTwo));
    CHECK_EQ(2u, TintFor(looks, taskbars.a));
    CHECK(!looks.For(taskbars.b).has_value());
    CHECK(looks.SetAll(std::nullopt));
    CHECK(!looks.For(taskbars.a).has_value());
}

TEST(Looks_TheSameAgain_IsNoChange)
{
    const TwoTaskbars taskbars;
    wf::Looks looks;
    CHECK(looks.SetAll(kOne));
    CHECK(!looks.SetAll(kOne));
    CHECK(!looks.SetOne(taskbars.a, kOne));
    CHECK(looks.SetOne(taskbars.a, kTwo));
    CHECK(!looks.SetOne(taskbars.a, kTwo));
    CHECK(looks.SetOne(taskbars.a, kOne)); // back to what the others have
    CHECK(!looks.SetOne(taskbars.a, kOne));
    CHECK(!looks.SetAll(kOne));
}

TEST(Looks_EveryDetailCounts_ButNotTheTintOfNormal)
{
    wf::Looks looks;
    CHECK(looks.SetAll(Look(WfTaskbarStyle_Clear, 1, true)));
    CHECK(looks.SetAll(Look(WfTaskbarStyle_Blur, 1, true)));
    CHECK(looks.SetAll(Look(WfTaskbarStyle_Blur, 1, false)));
    CHECK(looks.SetAll(Look(WfTaskbarStyle_Blur, 2, false)));
    CHECK(looks.SetAll(Look(WfTaskbarStyle_Normal, 2, false)));
    CHECK(!looks.SetAll(Look(WfTaskbarStyle_Normal, 3, false)));
    CHECK(looks.SetAll(Look(WfTaskbarStyle_Normal, 3, true)));
}

TEST(Looks_ClosedTaskbarsAreForgotten)
{
    const TwoTaskbars taskbars;
    const HWND closed = CreatePlainWindow(kPlainClass, DefWindowProcW);
    wf::Looks looks;
    CHECK(looks.SetAll(kOne));
    CHECK(looks.SetOne(closed, kTwo));
    const wf::Looks copy = looks;
    CHECK_EQ(2u, TintFor(copy, closed));
    DestroyWindow(closed);
    // At once, not at the next change: Windows may give the same handle to a new taskbar.
    CHECK_EQ(1u, TintFor(looks, closed));
    CHECK_EQ(1u, TintFor(copy, closed));
    CHECK(looks.SetOne(taskbars.a, kTwo));
    CHECK_EQ(2u, TintFor(looks, taskbars.a));
}

TEST(Brushes_TopLine_HidesOnlyWhenAsked)
{
    CHECK(wf::PlanBrush(wf::Part::TopLine, Look(WfTaskbarStyle_Clear, 0xFF000000, true)) ==
          (wf::BrushPlan{wf::BrushKind::Solid, 0x00000000}));
    CHECK(wf::PlanBrush(wf::Part::TopLine, Look(WfTaskbarStyle_Glass, 0xFF000000, false)) == wf::BrushPlan{});
}

TEST(Brushes_NothingWanted_IsOriginal)
{
    CHECK(wf::PlanBrush(wf::Part::Background, std::nullopt) == wf::BrushPlan{});
    CHECK(wf::PlanBrush(wf::Part::TopLine, std::nullopt) == wf::BrushPlan{});
}

TEST(Attach_AnotherVersionLoaded_AsksForRestart)
{
    // Version 1 is the first DLL that was built: it knows neither ApplyTo nor Blur and Normal.
    for (const uint32_t version : {1u, WF_TASKBAR_API_VERSION + 1u})
    {
        CHECK(version != WF_TASKBAR_API_VERSION);
        Child explorer(L"\"" + ExePath() + L"\" --server-of-version " + std::to_wstring(version));
        CHECK_EQ(kOtherVersion, Dll::Get().Attach(WaitForPlainWindow(explorer), GetCurrentProcessId(), 3000));
        CHECK_EQ(kOtherVersion, Dll::Get().Attach(WaitForPlainWindow(explorer), GetCurrentProcessId(), 3000));
        const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 0, true);
        CHECK_EQ(kNotReady, Dll::Get().Apply(&look)); // nothing is sent to it
    }
}

TEST(Attach_ProcessWithoutXaml_TimesOut)
{
    Child explorer(L"\"" + ExePath() + L"\" --plain-window");
    const HWND taskbar = WaitForPlainWindow(explorer);
    const ULONGLONG start = GetTickCount64();
    CHECK_EQ(kTimedOut, Dll::Get().Attach(taskbar, GetCurrentProcessId(), 700));
    const ULONGLONG took = GetTickCount64() - start;
    CHECK(took >= 600 && took < 3000);
    CHECK(explorer.Alive());
}

TEST(Attach_ExplorerEndsMeanwhile_ReturnsEarly)
{
    Child explorer(L"\"" + ExePath() + L"\" --plain-window");
    const HWND taskbar = WaitForPlainWindow(explorer);
    std::thread later([&] {
        Sleep(300);
        explorer.Kill();
    });
    const ULONGLONG start = GetTickCount64();
    const HRESULT result = Dll::Get().Attach(taskbar, GetCurrentProcessId(), 10000);
    later.join();
    CHECK(FAILED(result));
    CHECK(GetTickCount64() - start < 2000);
}

TEST(FreeingTheDll_WhileItStillLoadsIntoExplorer_IsSafe)
{
    Child explorer(L"\"" + ExePath() + L"\" --plain-window");
    const HWND taskbar = WaitForPlainWindow(explorer);
    const std::wstring copy = ExeFolder() + L"freed_early.dll";
    CHECK(CopyFileW((ExeFolder() + L"WindowFixTaskbar.dll").c_str(), copy.c_str(), FALSE));
    for (int i = 0; i < 5; ++i)
    {
        Dll dll(copy);
        CHECK_EQ(kTimedOut, dll.Attach(taskbar, GetCurrentProcessId(), 150));
        FreeLibrary(dll.module);
        CHECK(WaitUntil([] { return GetModuleHandleW(L"freed_early.dll") == nullptr; }, 5000));
    }
}

TEST(Attach_ServerNotReadyYet_WaitsForIt)
{
    Server& server = Server::Get();
    server.sink.Reset(wf::ServerState::Starting);
    CHECK_EQ(kTimedOut, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 300));

    std::thread later([&] {
        Sleep(200);
        server.sink.Reset(wf::ServerState::Ready);
    });
    const HRESULT result = Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 5000);
    later.join();
    CHECK_EQ(S_OK, result);
}

TEST(Attached_ApplyAndRestore_ReachTheTaskbar)
{
    Server& server = Server::Get();
    CHECK_EQ(S_OK, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 3000));
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Glass, 0x89ABCDEF, true);
    CHECK_EQ(S_OK, Dll::Get().Apply(&look));
    CHECK_EQ(1u, server.sink.Applies());
    CHECK_EQ(16u, server.sink.applied[0].size);
    CHECK_EQ(1u, server.sink.applied[0].style);
    CHECK_EQ(0x89ABCDEFu, server.sink.applied[0].tintArgb);
    CHECK_EQ(1u, server.sink.applied[0].hideTopLine);
    CHECK_EQ(0, server.sink.Restores());
    CHECK_EQ(S_OK, Dll::Get().Restore());
    CHECK_EQ(1, server.sink.Restores());
}

TEST(ApplyTo_ReachesOnlyThatTaskbar)
{
    Server& server = Server::Get();
    server.sink.known = server.taskbar;
    CHECK_EQ(S_OK, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 3000));
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Normal, 0x89ABCDEF, true);
    CHECK_EQ(S_OK, Dll::Get().ApplyTo(server.taskbar, &look));
    CHECK_EQ(0u, server.sink.Applies());
    CHECK_EQ(size_t{1}, server.sink.appliedToKnown.size());
    const WfTaskbarAppearance got = server.sink.appliedToKnown[0];
    CHECK_EQ(16u, got.size);
    CHECK_EQ(3u, got.style);
    CHECK_EQ(0x89ABCDEFu, got.tintArgb);
    CHECK_EQ(1u, got.hideTopLine);
}

TEST(ApplyTo_NotATaskbar_IsNotFound)
{
    Server& server = Server::Get();
    server.sink.known = server.taskbar;
    CHECK_EQ(S_OK, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 3000));
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 1, false);
    CHECK_EQ(kNotFound, Dll::Get().ApplyTo(server.window, &look));
    CHECK_EQ(size_t{0}, server.sink.appliedToKnown.size());
}

TEST(Attach_Again_KeepsWorking)
{
    Server& server = Server::Get();
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 1, false);
    for (int i = 0; i < 3; ++i)
    {
        CHECK_EQ(S_OK, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 3000));
        CHECK_EQ(S_OK, Dll::Get().Apply(&look));
    }
    CHECK_EQ(3u, server.sink.Applies());
    CHECK_EQ(0, server.sink.Restores());
}

TEST(Attach_HostThatDoesNotExist_Fails)
{
    Server& server = Server::Get();
    CHECK(FAILED(Dll::Get().Attach(server.taskbar, 0xFFFFFFF0, 1000)));
}

TEST(HostWatch_OlderHostEnding_ChangesNothing)
{
    Server& server = Server::Get();
    Host a(server.taskbar, 1);
    Host b(server.taskbar, 2);

    a.child.Kill();
    server.Settle();
    CHECK_EQ(0, server.sink.Restores());

    b.child.Kill();
    CHECK(WaitUntil([&] { return server.sink.Restores() > 0; }));
    server.Settle();
    CHECK_EQ(1, server.sink.Restores());
}

TEST(HostWatch_OlderHostCallingLate_IsIgnored)
{
    Server& server = Server::Get();
    Host a(server.taskbar, 1);
    Host b(server.taskbar, 2);
    CHECK_EQ(2u, server.sink.Applies());
    a.RestoreTooLate();
    CHECK_EQ(0, server.sink.Restores());
    server.sink.known = server.taskbar;
    a.ApplyTooLate();
    CHECK_EQ(2u, server.sink.Applies());
    CHECK_EQ(size_t{0}, server.sink.appliedToKnown.size());
    CHECK_EQ(2u, server.sink.applied[1].tintArgb);
}

TEST(HostWatch_ReplacedHost_CanAttachAgain)
{
    Server& server = Server::Get();
    CHECK_EQ(S_OK, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 3000));
    Host other(server.taskbar, 7);
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 9, false);
    CHECK_EQ(S_FALSE, Dll::Get().Apply(&look));
    CHECK_EQ(1u, server.sink.Applies());
    CHECK_EQ(S_OK, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 3000));
    CHECK_EQ(S_OK, Dll::Get().Apply(&look));
    CHECK_EQ(2u, server.sink.Applies());
}

TEST(HostWatch_LeavesNoHandlesBehind)
{
    Server& server = Server::Get();
    CHECK_EQ(S_OK, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 3000));
    DWORD before = 0, after = 0;
    GetProcessHandleCount(GetCurrentProcess(), &before);
    for (int i = 0; i < 200; ++i)
        CHECK_EQ(S_OK, Dll::Get().Attach(server.taskbar, GetCurrentProcessId(), 3000));
    GetProcessHandleCount(GetCurrentProcess(), &after);
    CHECK(after < before + 20);
}

TEST(Explorer_Gone_IsNotReady)
{
    // A process that serves the channel and then dies, like Explorer restarting.
    Child explorer(L"\"" + ExePath() + L"\" --server");
    const HWND taskbar = WaitForPlainWindow(explorer);
    CHECK_EQ(S_OK, Dll::Get().Attach(taskbar, GetCurrentProcessId(), 5000));
    explorer.Kill();
    const WfTaskbarAppearance look = Look(WfTaskbarStyle_Clear, 0, false);
    CHECK_EQ(kNotReady, Dll::Get().Apply(&look));
    CHECK_EQ(kNotReady, Dll::Get().Restore());
    CHECK(FAILED(Dll::Get().Attach(taskbar, GetCurrentProcessId(), 200)));
}

int wmain(int argc, wchar_t** argv)
{
    const std::wstring mode = argc > 1 ? argv[1] : L"";
    if (mode == L"--host" && argc == kHostArguments)
        return RunHost(argv + 2);
    if (mode == L"--plain-window")
    {
        CreatePlainWindow(kPlainClass, DefWindowProcW);
        Pump();
        return 0;
    }
    if (mode == L"--server-of-version" && argc == 3)
    {
        otherVersion = static_cast<uint32_t>(_wtoi(argv[2]));
        CreatePlainWindow(wf::kServerClass, OtherServerProc);
        CreatePlainWindow(kPlainClass, DefWindowProcW);
        Pump();
        return 0;
    }
    if (mode == L"--server")
    {
        Server::Get();
        Sleep(INFINITE);
        return 0;
    }
    return check::Run({argv + 1, argv + argc});
}
