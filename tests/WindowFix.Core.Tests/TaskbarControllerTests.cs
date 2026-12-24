using System.Collections.Concurrent;
using WindowFix.Core.Model;
using WindowFix.Core.Taskbar;
using WindowFix.Core.Tests.Fakes;

namespace WindowFix.Core.Tests;

public sealed class TaskbarControllerTests : IDisposable
{
    /// <summary>Only a safety net against a hanging test; nothing here waits for real time to pass.</summary>
    private static readonly TimeSpan Safety = TimeSpan.FromSeconds(5);

    private readonly FakeClock _clock = new();
    private readonly FakeTaskbarEngine _engine = new();
    private readonly FakeTaskbarSensor _sensor = new();
    private readonly BlockingCollection<TaskbarResult> _completed = [];
    private readonly ConcurrentQueue<TimeSpan> _delays = [];
    private readonly TaskbarController _controller;
    private Func<Task> _onDelay = () => Task.CompletedTask;

    public TaskbarControllerTests()
    {
        _controller = new TaskbarController(_engine, _sensor, _clock, ts =>
        {
            _delays.Enqueue(ts);
            _clock.Advance(ts);
            return _onDelay();
        });
        _controller.Completed += _completed.Add;
    }

    public void Dispose()
    {
        _controller.Dispose();
        _completed.Dispose();
    }

    /// <summary>Only the desktop look, no situation switched on.</summary>
    private static TaskbarLooks Look(uint tint) => new() { Desktop = new() { Argb = tint }, TaskViewOpened = new() };

    private Task<TaskbarResult> Apply(uint tint) => _controller.ApplyAsync(Look(tint)).WaitAsync(Safety);
    private Task Restore() => _controller.RestoreAsync().WaitAsync(Safety);

    private TaskbarResult NextCompleted()
    {
        Assert.True(_completed.TryTake(out var r, Safety), "no Completed event");
        return r;
    }

    private TaskbarResult RestartExplorer()
    {
        _engine.RestartExplorer();
        _controller.OnTaskbarCreated();
        return NextCompleted();
    }

    /// <summary>Every attempt ends with a Completed event, so silence plus an unchanged log means nothing was started.</summary>
    private void AssertIgnoresExplorerRestart()
    {
        var before = _engine.Calls;
        _engine.RestartExplorer();
        _controller.OnTaskbarCreated();
        Assert.False(_completed.TryTake(out _, TimeSpan.FromMilliseconds(200)));
        Assert.Equal(before, _engine.Calls);
    }

    /// <summary>Blocks one engine call until released, so a test can act while the controller is busy.</summary>
    private sealed class Gate
    {
        private readonly ManualResetEventSlim _entered = new(), _release = new();
        public void Pass()
        {
            _entered.Set();
            Assert.True(_release.Wait(Safety), "gate never released");
        }
        public void WaitUntilEntered() => Assert.True(_entered.Wait(Safety), "engine never called");
        public void Release() => _release.Set();
    }

    // ---- applying ----

    [Fact]
    public async Task Apply_AttachesOnceThenApplies()
    {
        Assert.Equal(TaskbarResult.Applied, await Apply(1));
        Assert.Equal(TaskbarResult.Applied, await Apply(2));

        Assert.Equal(["Attach 100", "Apply 1", "Apply 2"], _engine.Calls);
        Assert.Equal(TaskbarResult.Applied, NextCompleted());
        Assert.Equal(TaskbarResult.Applied, NextCompleted());
    }

    [Fact]
    public async Task Apply_WhileBusy_KeepsOnlyLatest()
    {
        var gate = new Gate();
        _engine.OnApply = a => { if (a.TintArgb == 1) gate.Pass(); return FakeTaskbarEngine.Ok; };
        var first = Apply(1);
        gate.WaitUntilEntered();

        var rest = Enumerable.Range(2, 5).Select(i => Apply((uint)i)).ToList();
        gate.Release();

        Assert.Equal(TaskbarResult.Applied, await first);
        Assert.All(await Task.WhenAll(rest), r => Assert.Equal(TaskbarResult.Applied, r));
        Assert.Equal(["Attach 100", "Apply 1", "Apply 6"], _engine.Calls);
    }

    [Fact]
    public async Task Apply_WhileAttaching_UsesLatestLook()
    {
        var gate = new Gate();
        _engine.OnAttach = () => { gate.Pass(); return FakeTaskbarEngine.Ok; };
        var first = Apply(1);
        gate.WaitUntilEntered();

        var second = Apply(2);
        gate.Release();

        Assert.Equal(TaskbarResult.Applied, await first);
        Assert.Equal(TaskbarResult.Applied, await second);
        Assert.Equal(["Attach 100", "Apply 2"], _engine.Calls);
    }

    [Fact]
    public async Task Apply_OnOldWindows_IsUnsupported()
    {
        _engine.IsSupported = false;

        Assert.False(_controller.IsSupported);
        Assert.Equal(TaskbarResult.Unsupported, await Apply(1));
        Assert.Empty(_engine.Calls);
        Assert.Equal(TaskbarResult.Unsupported, NextCompleted());
    }

