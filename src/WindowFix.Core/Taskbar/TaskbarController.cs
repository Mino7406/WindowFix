using WindowFix.Core.Lock;
using WindowFix.Core.Model;

namespace WindowFix.Core.Taskbar;

/// <summary>
/// Decides when Explorer gets touched. Callers and the sensor only leave a note behind; one background worker does the
/// work, so there is never more than one engine call at a time and the UI thread never waits for Explorer. At most one job
/// is waiting: a newer call replaces it, and everyone who waited for the replaced job gets the outcome of the one that
/// really ran. Situation changes are not even jobs, only a flag: the worker then compares the latest state with what is
/// shown, so a burst of events costs one comparison.
/// </summary>
/// <remarks>
/// <see cref="TaskbarResult.Failed"/> makes the app switch the feature off, so problems are only reported when nothing
/// newer is waiting. A call that <see cref="RestoreAsync"/> or <see cref="Dispose"/> cancelled ends as
/// <see cref="TaskbarResult.Applied"/> without a <see cref="Completed"/> event.
/// </remarks>
public sealed class TaskbarController : ITaskbarController
{
    private const int TimedOut = unchecked((int)0x80070102);           // HRESULT_FROM_WIN32(WAIT_TIMEOUT)
    private const int WindowGone = unchecked((int)0x80070578);         // HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE)
    private const int OtherVersionLoaded = unchecked((int)0x80070666); // HRESULT_FROM_WIN32(ERROR_PRODUCT_VERSION)
    private const int NoSuchTaskbar = unchecked((int)0x80070490);      // HRESULT_FROM_WIN32(ERROR_NOT_FOUND)
    private const int BackgroundNotFound = unchecked((int)0x80004005); // E_FAIL, from ApplyTo only: another call looks again

    private const int AttachTimeoutMs = 5000;
    private const int MaxAttachAttempts = 3;
    private static readonly TimeSpan AttachRetryDelay = TimeSpan.FromSeconds(10);

    /// <summary>This many new Explorers within the window means something (maybe our DLL) keeps killing it: stop.</summary>
    private const int MaxRestarts = 3;
    private static readonly TimeSpan RestartWindow = TimeSpan.FromSeconds(60);

    private sealed class Job(bool restores)
    {
        /// <summary>true = put the original taskbar back, false = apply what is wanted when the job gets to it.</summary>
        public bool Restores = restores;
        /// <summary>Has not looked at what is wanted yet, so it also does the work of newer apply calls.</summary>
        public bool TakesNewerLooks;
        public readonly TaskCompletionSource<TaskbarResult> Done = new(TaskCreationOptions.RunContinuationsAsynchronously);
    }

    /// <param name="Everywhere">Look of every taskbar not listed in <paramref name="Single"/>, also of ones that show up later.</param>
    private readonly record struct Target(TaskbarAppearance Everywhere, List<(nint Taskbar, TaskbarAppearance Look)> Single);

    private readonly ITaskbarEngine _engine;
    private readonly ITaskbarSensor _sensor;
    private readonly IClock _clock;
    private readonly Func<TimeSpan, Task> _delay;
    private readonly Action<string>? _log;

    private readonly System.Threading.Lock _gate = new(); // "Lock" alone is the WindowFix.Core.Lock namespace
    // Guarded by _gate.
    private Job? _current;
    private Job? _next;
    private TaskCompletionSource? _wake; // ends the wait between attach attempts early
    private bool _running;
    private bool _disposed;
    private TaskbarLooks? _wanted;       // null = off: never applied, restored or given up
    private TaskbarState? _preview;
    private bool _watching;
    private IReadOnlyList<TaskbarReading> _readings = []; // kept as long as the sensor watches: it reports only changes
    private bool _stale;                 // situation or preview changed: compare with what is shown
    private nint _attachedTo;            // taskbar the DLL is ready in, 0 = attach first
    private nint _knownTaskbar;          // last taskbar seen since the feature went on; another one means Explorer restarted
    private readonly Queue<DateTime> _restarts = [];
    // Worker only.
    private bool _mayBeChanged;
    private bool _showing;               // the last apply worked, so the two fields below are what the taskbars show
    private TaskbarAppearance _everywhere;
    private readonly Dictionary<nint, TaskbarAppearance?> _single = []; // null = skipped, so nobody knows
    private readonly HashSet<nint> _loggedNotFound = []; // one line per taskbar is enough

