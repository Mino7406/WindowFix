using WindowFix.Core.Taskbar;

namespace WindowFix.Core.Tests.Fakes;

/// <summary>Stands in for WindowFixTaskbar.dll and Explorer. Calls are logged as "Attach 100", "Apply 1", "ApplyTo 100 5", "Restore" (with the tint).</summary>
internal sealed class FakeTaskbarEngine : ITaskbarEngine
{
    public const int Ok = 0;
    public const int Fail = unchecked((int)0x80004005);
    public const int Timeout = unchecked((int)0x80070102);
    /// <summary>What Attach really returns when Explorer ends meanwhile (ERROR_INVALID_WINDOW_HANDLE).</summary>
    public const int WindowGone = unchecked((int)0x80070578);
    public const int NotFound = unchecked((int)0x80070490);
    public const int NotReady = unchecked((int)0x80070015);
    public const int OtherVersion = unchecked((int)0x80070666);

    private readonly object _gate = new();
    private readonly List<string> _calls = [];
    private nint _taskbar = 100;

    public bool IsSupported { get; set; } = true;
    public volatile bool OtherTool;
    public Action OnOtherToolCheck { get; set; } = () => { };
    public Func<int> OnAttach { get; set; } = () => Ok;
    public Func<TaskbarAppearance, int> OnApply { get; set; } = _ => Ok;
    public Func<nint, TaskbarAppearance, int> OnApplyTo { get; set; } = (_, _) => Ok;
    public Func<int> OnRestore { get; set; } = () => Ok;

    public List<string> Calls { get { lock (_gate) return [.. _calls]; } }
    public void Forget() { lock (_gate) _calls.Clear(); }
    public int Count(string call) => Calls.Count(c => c.Split(' ')[0] == call);

    public nint Taskbar
    {
        get { lock (_gate) return _taskbar; }
        set { lock (_gate) _taskbar = value; }
    }

    /// <summary>A restarted Explorer has a new taskbar window.</summary>
    public void RestartExplorer() => Taskbar += 1;

    public bool IsOtherToolRunning()
    {
        OnOtherToolCheck();
        return OtherTool;
    }

    public nint FindTaskbar() => Taskbar;

    public int Attach(nint taskbar, int hostPid, int timeoutMs)
    {
        Assert.Equal(Environment.ProcessId, hostPid);
        Assert.InRange(timeoutMs, 1000, 30000);
        Log($"Attach {taskbar}");
        return OnAttach();
    }

    public int Apply(TaskbarAppearance appearance)
    {
        Log($"Apply {appearance.TintArgb}");
        return OnApply(appearance);
    }

    public int ApplyTo(nint taskbar, TaskbarAppearance appearance)
    {
        Log($"ApplyTo {taskbar} {appearance.TintArgb}");
        return OnApplyTo(taskbar, appearance);
    }

    public int Restore()
    {
        Log("Restore");
        return OnRestore();
    }

    private void Log(string call)
    {
        lock (_gate) _calls.Add(call);
    }
}
