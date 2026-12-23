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
    private readonly BlockingCollection<TaskbarResult> _completed = [];
    private readonly ConcurrentQueue<TimeSpan> _delays = [];
    private readonly TaskbarController _controller;
    private Func<Task> _onDelay = () => Task.CompletedTask;

    public TaskbarControllerTests()
    {
        _controller = new TaskbarController(_engine, _clock, ts =>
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

    private static TaskbarAppearance Look(uint tint) => new(TaskbarEffect.Color, tint, true);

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
        using var controller = new TaskbarController(_engine, _clock, _ => Task.CompletedTask, log.Enqueue);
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
        using var controller = new TaskbarController(_engine, _clock, _ => Task.CompletedTask, _ => throw new IOException());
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

    [Fact]
    public async Task ExplorerDiesOnEveryAttach_StopsAfterThreeExplorers()
    {
        // The worst case: our DLL is what kills Explorer, and each new Explorer asks for it again.
        _engine.OnAttach = () =>
        {
            _engine.RestartExplorer();
            _controller.OnTaskbarCreated();
            return FakeTaskbarEngine.Timeout;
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