    [Fact]
    public async Task Apply_WithTranslucentTb_ChangesNothing()
    {
        _engine.OtherTool = true;

        Assert.Equal(TaskbarResult.OtherToolRunning, await Apply(1));

        Assert.Equal(0, _engine.Count("Attach"));
        Assert.Empty(_engine.Calls);
    }

    [Fact]
    public async Task Apply_Fails_PutsTaskbarBackAndStops()
    {
        _engine.OnApply = _ => FakeTaskbarEngine.Fail;

        Assert.Equal(TaskbarResult.Failed, await Apply(1));

        Assert.Equal("Restore", _engine.Calls[^1]); // the switch goes off, so the taskbar must look like it is off
        NextCompleted();
        AssertIgnoresExplorerRestart();
    }

    [Fact]
    public async Task Apply_AfterFailure_AttachesAgain()
    {
        _engine.OnApply = _ => FakeTaskbarEngine.Fail;
        await Apply(1);
        _engine.OnApply = _ => FakeTaskbarEngine.Ok;

        Assert.Equal(TaskbarResult.Applied, await Apply(2));
        Assert.Equal(2, _engine.Count("Attach"));
    }

    [Fact]
    public async Task Apply_FailsWhileNewerIsWaiting_ReportsOnlyTheNewer()
    {
        // The app switches the feature off on Failed: an outdated failure must not do that.
        var gate = new Gate();
        _engine.OnApply = a =>
        {
            if (a.TintArgb != 1) return FakeTaskbarEngine.Ok;
            gate.Pass();
            return FakeTaskbarEngine.Fail;
        };
        var first = Apply(1);
        gate.WaitUntilEntered();
        var second = Apply(2);
        gate.Release();

        Assert.Equal(TaskbarResult.Applied, await first);
        Assert.Equal(TaskbarResult.Applied, await second);
        Assert.Equal(TaskbarResult.Applied, NextCompleted());
        Assert.Empty(_completed);
    }

    [Fact]
    public async Task Apply_EngineThrows_IsFailedAndNextCallWorks()
    {
        _engine.OnAttach = () => throw new IOException("DLL is locked");
        Assert.Equal(TaskbarResult.Failed, await Apply(1));

        _engine.OnAttach = () => FakeTaskbarEngine.Ok;
        Assert.Equal(TaskbarResult.Applied, await Apply(2));
    }

    [Fact]
    public async Task Completed_HandlerThrows_ControllerKeepsWorking()
    {
        _controller.Completed += _ => throw new InvalidOperationException("window is closing");

        Assert.Equal(TaskbarResult.Applied, await Apply(1));
        Assert.Equal(TaskbarResult.Applied, await Apply(2));
    }

    [Fact]
    public async Task Apply_TranslucentTbStartedLater_TakesOurLookAway()
    {
        await Apply(1);
        _engine.OtherTool = true;

        Assert.Equal(TaskbarResult.OtherToolRunning, await Apply(2));

        Assert.Equal(["Attach 100", "Apply 1", "Restore"], _engine.Calls);
    }

    // ---- attaching ----

    [Fact]
    public async Task Attach_VersionMismatch_AsksForRestart()
    {
        _engine.OnAttach = () => FakeTaskbarEngine.OtherVersion;

        Assert.Equal(TaskbarResult.RestartNeeded, await Apply(1));

        Assert.Equal(["Attach 100"], _engine.Calls);
    }

    [Fact]
    public async Task Attach_TimesOut_RetriesThreeTimes()
    {
        _engine.OnAttach = () => FakeTaskbarEngine.Timeout;

        Assert.Equal(TaskbarResult.Failed, await Apply(1));

        Assert.Equal(3, _engine.Count("Attach"));
        Assert.Equal(0, _engine.Count("Apply"));
        Assert.Equal([TimeSpan.FromSeconds(10), TimeSpan.FromSeconds(10)], _delays);
        Assert.Equal(TaskbarResult.Failed, NextCompleted());
        Assert.Empty(_completed); // one report for the whole attempt
    }

    [Fact]
    public async Task Attach_OtherError_FailsWithoutRetry()
    {
        _engine.OnAttach = () => FakeTaskbarEngine.Fail;

        Assert.Equal(TaskbarResult.Failed, await Apply(1));

        Assert.Equal(1, _engine.Count("Attach"));
        Assert.Empty(_delays);
    }

    [Fact]
    public async Task Problems_AreLoggedWithTheirCode_SuccessIsNot()
    {
        var log = new ConcurrentQueue<string>();
        using var controller = new TaskbarController(_engine, _sensor, _clock, _ => Task.CompletedTask, log.Enqueue);
        _engine.OnAttach = () => FakeTaskbarEngine.Fail;
        await controller.ApplyAsync(Look(1)).WaitAsync(Safety);
        Assert.Contains("attempt 1: attach 0x80004005", log);

        log.Clear();
        _engine.OnAttach = () => FakeTaskbarEngine.Ok;
        await controller.ApplyAsync(Look(2)).WaitAsync(Safety);
        Assert.Empty(log);

        _engine.OnApply = _ => FakeTaskbarEngine.Fail;
        await controller.ApplyAsync(Look(3)).WaitAsync(Safety);
        Assert.Equal(["apply 0x80004005"], log);
    }

