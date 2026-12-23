using WindowFix.Core.Taskbar;

namespace WindowFix.Core.Tests.Fakes;

/// <summary>Stands in for Windows' events. Remembers what the controller asked to watch.</summary>
internal sealed class FakeTaskbarSensor : ITaskbarSensor
{
    private readonly object _gate = new();
    private readonly List<(TaskbarWatch What, nint Taskbar)> _requests = [];

    public event Action<IReadOnlyList<TaskbarReading>>? Changed;
    public bool Disposed { get; private set; }

    public (TaskbarWatch What, nint Taskbar) Watching { get { lock (_gate) return _requests.Count == 0 ? default : _requests[^1]; } }
    public bool EverWatched { get { lock (_gate) return _requests.Any(r => r.What != TaskbarWatch.None); } }

    public void Watch(TaskbarWatch what, nint taskbar)
    {
        lock (_gate) _requests.Add((what, taskbar));
    }

    public int RepeatRequests => Volatile.Read(ref _repeatRequests);
    private int _repeatRequests;

    public void RepeatNextReading() => Interlocked.Increment(ref _repeatRequests);

    public void Raise(params (nint Taskbar, TaskbarSituation Situation)[] now) =>
        Changed?.Invoke([.. now.Select(n => new TaskbarReading(n.Taskbar, n.Situation))]);

    public void Dispose() => Disposed = true;
}
