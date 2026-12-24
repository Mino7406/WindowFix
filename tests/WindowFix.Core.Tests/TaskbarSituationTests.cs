using WindowFix.Core.Model;
using WindowFix.Core.Taskbar;
using static WindowFix.Core.Model.TaskbarState;

namespace WindowFix.Core.Tests;

public sealed class TaskbarSituationTests
{
    private const TaskbarState NoneOff = Desktop;

    private static TaskbarLooks AllOnExcept(TaskbarState off = NoneOff)
    {
        var looks = new TaskbarLooks();
        foreach (var s in Enum.GetValues<TaskbarState>()) looks.For(s).Enabled = s != off && s != Desktop;
        return looks;
    }

    private static readonly TaskbarSituation Everything = new()
    {
        BatterySaver = true, TaskView = true, Peek = true, Start = true, Search = true, Maximized = true, Visible = true,
    };

    // ---- priority (design 8): each row drops the winner of the row before ----

    [Fact]
    public void Resolve_FollowsThePriorityOfTheDesign()
    {
        var s = Everything;
        var looks = AllOnExcept();

        Assert.Equal(BatterySaver, TaskbarStateResolver.Resolve(looks, s));
        s = s with { BatterySaver = false };
        Assert.Equal(TaskViewOpened, TaskbarStateResolver.Resolve(looks, s));
        s = s with { TaskView = false };
        Assert.Equal(Desktop, TaskbarStateResolver.Resolve(looks, s)); // peeking at the desktop beats everything below
        s = s with { Peek = false };
        Assert.Equal(StartOpened, TaskbarStateResolver.Resolve(looks, s));
        s = s with { Start = false };
        Assert.Equal(SearchOpened, TaskbarStateResolver.Resolve(looks, s));
        s = s with { Search = false };
        Assert.Equal(MaximizedWindow, TaskbarStateResolver.Resolve(looks, s));
        s = s with { Maximized = false };
        Assert.Equal(VisibleWindow, TaskbarStateResolver.Resolve(looks, s));
        s = s with { Visible = false };
        Assert.Equal(Desktop, TaskbarStateResolver.Resolve(looks, s));
    }

    [Theory]
    [InlineData(BatterySaver, TaskViewOpened)]
    [InlineData(TaskViewOpened, BatterySaver)]
    public void Resolve_SwitchedOffSituation_IsSkipped(TaskbarState off, TaskbarState expected) =>
        Assert.Equal(expected, TaskbarStateResolver.Resolve(AllOnExcept(off), Everything));

    [Fact]
    public void Resolve_SwitchedOffStartSearchMaximized_FallThroughToTheNext()
    {
        var s = new TaskbarSituation { Start = true, Search = true, Maximized = true, Visible = true };

        Assert.Equal(SearchOpened, TaskbarStateResolver.Resolve(AllOnExcept(StartOpened), s));
        Assert.Equal(MaximizedWindow, TaskbarStateResolver.Resolve(AllOnExcept(SearchOpened), s with { Start = false }));
        Assert.Equal(VisibleWindow, TaskbarStateResolver.Resolve(AllOnExcept(MaximizedWindow), new() { Maximized = true, Visible = true }));
        Assert.Equal(Desktop, TaskbarStateResolver.Resolve(AllOnExcept(VisibleWindow), new() { Visible = true }));
    }

    [Fact]
    public void Resolve_Defaults_OnlyTaskViewChangesTheTaskbar()
    {
        Assert.Equal(TaskViewOpened, TaskbarStateResolver.Resolve(new TaskbarLooks(), Everything));
        Assert.Equal(Desktop, TaskbarStateResolver.Resolve(new TaskbarLooks(), Everything with { TaskView = false }));
    }

    // ---- what has to be watched ----

    [Fact]
    public void Needs_OnlyWhatIsSwitchedOn()
    {
        var looks = new TaskbarLooks();
        Assert.Equal(TaskbarWatch.TaskView, TaskbarStateResolver.Needs(looks));

        looks.TaskViewOpened.Enabled = false;
        Assert.Equal(TaskbarWatch.None, TaskbarStateResolver.Needs(looks));

        looks.Desktop.Enabled = true; // meaningless for the desktop
        Assert.Equal(TaskbarWatch.None, TaskbarStateResolver.Needs(looks));

        looks.MaximizedWindow.Enabled = true;
        Assert.Equal(TaskbarWatch.Windows | TaskbarWatch.Maximized, TaskbarStateResolver.Needs(looks));
        looks.MaximizedWindow.Enabled = false;
        looks.VisibleWindow.Enabled = true; // needs no events about size and place, which also come with every mouse move
        Assert.Equal(TaskbarWatch.Windows, TaskbarStateResolver.Needs(looks));

        looks.StartOpened.Enabled = looks.SearchOpened.Enabled = looks.BatterySaver.Enabled = true;
        Assert.Equal(TaskbarWatch.Windows | TaskbarWatch.Start | TaskbarWatch.Search | TaskbarWatch.BatterySaver,
            TaskbarStateResolver.Needs(looks));
    }