    [Fact]
    public async Task Log_Throws_ControllerKeepsWorking()
    {
        using var controller = new TaskbarController(_engine, _sensor, _clock, _ => Task.CompletedTask, _ => throw new IOException());
        _engine.OnAttach = () => FakeTaskbarEngine.Fail;

        Assert.Equal(TaskbarResult.Failed, await controller.ApplyAsync(Look(1)).WaitAsync(Safety));
    }

    [Fact]
    public async Task Apply_NoTaskbarRightNow_WaitsForIt()
    {
        _engine.Taskbar = 0; // Explorer is restarting
        _onDelay = () => { _engine.Taskbar = 7; return Task.CompletedTask; };

        Assert.Equal(TaskbarResult.Applied, await Apply(1));

        Assert.Equal(["Attach 7", "Apply 1"], _engine.Calls);
    }

    [Fact]
    public async Task Apply_TranslucentTbStartsDuringRetryWait_ChangesNothing()
    {
        _engine.OnAttach = () => FakeTaskbarEngine.Timeout;
        _onDelay = () => { _engine.OtherTool = true; return Task.CompletedTask; };

        Assert.Equal(TaskbarResult.OtherToolRunning, await Apply(1));

        Assert.Equal(1, _engine.Count("Attach"));
    }

    // ---- restoring ----

    [Fact]
    public async Task Restore_AfterPendingApply_Wins()
    {
        var gate = new Gate();
        _engine.OnApply = _ => { gate.Pass(); return FakeTaskbarEngine.Ok; };
        var first = Apply(1);
        gate.WaitUntilEntered();
        var pending = Apply(2);

        var restore = Restore();
        gate.Release();
        await restore;
        await first;
        await pending;

        Assert.Equal(["Attach 100", "Apply 1", "Restore"], _engine.Calls);
    }

    [Fact]
    public async Task Restore_DuringAttach_NeverApplies()
    {
        var gate = new Gate();
        _engine.OnAttach = () => { gate.Pass(); return FakeTaskbarEngine.Ok; };
        var apply = Apply(1);
        gate.WaitUntilEntered();

        var restore = Restore();
        gate.Release();
        await restore;
        await apply;

        Assert.Equal(0, _engine.Count("Apply"));
    }

    [Fact]
    public async Task Restore_DuringRetryWait_StopsRetryingAtOnce()
    {
        var waiting = new TaskCompletionSource();
        _engine.OnAttach = () => FakeTaskbarEngine.Timeout;
        _onDelay = () => { waiting.SetResult(); return new TaskCompletionSource().Task; }; // 10 s that never pass
        var apply = Apply(1);
        await waiting.Task.WaitAsync(Safety);

        await Restore();
        await apply;

        Assert.Equal(1, _engine.Count("Attach"));
        Assert.Empty(_completed); // cancelled by the user, not a failure
    }

    [Fact]
    public async Task Restore_WhileLookingForTranslucentTb_ReportsNothing()
    {
        // Otherwise the card would ask to close TranslucentTB right after the user switched the feature off.
        var gate = new Gate();
        _engine.OtherTool = true;
        _engine.OnOtherToolCheck = gate.Pass;
        var apply = Apply(1);
        gate.WaitUntilEntered();

        var restore = Restore();
        gate.Release();
        await restore;
        await apply;

        Assert.Empty(_completed);
    }

    [Fact]
    public async Task Restore_NothingApplied_LeavesExplorerAlone()
    {
        await Restore();

        Assert.Empty(_engine.Calls);
    }

    [Fact]
    public async Task Apply_AfterRestore_Applies()
    {
        await Apply(1);
        await Restore();

        Assert.Equal(TaskbarResult.Applied, await Apply(2));
        Assert.Equal("Apply 2", _engine.Calls[^1]);
    }

    [Fact]
    public async Task Restore_SecondTime_PutsTaskbarBackAgain()
    {
        await Apply(1);
        await Restore();
        await Apply(2); // the DLL is still attached
        await Restore();

        Assert.Equal(["Attach 100", "Apply 1", "Restore", "Apply 2", "Restore"], _engine.Calls);
    }

    // ---- Explorer restarts ----

    [Fact]
    public async Task Created_ReappliesLastAppearance()
    {
        await Apply(1);
        await Apply(2);
        NextCompleted();
        NextCompleted();

        Assert.Equal(TaskbarResult.Applied, RestartExplorer());

        Assert.Equal(["Attach 101", "Apply 2"], _engine.Calls[^2..]);
    }

    [Fact]
    public async Task Created_AfterRestore_DoesNothing()
    {
        await Apply(1);
        NextCompleted();
        await Restore();

        AssertIgnoresExplorerRestart();
    }

