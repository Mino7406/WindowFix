using WindowFix.Core.Lock;
using WindowFix.Core.Model;

namespace WindowFix.Core.Taskbar;

/// <summary>
/// Decides when Explorer gets touched. Callers only leave a job behind; one background worker runs the jobs, so there is
/// never more than one engine call at a time and the UI thread never waits for Explorer. At most one job is waiting:
/// a newer call replaces it, and everyone who waited for the replaced job gets the outcome of the one that really ran.
/// </summary>
/// <remarks>
/// <see cref="TaskbarResult.Failed"/> makes the app switch the feature off, so problems are only reported when nothing
/// newer is waiting. A call that <see cref="RestoreAsync"/> or <see cref="Dispose"/> cancelled ends as
/// <see cref="TaskbarResult.Applied"/> without a <see cref="Completed"/> event.
/// </remarks>
public sealed class TaskbarController(ITaskbarEngine engine, IClock clock, Func<TimeSpan, Task> delay, Action<string>? log = null)
    : ITaskbarController
{
    private const int TimedOut = unchecked((int)0x80070102);        // HRESULT_FROM_WIN32(WAIT_TIMEOUT)
    private const int OtherVersionLoaded = unchecked((int)0x80070666); // HRESULT_FROM_WIN32(ERROR_PRODUCT_VERSION)

    private const int AttachTimeoutMs = 5000;
    private const int MaxAttachAttempts = 3;
    private static readonly TimeSpan AttachRetryDelay = TimeSpan.FromSeconds(10);

    /// <summary>This many new Explorers within the window means something (maybe our DLL) keeps killing it: stop.</summary>
    private const int MaxRestarts = 3;
    private static readonly TimeSpan RestartWindow = TimeSpan.FromSeconds(60);

    private sealed class Job
    {
        /// <summary>null = put the original taskbar back.</summary>
        public TaskbarAppearance? Look;
        /// <summary>Not applied yet, so a newer look can still replace <see cref="Look"/>.</summary>
        public bool TakesNewerLook;
        public readonly TaskCompletionSource<TaskbarResult> Done = new(TaskCreationOptions.RunContinuationsAsynchronously);
    }

    private readonly System.Threading.Lock _gate = new(); // "Lock" alone is the WindowFix.Core.Lock namespace
    // Guarded by _gate.
    private Job? _current;
    private Job? _next;
    private TaskCompletionSource? _wake; // ends the wait between attach attempts early
    private bool _running;
    private bool _disposed;
    private TaskbarAppearance? _wanted;  // null = off: never applied, restored or given up
    private nint _attachedTo;            // taskbar the DLL is ready in, 0 = attach first
    private nint _knownTaskbar;          // last taskbar seen since the feature went on; another one means Explorer restarted
    private readonly Queue<DateTime> _restarts = [];
    // Worker only.
    private bool _mayBeChanged;

    public bool IsSupported => engine.IsSupported;

    public event Action<TaskbarResult>? Completed;

    // TODO(situations): only the desktop look so far.
    public Task<TaskbarResult> ApplyAsync(TaskbarLooks looks) => ApplyAsync(TaskbarAppearance.From(looks.Desktop));

    public void Preview(TaskbarState? state) { }

    public Task<TaskbarResult> ApplyAsync(TaskbarAppearance appearance)
    {
        lock (_gate)
        {
            if (_disposed) return Task.FromResult(TaskbarResult.Applied);
            if (_wanted is null)
            {
                _restarts.Clear(); // switched on (again): earlier restarts no longer count
                _knownTaskbar = 0;
            }
            _wanted = appearance;
            if (_next is null && _current is { TakesNewerLook: true } current)
            {
                current.Look = appearance;
                return current.Done.Task;
            }
            return Post(appearance);
        }
    }

    public Task RestoreAsync()
    {
        lock (_gate)
        {
            if (_disposed) return Task.CompletedTask;
            _wanted = null;
            return Post(null);
        }
    }

    public void OnTaskbarCreated()
    {
        lock (_gate)
        {
            _attachedTo = 0;
            if (!_disposed && _wanted is { } look) Post(look);
        }
    }

    /// <summary>
    /// Stops applying and retrying; a restore that is still waiting runs. Does not restore by itself: the DLL puts the
    /// original taskbar back when this process ends.
    /// </summary>
    public void Dispose()
    {
        lock (_gate)
        {
            if (_disposed) return;
            _disposed = true;
            _wanted = null;
            if (_next is { Look: not null } waiting)
            {
                waiting.Done.TrySetResult(TaskbarResult.Applied);
                _next = null;
            }
            _wake?.TrySetResult();
        }
    }

    /// <summary>Call with _gate held.</summary>
    private Task<TaskbarResult> Post(TaskbarAppearance? look)
    {
        _next ??= new Job();
        _next.Look = look;
        _wake?.TrySetResult();
        if (!_running)
        {
            _running = true;
            _ = Task.Run(RunJobsAsync);
        }
        return _next.Done.Task;
    }

    /// <summary>Something newer replaced the running job. Call with _gate held.</summary>
    private bool Overtaken => _next is not null || _disposed;

    private async Task RunJobsAsync()
    {
        while (true)
        {
            Job job;
            lock (_gate)
            {
                _current = _next;
                _next = null;
                if (_current is null)
                {
                    _running = false;
                    return;
                }
                job = _current;
                job.TakesNewerLook = job.Look is not null;
            }

            if (job.Look is null)
            {
                Restore();
                job.Done.TrySetResult(TaskbarResult.Applied);
            }
            else
            {
                Finish(job, await TryApplyAsync(job).ConfigureAwait(false));
            }
        }
    }

    /// <summary>null = overtaken before anything was applied.</summary>
    private async Task<TaskbarResult?> TryApplyAsync(Job job)
    {
        TaskbarResult? result;
        try
        {
            result = await ApplyJobAsync(job).ConfigureAwait(false);
        }
        catch (Exception ex) // e.g. the DLL file is locked or blocked by antivirus; the worker must survive anything
        {
            Log($"failed: {ex}");
            result = TaskbarResult.Failed;
        }

        bool overtaken;
        lock (_gate)
        {
            job.TakesNewerLook = false;
            overtaken = Overtaken;
            if (result == TaskbarResult.Failed) _attachedTo = 0;
        }
        // The switch goes off after a failure, so the taskbar must not stay half changed.
        if (result == TaskbarResult.Failed && !overtaken) Restore();
        return result;
    }

    private async Task<TaskbarResult?> ApplyJobAsync(Job job)
    {
        if (!engine.IsSupported) return TaskbarResult.Unsupported;

        for (int attempt = 1; ; attempt++)
        {
            if (engine.IsOtherToolRunning()) return TaskbarResult.OtherToolRunning;

            nint taskbar = engine.FindTaskbar();
            bool restartsTooOften;
            lock (_gate)
            {
                if (Overtaken) return null;
                restartsTooOften = !MayUse(taskbar);
                if (!restartsTooOften && taskbar != 0 && taskbar == _attachedTo) break;
            }
            if (restartsTooOften)
            {
                Log($"Explorer restarted {MaxRestarts} times within {RestartWindow.TotalSeconds:0} s, giving up");
                return TaskbarResult.Failed;
            }

            int hr = TimedOut; // no taskbar right now: Explorer is restarting, look again later
            if (taskbar != 0)
            {
                _mayBeChanged = true;
                hr = engine.Attach(taskbar, Environment.ProcessId, AttachTimeoutMs);
            }

            lock (_gate)
            {
                if (Overtaken) return null;
                if (hr >= 0)
                {
                    _attachedTo = taskbar;
                    break;
                }
            }
            Log(taskbar == 0 ? $"attempt {attempt}: no taskbar" : $"attempt {attempt}: attach 0x{hr:X8}");
            if (hr == OtherVersionLoaded) return TaskbarResult.RestartNeeded;
            if (hr != TimedOut || attempt == MaxAttachAttempts) return TaskbarResult.Failed;
            if (!await WaitToRetryAsync().ConfigureAwait(false)) return null;
        }

        TaskbarAppearance look;
        lock (_gate)
        {
            if (Overtaken) return null;
            job.TakesNewerLook = false;
            look = job.Look!.Value;
        }
        int applied = engine.Apply(look);
        if (applied >= 0) return TaskbarResult.Applied;
        Log($"apply 0x{applied:X8}");
        return TaskbarResult.Failed;
    }

    /// <summary>
    /// Counts Explorer restarts by their taskbar window instead of by "TaskbarCreated": Windows also sends that message
    /// when the primary monitor's scaling changes, and it can arrive after a retry already met the new Explorer.
    /// Call with _gate held. False = Explorer restarted too often, leave it alone.
    /// </summary>
    private bool MayUse(nint taskbar)
    {
        if (taskbar == 0 || taskbar == _knownTaskbar) return true;
        bool first = _knownTaskbar == 0;
        _knownTaskbar = taskbar;
        if (first) return true;

        var now = clock.UtcNow;
        while (_restarts.Count > 0 && now - _restarts.Peek() >= RestartWindow) _restarts.Dequeue();
        _restarts.Enqueue(now);
        return _restarts.Count < MaxRestarts;
    }

    /// <summary>False when something newer arrived meanwhile.</summary>
    private async Task<bool> WaitToRetryAsync()
    {
        Task woken;
        lock (_gate)
        {
            if (Overtaken) return false;
            _wake = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            woken = _wake.Task;
        }
        await Task.WhenAny(delay(AttachRetryDelay), woken).ConfigureAwait(false);
        lock (_gate)
        {
            _wake = null;
            return !Overtaken;
        }
    }

    private void Finish(Job job, TaskbarResult? result)
    {
        lock (_gate)
        {
            if (Overtaken && result is not TaskbarResult.Applied) // outdated: only the newer call is worth reporting
            {
                if (_next is null) job.Done.TrySetResult(TaskbarResult.Applied); // disposed
                else _ = ForwardAsync(_next.Done.Task, job.Done);
                return;
            }
            if (result == TaskbarResult.Failed) _wanted = null; // no more attempts until the user switches it on again
            if (_disposed) result = null;
        }

        if (result is { } r) Report(r);
        job.Done.TrySetResult(result ?? TaskbarResult.Applied);
    }

    private static async Task ForwardAsync(Task<TaskbarResult> from, TaskCompletionSource<TaskbarResult> to) =>
        to.TrySetResult(await from.ConfigureAwait(false));

    private void Report(TaskbarResult result)
    {
        try
        {
            Completed?.Invoke(result);
        }
        catch (Exception ex) // a handler that fails while the app closes must not stop the worker
        {
            Log($"handler failed: {ex}");
        }
    }

    private void Restore()
    {
        if (!_mayBeChanged) return;
        try
        {
            int hr = engine.Restore();
            if (hr >= 0) _mayBeChanged = false;
            else Log($"restore 0x{hr:X8}");
        }
        catch (Exception ex)
        {
            Log($"restore failed: {ex}");
        }
    }

    /// <summary>Only problems are logged. Never call with _gate held: the log is a file.</summary>
    private void Log(string message)
    {
        try { log?.Invoke(message); } catch (Exception) { /* diagnostics must not stop the worker */ }
    }
}