    // ---- which windows count ----

    private const long Caption = 0x00CF0000, Popup = 0x80000000;
    private const long Tool = 0x80, AppWindow = 0x40000, NoActivate = 0x08000000, Transparent = 0x20;

    private static WindowFacts Window(string cls = "AnyApp", long style = Caption, long ex = 0) =>
        new(Visible: true, Minimized: false, Maximized: false, Cloaked: false, Empty: false, OfExplorer: false, style, ex, Monitor: 1, cls);

    private static WindowFacts Surface(string exe, nint monitor = 1) =>
        Window("Windows.UI.Core.CoreWindow", Popup, 0x200008) with { Exe = exe, Monitor = monitor };

    [Fact]
    public void OpenWindow_OrdinaryOnes_Count()
    {
        Assert.True(Window().IsOpenWindow);
        Assert.True(Window(style: Popup).IsOpenWindow); // borderless game
        Assert.True(Window(ex: AppWindow | NoActivate).IsOpenWindow); // has a taskbar button
        Assert.True((Window("CabinetWClass") with { OfExplorer = true }).IsOpenWindow); // folder window
        Assert.True(Window("ApplicationFrameWindow").IsOpenWindow); // store app
    }

    [Fact]
    public void OpenWindow_WhatTheUserDoesNotSeeAsAWindow_DoesNotCount()
    {
        Assert.False((Window() with { Visible = false }).IsOpenWindow);
        Assert.False((Window() with { Minimized = true }).IsOpenWindow);
        Assert.False((Window() with { Cloaked = true }).IsOpenWindow); // on another virtual desktop
        Assert.False((Window() with { Empty = true }).IsOpenWindow);
        Assert.False((Window() with { Monitor = 0 }).IsOpenWindow); // parked outside every monitor
        Assert.False(Window(ex: Tool).IsOpenWindow);
        Assert.False(Window(ex: Tool | NoActivate).IsOpenWindow); // WindowFix's own pin tab
        Assert.False(Window(style: Popup, ex: NoActivate).IsOpenWindow); // KakaoTalk's message popup
        Assert.False(Window(style: Popup, ex: Transparent).IsOpenWindow); // click-through overlay
        Assert.False(Window("Windows.UI.Core.CoreWindow", Popup, 0x200008).IsOpenWindow); // notification toast
        Assert.False((Window("Progman", Popup) with { OfExplorer = true }).IsOpenWindow);
        Assert.False((Window("TopLevelWindowForOverflowXamlIsland", Popup) with { OfExplorer = true }).IsOpenWindow);
    }

    [Fact]
    public void CanTurnMaximized_OnlyWindowsWorthFollowing()
    {
        const long maximizeBox = 0x00010000;
        Assert.True(Window(style: Popup | maximizeBox).CanTurnMaximized);
        Assert.True((Window(style: Popup) with { Maximized = true }).CanTurnMaximized); // can be restored
        Assert.False(Window(style: Popup).CanTurnMaximized); // borderless game: following it would cost work per mouse move
        Assert.False((Window(style: Popup | maximizeBox) with { Minimized = true }).CanTurnMaximized);
        Assert.False(Window(style: Popup | maximizeBox, ex: Tool).CanTurnMaximized);
    }

    // ---- from windows to a situation per taskbar ----

    private static readonly (nint, nint)[] TwoTaskbars = [(100, 1), (200, 2)]; // window, monitor

    private static TaskbarSituation[] Read(params WindowFacts[] windows) =>
        [.. TaskbarSituationRules.Combine(TwoTaskbars, windows, batterySaver: false).Select(r => r.Situation)];

    [Fact]
    public void Combine_WindowsCountOnlyOnTheirMonitor()
    {
        var s = Read(Window() with { Monitor = 1 }, Window() with { Monitor = 2, Maximized = true }, Window() with { Monitor = 2 });

        Assert.Equal(new TaskbarSituation { Visible = true }, s[0]);
        Assert.Equal(new TaskbarSituation { Visible = true, Maximized = true }, s[1]);
    }

    [Fact]
    public void Combine_MinimizedMaximizedWindow_CountsAsNeither() =>
        Assert.Equal(default, Read(Window() with { Maximized = true, Minimized = true })[0]);

    [Fact]
    public void Combine_StartAndSearch_CountOnTheMonitorWhereTheyOpened()
    {
        var s = Read(Surface("StartMenuExperienceHost.exe", monitor: 2));
        Assert.Equal(default, s[0]);
        Assert.Equal(new TaskbarSituation { Start = true }, s[1]);

        Assert.Equal(new TaskbarSituation { Search = true }, Read(Surface("SearchHost.exe"))[0]);
    }