    [Fact]
    public async Task Created_ThreeTimesInAMinute_GivesUp()
    {
        await Apply(1);
        NextCompleted();

        Assert.Equal(TaskbarResult.Applied, RestartExplorer());
        _clock.Advance(TimeSpan.FromSeconds(29));
        Assert.Equal(TaskbarResult.Applied, RestartExplorer());
        _clock.Advance(TimeSpan.FromSeconds(29));
        Assert.Equal(TaskbarResult.Failed, RestartExplorer());
        Assert.Equal(3, _engine.Count("Attach")); // first apply + two restarts

        AssertIgnoresExplorerRestart();

        Assert.Equal(TaskbarResult.Applied, await Apply(5)); // the user switched it on again
        NextCompleted();
        Assert.Equal(TaskbarResult.Applied, RestartExplorer());
        Assert.Equal(TaskbarResult.Applied, RestartExplorer());
        Assert.Equal(TaskbarResult.Failed, RestartExplorer());
    }

    [Fact]
    public async Task Created_SpreadOut_KeepsReapplying()
    {
        await Apply(1);
        NextCompleted();

        for (int i = 0; i < 5; i++)
        {
            _clock.Advance(TimeSpan.FromSeconds(30));
            Assert.Equal(TaskbarResult.Applied, RestartExplorer());
        }
    }

    [Fact]
    public async Task Created_SameTaskbarWindow_IsNotARestart()
    {
        // Windows also sends TaskbarCreated when the primary monitor's scaling changes; Explorer is still the same one.
        await Apply(1);
        NextCompleted();

        for (int i = 0; i < 5; i++)
        {
            _controller.OnTaskbarCreated();
            Assert.Equal(TaskbarResult.Applied, NextCompleted());
        }
        Assert.Equal(6, _engine.Count("Attach"));
    }

    [Fact]
    public async Task Created_DuringRetryWait_AttachesToNewExplorerAtOnce()
    {
        var waiting = new TaskCompletionSource();
        _engine.OnAttach = () => _engine.Taskbar == 100 ? FakeTaskbarEngine.Timeout : FakeTaskbarEngine.Ok;
        _onDelay = () => { waiting.SetResult(); return new TaskCompletionSource().Task; };
        var apply = Apply(1);
        await waiting.Task.WaitAsync(Safety);

        Assert.Equal(TaskbarResult.Applied, RestartExplorer());

        Assert.Equal(TaskbarResult.Applied, await apply);
        Assert.Equal(["Attach 100", "Attach 101", "Apply 1"], _engine.Calls);
    }

    [Fact]
    public async Task Apply_ExplorerRestartedWithoutMessageYet_AttachesToNewOne()
    {
        await Apply(1);
        _engine.RestartExplorer();

        Assert.Equal(TaskbarResult.Applied, await Apply(2));

        Assert.Equal(["Attach 101", "Apply 2"], _engine.Calls[^2..]);
    }

    [Fact]
    public async Task Created_RestartAlreadyNoticed_CountsOnce()
    {
        await Apply(1);
        _engine.RestartExplorer();
        await Apply(2); // notices the new taskbar before its message arrives
        NextCompleted();
        NextCompleted();
        _controller.OnTaskbarCreated();
        Assert.Equal(TaskbarResult.Applied, NextCompleted());

        Assert.Equal(TaskbarResult.Applied, RestartExplorer()); // second restart
        Assert.Equal(TaskbarResult.Failed, RestartExplorer());  // third
    }

    [Theory]
    [InlineData(FakeTaskbarEngine.WindowGone, 100)] // its window is still found for a moment
    [InlineData(FakeTaskbarEngine.WindowGone, 0)]
    [InlineData(FakeTaskbarEngine.Fail, 0)]         // any error counts when the taskbar is not the same one any more
    [InlineData(FakeTaskbarEngine.Fail, 101)]
    public async Task Attach_ExplorerEndsMeanwhile_AttachesToTheNewOne(int error, int taskbarAfterwards)
    {
        _engine.OnAttach = () =>
        {
            if (_engine.Taskbar != 100) return FakeTaskbarEngine.Ok;
            _engine.Taskbar = taskbarAfterwards;
            return error;
        };
        _onDelay = () => { _engine.Taskbar = 101; return Task.CompletedTask; };

        Assert.Equal(TaskbarResult.Applied, await Apply(1));

        Assert.Equal(["Attach 100", "Attach 101", "Apply 1"], _engine.Calls);
        Assert.Equal(TaskbarResult.Applied, NextCompleted());
        Assert.Empty(_completed); // the switch must not go off in between
    }

    [Fact]
    public async Task ExplorerDiesOnEveryAttach_StopsAfterThreeExplorers()
    {
        // The worst case: our DLL is what kills Explorer, and each new Explorer asks for it again.
        _engine.OnAttach = () =>
        {
            _engine.RestartExplorer();
            _controller.OnTaskbarCreated();
            return FakeTaskbarEngine.WindowGone;
        };

        Assert.Equal(TaskbarResult.Failed, await Apply(1));

        Assert.Equal(["Attach 100", "Attach 101", "Attach 102"], _engine.Calls.Where(c => c != "Restore"));
        NextCompleted();
        AssertIgnoresExplorerRestart();
    }

    [Fact]
    public async Task Created_AfterTranslucentTbWasClosed_Applies()
    {
        _engine.OtherTool = true;
        await Apply(1); // the switch stays on
        NextCompleted();
        _engine.OtherTool = false;

        Assert.Equal(TaskbarResult.Applied, RestartExplorer());
    }

