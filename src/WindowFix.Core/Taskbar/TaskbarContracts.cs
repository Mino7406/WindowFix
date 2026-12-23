using WindowFix.Core.Lock;
using WindowFix.Core.Model;

namespace WindowFix.Core.Taskbar;

/// <summary>What the DLL draws (WfTaskbarStyle in wf_taskbar.h).</summary>
public enum TaskbarEffect : uint { Color = 0, Acrylic = 1, Blur = 2, Original = 3 }

/// <summary>What one taskbar should look like. <paramref name="TintArgb"/> is 0xAARRGGBB.</summary>
public readonly record struct TaskbarAppearance(TaskbarEffect Effect, uint TintArgb, bool HideTopLine)
{
    public static TaskbarAppearance From(TaskbarLook look) => look.Style switch
    {
        TaskbarStyle.Normal => new(TaskbarEffect.Original, 0, !look.ShowTopLine),
        TaskbarStyle.Opaque => new(TaskbarEffect.Color, look.Argb | 0xFF000000u, !look.ShowTopLine),
        TaskbarStyle.Blur => new(TaskbarEffect.Blur, look.Argb, !look.ShowTopLine),
        TaskbarStyle.Acrylic => new(TaskbarEffect.Acrylic, look.Argb, !look.ShowTopLine),
        _ => new(TaskbarEffect.Color, look.Argb, !look.ShowTopLine),
    };
}

public enum TaskbarResult
{
    Applied,
    /// <summary>Windows older than 11 22H2 (build 22621).</summary>
    Unsupported,
    /// <summary>TranslucentTB is running; nothing was changed.</summary>
    OtherToolRunning,
    /// <summary>Explorer still holds the DLL of another WindowFix version.</summary>
    RestartNeeded,
    /// <summary>Could not be applied, or Explorer kept restarting.</summary>
    Failed,
}

/// <summary>Thin wrapper over WindowFixTaskbar.dll and the system checks. Int results are HRESULTs (see wf_taskbar.h).</summary>
public interface ITaskbarEngine
{
    bool IsSupported { get; }
    bool IsOtherToolRunning();
    /// <summary>Shell_TrayWnd owned by explorer.exe, or 0 when there is none right now.</summary>
    nint FindTaskbar();
    int Attach(nint taskbar, int hostPid, int timeoutMs);
    int Apply(TaskbarAppearance appearance);
    /// <summary>One taskbar only, until the next <see cref="Apply"/>.</summary>
    int ApplyTo(nint taskbar, TaskbarAppearance appearance);
    int Restore();
}

/// <summary>All members may be called from the UI thread and never block it.</summary>
public interface ITaskbarController : IDisposable
{
    bool IsSupported { get; }
    /// <summary>Raised on a background thread after every attempt, including ones after an Explorer restart.</summary>
    event Action<TaskbarResult>? Completed;
    /// <summary>
    /// Applies the look of the current situation to each taskbar and keeps following it until <see cref="RestoreAsync"/>.
    /// Takes a copy. Calls made while one is running collapse into the latest (slider drags).
    /// </summary>
    Task<TaskbarResult> ApplyAsync(TaskbarLooks looks);
    /// <summary>While the user edits a situation, show its look on every taskbar; null goes back to the real one.</summary>
    void Preview(TaskbarState? state);
    Task RestoreAsync();
    /// <summary>Call on the "TaskbarCreated" window message: Explorer restarted, so attach and apply again.</summary>
    void OnTaskbarCreated();
}

public static class TaskbarControllers
{
    /// <summary>The controller the app uses. Creating it touches nothing; the DLL is only unpacked by the first apply.</summary>
    /// <param name="log">Gets one line per problem, from a background thread.</param>
    public static ITaskbarController CreateDefault(Action<string>? log = null) =>
        new TaskbarController(new NativeTaskbarEngine(), new WindowsTaskbarSensor(log), SystemClock.Instance, Task.Delay, log);
}