    [Fact]
    public void Combine_ClosedOrUnknownSurfaces_AreNothing()
    {
        Assert.Equal(default, Read(Surface("StartMenuExperienceHost.exe") with { Cloaked = true })[0]);
        Assert.Equal(default, Read(Surface("SearchHost.exe") with { Visible = false })[0]);
        Assert.Equal(default, Read(Surface("ShellExperienceHost.exe"))[0]); // toast, quick settings
        Assert.Equal(default, Read(Surface(""))[0]); // process could not be read
    }

    private static WindowFacts TaskView() =>
        Window("XamlExplorerHostIslandWindow", Popup, 0x8) with { OfExplorer = true, CoversMonitor = true };

    [Fact]
    public void Combine_TaskView_IsEverywhere() =>
        Assert.All(Read(TaskView()), s => Assert.Equal(new TaskbarSituation { TaskView = true }, s));

    [Fact]
    public void Combine_LookalikesOfTaskView_AreNothing()
    {
        Assert.Equal(default, Read(TaskView() with { Visible = false })[0]);
        Assert.Equal(default, Read(TaskView() with { Cloaked = true })[0]);
        Assert.Equal(default, Read(TaskView() with { CoversMonitor = false })[0]);
        Assert.Equal(default, Read(TaskView() with { ExStyle = 0x2800A8 })[0]); // snap bar while a window is dragged
        Assert.Equal(default, Read(TaskView() with { AltTab = true })[0]);
        Assert.Equal(default, Read(TaskView() with { ClassName = "WorkerW" })[0]);
        Assert.False(Read(TaskView() with { OfExplorer = false })[0].TaskView);
    }

    [Fact]
    public void Combine_BatterySaver_IsEverywhere() =>
        Assert.All(TaskbarSituationRules.Combine(TwoTaskbars, [], batterySaver: true), r => Assert.True(r.Situation.BatterySaver));

    [Fact]
    public void Combine_NamesTheTaskbars() =>
        Assert.Equal([(nint)100, (nint)200], TaskbarSituationRules.Combine(TwoTaskbars, [], false).Select(r => r.Taskbar));

    // ---- how often to look ----

    [Fact]
    public void Filter_ReportsChangesAndRepeatsOnlyOnRequest()
    {
        TaskbarReading[] Reading(bool visible) => [new(100, new TaskbarSituation { Visible = visible })];
        var filter = new ReadingFilter();
        Assert.True(filter.IsNews(Reading(false))); // the first one always
        Assert.False(filter.IsNews(Reading(false)));
        Assert.True(filter.IsNews(Reading(true)));
        Assert.False(filter.IsNews(Reading(true)));

        filter.Repeat();
        Assert.True(filter.IsNews(Reading(true)));
        Assert.False(filter.IsNews(Reading(true))); // once
    }

    [Fact]
    public void Pacer_FirstEvent_LooksAtOnceAndOnceMoreAfterSettling()
    {
        var p = new ReadPacer(gapMs: 30, settleMs: 80);
        Assert.Null(p.DueIn(1000));

        p.Event(1000);
        Assert.Equal(0, p.DueIn(1000));
        p.Read(1000);
        Assert.Equal(80, p.DueIn(1000));
        p.Read(1080);

        Assert.Null(p.DueIn(1080)); // asleep again
    }

    [Theory]
    [InlineData(1010, 20)] // right after a look: as soon as the gap allows
    [InlineData(1050, 0)] // the gap is over: at once, not only when the first event has settled
    public void Pacer_EventWhileSettling_DoesNotWaitForTheSettling(long at, int dueIn)
    {
        var p = new ReadPacer(gapMs: 30, settleMs: 80);
        p.Event(1000);
        p.Read(1000);

        p.Event(at);

        Assert.Equal(dueIn, p.DueIn(at));
        p.Read(at + dueIn);
        Assert.Equal(80, p.DueIn(at + dueIn)); // this one settles as well
    }

    [Fact]
    public void Pacer_EventStorm_LooksAtMostOncePerGapAndAlwaysAfterTheLastEvent()
    {
        var p = new ReadPacer(gapMs: 30, settleMs: 80);
        int reads = 0;
        long lastRead = 0, now = 0;
        for (; now < 1000; now++)
        {
            p.Event(now); // 1000 events in a second, the last one at 999
            if (p.DueIn(now) is 0) { p.Read(now); reads++; }
        }
        for (; p.DueIn(now) is { } wait; now++)
            if (wait == 0) { p.Read(now); reads++; lastRead = now; }

        Assert.InRange(reads, 2, 1000 / 30 + 3);
        Assert.InRange(lastRead, 999 + 80, 999 + 30 + 80);
    }
}