    // ---- situations ----

    private const nint Main = 100, Second = 200;
    private const uint DesktopTint = 1, WindowTint = 5, MaximizedTint = 6, StartTint = 7, TaskViewTint = 8;

    private static readonly TaskbarSituation Nothing = new(), Visible = new() { Visible = true },
        Maximized = new() { Visible = true, Maximized = true }, Start = new() { Start = true }, TaskView = new() { TaskView = true };

    private static TaskbarLooks Situations() => new()
    {
        Desktop = new() { Argb = DesktopTint },
        VisibleWindow = new() { Enabled = true, Argb = WindowTint },
        MaximizedWindow = new() { Enabled = true, Argb = MaximizedTint },
        StartOpened = new() { Enabled = true, Argb = StartTint },
        TaskViewOpened = new() { Enabled = true, Argb = TaskViewTint },
    };

    /// <summary>Applies all situations with nothing open yet and forgets the calls made so far.</summary>
    private async Task ApplySituations()
    {
        Assert.Equal(TaskbarResult.Applied, await _controller.ApplyAsync(Situations()).WaitAsync(Safety));
        NextCompleted();
        _sensor.Raise((Main, Nothing), (Second, Nothing));
        Assert.Equal(["Attach 100", "Apply 1"], _engine.Calls);
        _engine.Forget();
    }

    private void WaitForCalls(params string[] expected)
    {
        Assert.True(SpinWait.SpinUntil(() => _engine.Calls.Count >= expected.Length, Safety), $"only [{string.Join(", ", _engine.Calls)}]");
        Assert.Equal(expected, _engine.Calls);
    }

    /// <summary>Gives a wrong extra call the chance to show up.</summary>
    private void AssertStaysAt(params string[] expected)
    {
        Thread.Sleep(100);
        Assert.Equal(expected, _engine.Calls);
    }

    [Fact]
    public async Task Situation_ChangesOnlyTheTaskbarOfItsMonitor()
    {
        await ApplySituations();

        _sensor.Raise((Main, Nothing), (Second, Maximized));
        WaitForCalls("ApplyTo 200 6");

        _sensor.Raise((Main, Visible), (Second, Maximized));
        WaitForCalls("ApplyTo 200 6", "ApplyTo 100 5");

        _sensor.Raise((Main, Visible), (Second, Nothing));
        WaitForCalls("ApplyTo 200 6", "ApplyTo 100 5", "ApplyTo 200 1");
        Assert.Empty(_completed); // following situations is not an attempt the card has to report
    }

    [Fact]
    public async Task Situation_IsFollowedAheadOfBusyPrograms()
    {
        // A program that opens a window often keeps every core busy just then. With normal priority the taskbar changed
        // up to 0.1 s later (measured while Chrome started).
        await ApplySituations();
        var priority = new TaskCompletionSource<ThreadPriority>();
        _engine.OnApplyTo = (_, _) => { priority.TrySetResult(Thread.CurrentThread.Priority); return FakeTaskbarEngine.Ok; };

        _sensor.Raise((Main, Maximized), (Second, Nothing));

        Assert.Equal(ThreadPriority.Highest, await priority.Task.WaitAsync(Safety));
    }

    [Fact]
    public async Task Situation_SameLook_DoesNotCallTheEngine()
    {
        await ApplySituations();
        _sensor.Raise((Main, Visible), (Second, Nothing));
        WaitForCalls("ApplyTo 100 5");

        _sensor.Raise((Main, Visible with { Search = true }), (Second, Nothing)); // search is switched off in these looks

        AssertStaysAt("ApplyTo 100 5");
    }

    [Fact]
    public async Task Situation_Burst_OnlyTheLastStateIsApplied()
    {
        await ApplySituations();
        var gate = new Gate();
        bool first = true;
        _engine.OnApplyTo = (_, _) => { if (first) { first = false; gate.Pass(); } return FakeTaskbarEngine.Ok; };
        _sensor.Raise((Main, Visible), (Second, Nothing));
        gate.WaitUntilEntered();

        for (int i = 0; i < 20; i++) _sensor.Raise((Main, i % 2 == 0 ? Maximized : Visible), (Second, Nothing));
        _sensor.Raise((Main, Start), (Second, Nothing));
        gate.Release();

        WaitForCalls("ApplyTo 100 5", "ApplyTo 100 7");
        AssertStaysAt("ApplyTo 100 5", "ApplyTo 100 7");
    }

    [Fact]
    public async Task Situation_KnownWhileAttaching_IsAppliedRightAway()
    {
        _engine.OnAttach = () => { _sensor.Raise((Main, Maximized), (Second, Nothing)); return FakeTaskbarEngine.Ok; };

        await _controller.ApplyAsync(Situations()).WaitAsync(Safety);

        Assert.Equal(["Attach 100", "Apply 1", "ApplyTo 100 6"], _engine.Calls);
    }