    /// <param name="log">Gets one line per problem, from a background thread.</param>
    public TaskbarController(ITaskbarEngine engine, ITaskbarSensor sensor, IClock clock, Func<TimeSpan, Task> delay, Action<string>? log = null)
    {
        _engine = engine;
        _sensor = sensor;
        _clock = clock;
        _delay = delay;
        _log = log;
        _sensor.Changed += OnReadings;
    }

    public bool IsSupported => _engine.IsSupported;

    public event Action<TaskbarResult>? Completed;

    public Task<TaskbarResult> ApplyAsync(TaskbarLooks looks)
    {
        var copy = looks.Copy();
        lock (_gate)
        {
            if (_disposed) return Task.FromResult(TaskbarResult.Applied);
            if (_wanted is null)
            {
                _restarts.Clear(); // switched on (again): earlier restarts no longer count
                _knownTaskbar = 0;
            }
            _wanted = copy;
            return _next is null && _current is { TakesNewerLooks: true } current ? current.Done.Task : Post(restores: false);
        }
    }

    public void Preview(TaskbarState? state)
    {
        lock (_gate)
        {
            if (_preview == state) return;
            _preview = state;
            CompareSoon();
        }
    }

    public Task RestoreAsync()
    {
        lock (_gate)
        {
            if (_disposed) return Task.CompletedTask;
            _wanted = null;
            return Post(restores: true);
        }
    }

    public void OnTaskbarCreated()
    {
        lock (_gate)
        {
            _attachedTo = 0;
            if (!_disposed && _wanted is not null) Post(restores: false);
        }
    }

    /// <summary>
    /// Stops applying, watching and retrying; a restore that is still waiting runs. Does not restore by itself: the DLL
    /// puts the original taskbar back when this process ends.
    /// </summary>
    public void Dispose()
    {
        lock (_gate)
        {
            if (_disposed) return;
            _disposed = true;
            _wanted = null;
            if (_next is { Restores: false } waiting)
            {
                waiting.Done.TrySetResult(TaskbarResult.Applied);
                _next = null;
            }
            _wake?.TrySetResult();
        }
        _sensor.Changed -= OnReadings;
        _sensor.Dispose();
    }

    private void OnReadings(IReadOnlyList<TaskbarReading> readings)
    {
        lock (_gate)
        {
            if (!_watching) return; // was still on its way
            _readings = readings;
            CompareSoon();
        }
    }

    /// <summary>Call with _gate held.</summary>
    private void CompareSoon()
    {
        if (_disposed || _wanted is null) return;
        _stale = true;
        StartWorker();
    }

    /// <summary>Call with _gate held.</summary>
    private Task<TaskbarResult> Post(bool restores)
    {
        _next ??= new Job(restores);
        _next.Restores = restores;
        _wake?.TrySetResult();
        StartWorker();
        return _next.Done.Task;
    }

    private void StartWorker()
    {
        if (_running) return;
        _running = true;
        // Not on the thread pool: while a program starts and keeps every core busy, that took up to 0.1 s to begin, and the
        // taskbar changed visibly later than the window. The work itself is a message or two to Explorer.
        new Thread(() => _ = WorkAsync()) { IsBackground = true, Priority = ThreadPriority.Highest, Name = "WindowFix taskbar worker" }.Start();
    }

    /// <summary>Something newer replaced the running job. Call with _gate held.</summary>
    private bool Overtaken => _next is not null || _disposed;