    [Fact]
    public async Task Situation_SwitchedOffAndOnWhileAttaching_IsKept()
    {
        // The sensor was never told to stop, so it does not report the same situation again.
        var gate = new Gate();
        _engine.OnAttach = () => { gate.Pass(); return FakeTaskbarEngine.Ok; };
        var first = _controller.ApplyAsync(Situations()).WaitAsync(Safety);
        gate.WaitUntilEntered();
        _sensor.Raise((Main, Maximized), (Second, Nothing));

        var off = Restore();
        var on = _controller.ApplyAsync(Situations()).WaitAsync(Safety);
        gate.Release();
        await Task.WhenAll(first, off, on);

        Assert.Equal("ApplyTo 100 6", _engine.Calls[^1]);
    }

    [Fact]
    public async Task Situation_FromBeforeSwitchingOff_IsForgotten()
    {
        await ApplySituations();
        _sensor.Raise((Main, Maximized), (Second, Nothing));
        WaitForCalls("ApplyTo 100 6");
        await Restore();
        _sensor.Raise((Main, Maximized), (Second, Nothing)); // was already on its way
        _engine.Forget();

        await _controller.ApplyAsync(Situations()).WaitAsync(Safety);

        AssertStaysAt("Apply 1");
    }

    [Fact]
    public async Task Apply_NewLooks_KeepsEachMonitorsSituation()
    {
        await ApplySituations();
        _sensor.Raise((Main, Nothing), (Second, Maximized));
        WaitForCalls("ApplyTo 200 6");
        _engine.Forget();
        var looks = Situations();
        looks.Desktop.Argb = 2;

        await _controller.ApplyAsync(looks).WaitAsync(Safety);

        Assert.Equal(["Apply 2", "ApplyTo 200 6"], _engine.Calls); // Apply resets every taskbar
    }

    [Fact]
    public async Task Apply_TakesACopyOfTheLooks()
    {
        var looks = Situations();
        await _controller.ApplyAsync(looks).WaitAsync(Safety);
        looks.VisibleWindow.Argb = 99; // the settings card edits its own object
        _engine.Forget();

        _sensor.Raise((Main, Visible));

        WaitForCalls("ApplyTo 100 5");
    }

    [Fact]
    public async Task Situation_NewMonitor_GetsItsOwnLook()
    {
        await ApplySituations();

        _sensor.Raise((Main, Nothing), (Second, Nothing), (300, Visible));

        WaitForCalls("ApplyTo 300 5");
    }

    [Fact]
    public async Task Situation_TaskbarIsGone_IsSkippedWithoutATimer()
    {
        await ApplySituations();
        bool timer = false;
        _onDelay = () => { timer = true; return Task.CompletedTask; };
        _engine.OnApplyTo = (taskbar, _) => taskbar == 300 ? FakeTaskbarEngine.NotFound : FakeTaskbarEngine.Ok; // monitor just unplugged

        _sensor.Raise((300, Visible), (Main, Visible), (Second, Nothing));

        WaitForCalls("ApplyTo 300 5", "ApplyTo 100 5"); // the others still change
        AssertStaysAt("ApplyTo 300 5", "ApplyTo 100 5");
        Assert.Empty(_completed); // not a failure: the switch must stay on
        Assert.False(timer);

        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.Ok; // a skipped taskbar does not count as done
        _sensor.Raise((300, Visible), (Main, Visible), (Second, Visible));
        WaitForCalls("ApplyTo 300 5", "ApplyTo 100 5", "ApplyTo 300 5", "ApplyTo 200 5");
    }

    [Fact]
    public async Task Situation_SkippedTaskbar_ForgetsItsOldLook()
    {
        await ApplySituations();
        _sensor.Raise((Main, Nothing), (Second, Visible));
        WaitForCalls("ApplyTo 200 5");
        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.NotFound;
        _sensor.Raise((Main, Nothing), (Second, Maximized));
        WaitForCalls("ApplyTo 200 5", "ApplyTo 200 6");

        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.Ok;
        _sensor.Raise((Main, Nothing), (Second, Visible));

        WaitForCalls("ApplyTo 200 5", "ApplyTo 200 6", "ApplyTo 200 5");
    }

    [Fact]
    public async Task Situation_BackgroundNotFoundYet_SkipsOnlyThatTaskbarUntilTheNextReading()
    {
        await ApplySituations();
        _engine.OnApplyTo = (taskbar, _) => taskbar == Second ? FakeTaskbarEngine.Fail : FakeTaskbarEngine.Ok; // monitor just plugged in

        _sensor.Raise((Second, Visible), (Main, Visible));

        WaitForCalls("ApplyTo 200 5", "ApplyTo 100 5");
        AssertStaysAt("ApplyTo 200 5", "ApplyTo 100 5"); // no attaching again, no restore
        Assert.Empty(_completed); // the switch must stay on
        Assert.Equal(1, _sensor.RepeatRequests); // or it would keep the wrong look until something changes

        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.Ok;
        _sensor.Raise((Second, Visible), (Main, Visible));
        WaitForCalls("ApplyTo 200 5", "ApplyTo 100 5", "ApplyTo 200 5");
        AssertStaysAt("ApplyTo 200 5", "ApplyTo 100 5", "ApplyTo 200 5");
        Assert.Equal(1, _sensor.RepeatRequests);
    }

    [Fact]
    public async Task Situation_BackgroundNotFoundWhileGoingBack_IsSentAgain()
    {
        await ApplySituations();
        _sensor.Raise((Main, Nothing), (Second, Visible));
        WaitForCalls("ApplyTo 200 5");
        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.Fail;
        _sensor.Raise((Main, Nothing), (Second, Nothing));
        WaitForCalls("ApplyTo 200 5", "ApplyTo 200 1");

        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.Ok;
        _sensor.Raise((Main, Nothing), (Second, Nothing)); // the look of all the others, but not known to be there

        WaitForCalls("ApplyTo 200 5", "ApplyTo 200 1", "ApplyTo 200 1");
    }

    [Fact]
    public async Task Situation_BackgroundNeverFound_IsLoggedOncePerTaskbar()
    {
        var log = new ConcurrentQueue<string>();
        using var controller = new TaskbarController(_engine, _sensor, _clock, _ => Task.CompletedTask, log.Enqueue);
        await controller.ApplyAsync(Situations()).WaitAsync(Safety);
        _engine.Forget();
        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.Fail;

        for (int i = 1; i <= 5; i++)
        {
            _sensor.Raise((Main, i % 2 == 0 ? Visible : Maximized), (Second, Nothing));
            Assert.True(SpinWait.SpinUntil(() => _engine.Count("ApplyTo") == i, Safety));
        }
        _sensor.Raise((Main, Nothing), (Second, Visible));
        Assert.True(SpinWait.SpinUntil(() => log.Count == 2, Safety));

        Assert.Equal(["taskbar 0x64: background not found yet", "taskbar 0xC8: background not found yet"], log);
    }

    [Fact]
    public async Task Apply_BackgroundOfOneTaskbarNotFoundYet_IsStillApplied()
    {
        _engine.OnAttach = () => { _sensor.Raise((Second, Visible), (Main, Maximized)); return FakeTaskbarEngine.Ok; };
        _engine.OnApplyTo = (taskbar, _) => taskbar == Second ? FakeTaskbarEngine.Fail : FakeTaskbarEngine.Ok;

        Assert.Equal(TaskbarResult.Applied, await _controller.ApplyAsync(Situations()).WaitAsync(Safety));

        Assert.Equal(["Attach 100", "Apply 1", "ApplyTo 200 5", "ApplyTo 100 6"], _engine.Calls);
    }

    [Fact]
    public async Task Situation_ExplorerJustDied_WaitsForTheNewOne()
    {
        await ApplySituations();
        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.NotReady;
        _engine.Taskbar = 0;
        var waiting = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        _onDelay = () => { waiting.TrySetResult(); return new TaskCompletionSource().Task; };

        _sensor.Raise((Main, Visible), (Second, Nothing));
        await waiting.Task.WaitAsync(Safety);
        Assert.Empty(_completed); // not a failure: the switch must stay on

        _engine.OnApplyTo = (_, _) => FakeTaskbarEngine.Ok;
        _engine.Taskbar = 101;
        _controller.OnTaskbarCreated();
        Assert.Equal(TaskbarResult.Applied, NextCompleted());
        Assert.Equal((TaskbarStateResolver.Needs(Situations()), (nint)101), _sensor.Watching);
    }

    [Theory]
    [InlineData(FakeTaskbarEngine.Timeout)]
    [InlineData(FakeTaskbarEngine.NotReady)]
    public async Task Situation_ApplyToKeepsFailing_IsReportedOnce(int error)
    {
        await ApplySituations();
        _engine.OnApplyTo = (_, _) => error;

        _sensor.Raise((Main, Visible), (Second, Nothing));

        Assert.Equal(TaskbarResult.Failed, NextCompleted());
        Assert.Equal("Restore", _engine.Calls[^1]);
        Assert.Equal(TaskbarWatch.None, _sensor.Watching.What);
        var calls = _engine.Calls;
        _sensor.Raise((Main, Maximized), (Second, Nothing));
        AssertStaysAt([.. calls]);
    }

    [Fact]
    public async Task Created_ReappliesTheSituationOfEachMonitor()
    {
        await ApplySituations();
        _engine.Forget();
        _engine.OnAttach = () => { _sensor.Raise((101, Visible), (201, Maximized)); return FakeTaskbarEngine.Ok; };

        Assert.Equal(TaskbarResult.Applied, RestartExplorer());

        Assert.Equal(["Attach 101", "Apply 1", "ApplyTo 101 5", "ApplyTo 201 6"], _engine.Calls);
    }