    private async Task WorkAsync()
    {
        while (true)
        {
            Job? job;
            lock (_gate)
            {
                job = _current = _next;
                _next = null;
                if (job is null && !_stale)
                {
                    _running = false;
                    return;
                }
                if (job is { Restores: false }) job.TakesNewerLooks = true;
            }

            if (job is null)
            {
                FollowSituation();
            }
            else if (job.Restores)
            {
                StopWatching();
                Restore();
                job.Done.TrySetResult(TaskbarResult.Applied);
            }
            else
            {
                Finish(job, await TryApplyAsync(job).ConfigureAwait(false));
            }
        }
    }

    // ---------- apply ----------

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
            job.TakesNewerLooks = false;
            overtaken = Overtaken;
            if (result == TaskbarResult.Failed) _attachedTo = 0;
        }
        if (result != TaskbarResult.Applied && !overtaken)
        {
            StopWatching();
            _showing = false; // a preview must not paint over another tool either
            // The switch goes off after a failure, so the taskbar must not stay half changed. And another tool may have
            // started after us: our look must not stay on top of its own.
            if (result is TaskbarResult.Failed or TaskbarResult.OtherToolRunning) Restore();
        }
        return result;
    }

    private async Task<TaskbarResult?> ApplyJobAsync(Job job)
    {
        if (!_engine.IsSupported) return TaskbarResult.Unsupported;

        for (int attempt = 1; ; attempt++)
        {
            if (_engine.IsOtherToolRunning()) return TaskbarResult.OtherToolRunning;

            nint taskbar = _engine.FindTaskbar();
            bool restartsTooOften, attached;
            TaskbarWatch needs;
            lock (_gate)
            {
                if (Overtaken) return null;
                restartsTooOften = !MayUse(taskbar);
                attached = taskbar != 0 && taskbar == _attachedTo;
                needs = TaskbarStateResolver.Needs(_wanted!);
            }
            if (restartsTooOften)
            {
                Log($"Explorer restarted {MaxRestarts} times within {RestartWindow.TotalSeconds:0} s, giving up");
                return TaskbarResult.Failed;
            }

            // Before attaching, so the first look already fits the situation.
            if (taskbar != 0) Watch(needs, taskbar);
            if (attached) break;

            int hr = TimedOut; // no taskbar right now: Explorer is restarting, look again later
            if (taskbar != 0)
            {
                _mayBeChanged = true;
                _showing = false;
                hr = _engine.Attach(taskbar, Environment.ProcessId, AttachTimeoutMs);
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
            // Explorer ended meanwhile: not a failure, the next one gets its own attempt (MayUse stops an endless loop).
            bool mayWorkLater = hr is TimedOut or WindowGone || _engine.FindTaskbar() != taskbar;
            if (!mayWorkLater || attempt == MaxAttachAttempts) return TaskbarResult.Failed;
            if (!await WaitToRetryAsync().ConfigureAwait(false)) return null;
        }

        Target target;
        TaskbarWatch latestNeeds;
        nint attachedTo;
        lock (_gate)
        {
            if (Overtaken) return null;
            job.TakesNewerLooks = false;
            target = LatestTarget();
            latestNeeds = TaskbarStateResolver.Needs(_wanted!);
            attachedTo = _attachedTo;
        }
        Watch(latestNeeds, attachedTo); // the switches may have changed while attaching
        _showing = false;
        _mayBeChanged = true; // also when still attached from before the last restore
        int applied = Show(target);
        if (applied < 0)
        {
            Log($"apply 0x{applied:X8}");
            return TaskbarResult.Failed;
        }
        _showing = true;
        return TaskbarResult.Applied;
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

        var now = _clock.UtcNow;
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
        await Task.WhenAny(_delay(AttachRetryDelay), woken).ConfigureAwait(false);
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

    // ---------- situations ----------

    /// <summary>What the taskbars should look like now. Call with _gate held and _wanted set.</summary>
    private Target LatestTarget()
    {
        _stale = false;
        var looks = _wanted!;
        if (_preview is { } edited) return new(TaskbarAppearance.From(looks.For(edited)), []);
        return new(TaskbarAppearance.From(looks.Desktop),
            [.. _readings.Select(r => (r.Taskbar, TaskbarAppearance.From(looks.For(TaskbarStateResolver.Resolve(looks, r.Situation)))))]);
    }

    /// <summary>The situation or the preview changed: touch only the taskbars that look different now.</summary>
    private void FollowSituation()
    {
        Target target;
        lock (_gate)
        {
            _stale = false;
            if (Overtaken || _wanted is null) return;
            target = LatestTarget();
        }
        if (!_showing) return; // e.g. TranslucentTB is running

        int hr;
        try
        {
            hr = Show(target);
        }
        catch (Exception ex)
        {
            Log($"follow failed: {ex}");
            hr = int.MinValue;
        }
        if (hr >= 0) return;

        // Most likely Explorer just ended. A complete apply finds out: it waits for a new taskbar, attaches again, and
        // reports a failure if there is a real one.
        Log($"follow 0x{hr:X8}, attaching again");
        _showing = false;
        lock (_gate)
        {
            _attachedTo = 0;
            if (!Overtaken && _wanted is not null) Post(restores: false);
        }
    }

    /// <summary>
    /// Brings the taskbars from what they show to <paramref name="target"/>. A complete apply (<see cref="_showing"/> is
    /// false) sets everything again, because another program may have changed the taskbar meanwhile.
    /// </summary>
    private int Show(Target target)
    {
        if (!_showing || target.Everywhere != _everywhere)
        {
            int hr = _engine.Apply(target.Everywhere);
            if (hr < 0) return hr;
            _everywhere = target.Everywhere;
            _single.Clear(); // the DLL forgets single looks too
        }

        bool again = false;
        foreach (var (taskbar, look) in target.Single)
        {
            if (look == _single.GetValueOrDefault(taskbar, _everywhere)) continue; // never true for null
            int hr = _engine.ApplyTo(taskbar, look);
            if (hr is NoSuchTaskbar or BackgroundNotFound)
            {
                // Its monitor was just unplugged or plugged in. That must not switch the whole feature off.
                _single[taskbar] = null;
                if (hr == NoSuchTaskbar) continue; // the next reading leaves it out
                again = true;
                if (_loggedNotFound.Add(taskbar)) Log($"taskbar 0x{taskbar:X}: background not found yet");
            }
            else if (hr < 0) return hr;
            else _single[taskbar] = look;
        }

        if (again) RepeatNextReading();
        return 0;
    }

    private void RepeatNextReading()
    {
        try
        {
            _sensor.RepeatNextReading();
        }
        catch (Exception ex)
        {
            Log($"watch failed: {ex}");
        }
    }

    /// <summary>Situations are an extra: a problem with watching them must not stop the taskbar from being changed.</summary>
    private void Watch(TaskbarWatch what, nint taskbar)
    {
        bool on = what != TaskbarWatch.None;
        if (on)
            lock (_gate) _watching = true; // before the first report can come
        try
        {
            _sensor.Watch(what, on ? taskbar : 0);
        }
        catch (Exception ex)
        {
            Log($"watch failed: {ex}");
        }
        if (on) return;
        lock (_gate)
        {
            _watching = false;
            _readings = [];
        }
    }

    private void StopWatching() => Watch(TaskbarWatch.None, 0);

    // ---------- restore ----------

    private void Restore()
    {
        _showing = false;
        if (!_mayBeChanged) return;
        try
        {
            int hr = _engine.Restore();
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
        try { _log?.Invoke(message); } catch (Exception) { /* diagnostics must not stop the worker */ }
    }
}