    [Fact]
    public async Task Preview_ShowsTheEditedLookEverywhereAndGoesBack()
    {
        await ApplySituations();
        _sensor.Raise((Main, Visible), (Second, Nothing));
        WaitForCalls("ApplyTo 100 5");
        _engine.Forget();

        _controller.Preview(TaskbarState.StartOpened);
        WaitForCalls("Apply 7");
        _sensor.Raise((Main, Maximized), (Second, Nothing)); // must not disturb the preview
        AssertStaysAt("Apply 7");

        _controller.Preview(null);
        WaitForCalls("Apply 7", "Apply 1", "ApplyTo 100 6");
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public async Task Preview_WhileAnotherToolIsRunning_TouchesNothing(bool toolStartedLater)
    {
        if (toolStartedLater) await ApplySituations();
        _engine.OtherTool = true;
        Assert.Equal(TaskbarResult.OtherToolRunning, await _controller.ApplyAsync(Situations()).WaitAsync(Safety));

        _engine.Forget();

        _controller.Preview(TaskbarState.StartOpened);
        _sensor.Raise((Main, Maximized), (Second, Nothing)); // was already on its way

        AssertStaysAt();
    }

    [Fact]
    public async Task Preview_OfASwitchedOffSituation_StillShowsIt()
    {
        await ApplySituations();
        var looks = Situations();
        looks.BatterySaver = new() { Argb = 9 }; // still off: the user picks the look first
        _controller.Preview(TaskbarState.BatterySaver);
        await _controller.ApplyAsync(looks).WaitAsync(Safety);

        Assert.Equal("Apply 9", _engine.Calls[^1]);
    }

    [Fact]
    public void Preview_WhileOff_TouchesNothing()
    {
        _controller.Preview(TaskbarState.StartOpened);
        _controller.Preview(null);

        AssertStaysAt();
        Assert.False(_sensor.EverWatched);
    }

    [Fact]
    public async Task Watch_FollowsTheSwitches()
    {
        await _controller.ApplyAsync(Look(1)).WaitAsync(Safety);
        Assert.False(_sensor.EverWatched); // nothing switched on: no events at all

        await _controller.ApplyAsync(Situations()).WaitAsync(Safety);
        Assert.Equal((TaskbarWatch.Windows | TaskbarWatch.Maximized | TaskbarWatch.Start | TaskbarWatch.TaskView, Main), _sensor.Watching);

        await _controller.ApplyAsync(Look(1)).WaitAsync(Safety);
        Assert.Equal(TaskbarWatch.None, _sensor.Watching.What);
    }

    [Fact]
    public async Task Restore_StopsWatchingAndIgnoresLateEvents()
    {
        await ApplySituations();
        await Restore();

        Assert.Equal(TaskbarWatch.None, _sensor.Watching.What);
        _sensor.Raise((Main, Maximized), (Second, Nothing));
        AssertStaysAt("Restore");
    }

    [Theory]
    [InlineData(FakeTaskbarEngine.Fail)]
    [InlineData(FakeTaskbarEngine.OtherVersion)]
    public async Task Apply_NotPossible_StopsWatching(int attach)
    {
        _engine.OnAttach = () => attach;

        await _controller.ApplyAsync(Situations()).WaitAsync(Safety);

        Assert.Equal(TaskbarWatch.None, _sensor.Watching.What);
    }

    [Fact]
    public async Task Apply_WithTranslucentTb_WatchesNothing()
    {
        _engine.OtherTool = true;

        await _controller.ApplyAsync(Situations()).WaitAsync(Safety);

        Assert.Equal(TaskbarWatch.None, _sensor.Watching.What);
    }

    [Fact]
    public async Task Dispose_EndsTheSensorAndIgnoresLateEvents()
    {
        await ApplySituations();

        _controller.Dispose();
        _sensor.Raise((Main, Maximized), (Second, Nothing));

        Assert.True(_sensor.Disposed);
        AssertStaysAt();
    }

    // ---- shutting down ----

    [Fact]
    public async Task Dispose_DuringRetryWait_StopsWithoutReportingFailure()
    {
        var waiting = new TaskCompletionSource();
        _engine.OnAttach = () => FakeTaskbarEngine.Timeout;
        _onDelay = () => { waiting.SetResult(); return new TaskCompletionSource().Task; };
        var apply = Apply(1);
        await waiting.Task.WaitAsync(Safety);

        _controller.Dispose();

        Assert.NotEqual(TaskbarResult.Failed, await apply); // Failed would save the switch as off
        Assert.Empty(_completed);
        Assert.Equal(1, _engine.Count("Attach"));
    }

    [Fact]
    public async Task Dispose_KeepsRestoreThatIsStillWaiting()
    {
        var gate = new Gate();
        _engine.OnApply = _ => { gate.Pass(); return FakeTaskbarEngine.Ok; };
        var apply = Apply(1);
        gate.WaitUntilEntered();
        var restore = Restore();

        _controller.Dispose();
        gate.Release();
        await restore;
        await apply;

        Assert.Equal("Restore", _engine.Calls[^1]);
    }

    [Fact]
    public async Task Apply_AfterDispose_TouchesNothing()
    {
        _controller.Dispose();

        Assert.NotEqual(TaskbarResult.Failed, await Apply(1));
        _controller.OnTaskbarCreated();
        await Restore();

        Assert.Empty(_engine.Calls);
        Assert.Empty(_completed);
    }

    [Fact]
    public void CreateDefault_IsTheRealController() // only created: applying would reach the real Explorer
    {
        using var c = TaskbarControllers.CreateDefault();

        Assert.IsType<TaskbarController>(c);
    }
}
